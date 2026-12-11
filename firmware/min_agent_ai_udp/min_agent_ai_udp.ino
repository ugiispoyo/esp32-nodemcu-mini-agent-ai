
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiUdp.h>

#include <Wire.h>
#include <I2S.h>
#include <core_esp8266_i2s.h>

#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#include <math.h>

// ==========================================
// 1. WIFI CONFIGURATION
// ==========================================

#define WIFI_SSID "yaya2"
#define WIFI_PASSWORD "@2026U91N14Y4y4!"

// ==========================================
// 2. BACKEND CONFIGURATION
// ==========================================

#define API_BASE_URL \
  "http://192.168.1.26:5005/api/audio/udp"

#define DEVICE_ID "mini-ai-001"
#define DEVICE_TOKEN "testdtdsd"

IPAddress serverIP(192, 168, 1, 26);

#define UDP_PORT 5006
#define LOCAL_UDP_PORT 5007

WiFiUDP udp;

// ==========================================
// 3. OLED CONFIGURATION
// ==========================================

#define OLED_SDA 4
#define OLED_SCL 5

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

Adafruit_SSD1306 display(
  SCREEN_WIDTH,
  SCREEN_HEIGHT,
  &Wire,
  -1
);

bool oledReady = false;

// ==========================================
// 4. MICROPHONE CONFIGURATION
// ==========================================

// INMP441
// SCK -> D7 / GPIO13
// WS  -> D5 / GPIO14
// SD  -> D6 / GPIO12
// VDD -> 3V3
// GND -> GND
// L/R -> GND

#define I2S_BITS 24
#define SAMPLE_RATE 16000

// ==========================================
// 5. SMART VAD CONFIGURATION
// ==========================================

#define CALIBRATION_MS 5000

#define SILENCE_TIMEOUT_MS 1000

#define MIN_RECORD_MS 1200
#define MAX_RECORD_MS 15000

#define COOLDOWN_MS 1500

// Larger value = less sensitive
#define MIN_STOP_THRESHOLD 40.0f

#define VAD_SENSITIVITY 3.7f
#define STOP_SENSITIVITY 1.8f
#define MIN_THRESHOLD 250.0f
#define MIN_SPEECH_WINDOWS 5

// 32 ms per window at 16 kHz
#define VAD_WINDOW_FRAMES 512

// Speech must appear in 4 of 6 windows
#define VAD_HISTORY_SIZE 6

#define MIN_ZCR 0.015f
#define MAX_ZCR 0.30f

#define NOISE_ADAPTATION 0.02f

// High-pass coefficient:
// 240 / 256 = 0.9375
#define HIGH_PASS_ALPHA 240

// ==========================================
// 6. UDP CONFIGURATION
// ==========================================

#define FRAMES_PER_PACKET 256
#define HEADER_SIZE 12

uint8_t packetBuffer[
  HEADER_SIZE +
  FRAMES_PER_PACKET * 4
];

uint16_t packetFrames = 0;

uint32_t sessionId = 0;
uint32_t sequence = 0;
uint32_t totalFrames = 0;
uint32_t failedPackets = 0;

// ==========================================
// 7. PRE-ROLL BUFFER
// ==========================================

// 4096 frames = approximately 256 ms
// 2 channels x int16 = 16 KB

#define PRE_ROLL_FRAMES 4096

struct AudioFrame {
  int16_t a;
  int16_t b;
};

AudioFrame preRollBuffer[
  PRE_ROLL_FRAMES
];

uint16_t preRollIndex = 0;
uint16_t preRollCount = 0;

// ==========================================
// 8. MICROPHONE STATE
// ==========================================

bool firstWordPending = false;

int16_t firstWord = 0;

float noiseFloor = 1;

float startThreshold =
  MIN_THRESHOLD;

float stopThreshold =
  MIN_STOP_THRESHOLD;

float currentVolume = 0;

float volumeA = 0;
float volumeB = 0;

float currentZCR = 0;

bool speechDetected = false;

// ==========================================
// 9. HIGH-PASS FILTER STATE
// ==========================================

int32_t previousInputA = 0;
int32_t previousOutputA = 0;

int32_t previousInputB = 0;
int32_t previousOutputB = 0;

int8_t lastSignA = 0;
int8_t lastSignB = 0;

// ==========================================
// 10. VAD WINDOW STATE
// ==========================================

uint64_t squareA = 0;
uint64_t squareB = 0;

uint32_t crossingA = 0;
uint32_t crossingB = 0;

uint32_t windowFrames = 0;

bool speechHistory[
  VAD_HISTORY_SIZE
] = {false};

uint8_t speechHistoryIndex = 0;

uint8_t speechVotes = 0;

// ==========================================
// 11. AGENT STATE
// ==========================================

enum AgentState {
  CONNECTING,
  CALIBRATING,
  IDLE,
  RECORDING,
  THINKING,
  RESULT,
  ERROR_STATE
};

AgentState currentState =
  CONNECTING;

String errorMessage = "";

unsigned long cooldownUntil = 0;

unsigned long lastRender = 0;

unsigned long lastDebug = 0;

unsigned long recordStarted = 0;

// ==========================================
// 12. FACE ANIMATION
// ==========================================

bool blinking = false;

unsigned long nextBlink = 0;
unsigned long blinkStarted = 0;

unsigned long nextEyeMove = 0;

int eyeOffset = 0;
int targetEyeOffset = 0;

// ==========================================
// 13. OLED TEXT
// ==========================================

void drawText(
  const String& text,
  int y
) {
  if (!oledReady) return;

  display.setTextSize(1);

  display.setTextColor(
    SSD1306_WHITE
  );

  int width =
    (int)text.length() * 6;

  display.setCursor(
    max(0, (128 - width) / 2),
    y
  );

  display.print(text);
}

// ==========================================
// 14. DRAW EYES
// ==========================================

void drawEyes(
  int height,
  bool blink = false
) {
  int y = 8;

  if (blink) {
    y += height / 2;
    height = 3;
  }

  display.fillRoundRect(
    23 + eyeOffset,
    y,
    25,
    height,
    min(6, height / 2),
    SSD1306_WHITE
  );

  display.fillRoundRect(
    80 + eyeOffset,
    y,
    25,
    height,
    min(6, height / 2),
    SSD1306_WHITE
  );
}

// ==========================================
// 15. DRAW SMILE
// ==========================================

void drawSmile() {
  for (int i = 0; i <= 22; i++) {

    float t =
      (float)i / 22;

    int y =
      43 + 28 * t * (1 - t);

    display.fillCircle(
      53 + i,
      y,
      1,
      SSD1306_WHITE
    );
  }
}

// ==========================================
// 16. DRAW VISUALIZER
// ==========================================

void drawVisualizer() {
  for (int i = 0; i < 9; i++) {

    int height =
      18 - abs(4 - i) * 3;

    display.fillRoundRect(
      39 + i * 6,
      43 - height / 2,
      4,
      height,
      1,
      SSD1306_WHITE
    );
  }
}

// ==========================================
// 17. UPDATE ANIMATION
// ==========================================

void updateAnimation() {

  unsigned long now = millis();

  if (
    !blinking &&
    (int32_t)(now - nextBlink) >= 0
  ) {
    blinking = true;

    blinkStarted = now;
  }

  if (
    blinking &&
    now - blinkStarted >= 150
  ) {
    blinking = false;

    nextBlink =
      now + random(2000, 5000);
  }

  if (
    (int32_t)(now - nextEyeMove) >= 0
  ) {
    targetEyeOffset =
      random(-5, 6);

    nextEyeMove =
      now + random(1500, 4000);
  }

  if (eyeOffset < targetEyeOffset) {

    eyeOffset++;

  } else if (
    eyeOffset > targetEyeOffset
  ) {

    eyeOffset--;
  }
}

// ==========================================
// 18. RENDER OLED
// ==========================================

void renderFace() {

  if (!oledReady) return;

  display.clearDisplay();

  switch (currentState) {

    case CONNECTING:

      drawText("MINI AI AGENT", 10);
      drawText("Connecting WiFi", 30);

      break;

    case CALIBRATING:

      drawText("CALIBRATING", 12);
      drawText("Please stay quiet", 32);
      drawText("5 seconds", 49);

      break;

    case IDLE:

      drawEyes(28, blinking);

      drawSmile();

      drawText("READY", 56);

      break;

    case RECORDING:

      drawEyes(28);

      drawVisualizer();

      drawText("LISTENING...", 56);

      break;

    case THINKING:

      drawEyes(24);

      display.fillCircle(
        53, 44, 2,
        SSD1306_WHITE
      );

      display.fillCircle(
        64, 44, 3,
        SSD1306_WHITE
      );

      display.fillCircle(
        75, 44, 2,
        SSD1306_WHITE
      );

      drawText("PROCESSING", 56);

      break;

    case RESULT:

      drawEyes(20);

      drawText("Audio received!", 40);
      drawText("Recording done", 54);

      break;

    case ERROR_STATE:

      drawText("ERROR", 15);

      drawText(errorMessage, 38);

      break;
  }

  display.display();
}

// ==========================================
// 19. CHANGE STATE
// ==========================================

void setState(AgentState state) {

  currentState = state;

  renderFace();
}

void showError(
  const String& message
) {
  errorMessage = message;

  Serial.print("[ERROR] ");
  Serial.println(message);

  setState(ERROR_STATE);
}

// ==========================================
// 20. WIFI CONNECTION
// ==========================================

bool connectWiFi() {

  setState(CONNECTING);

  WiFi.persistent(false);

  WiFi.mode(WIFI_STA);

  WiFi.setSleepMode(
    WIFI_NONE_SLEEP
  );

  WiFi.setAutoReconnect(true);

  WiFi.begin(
    WIFI_SSID,
    WIFI_PASSWORD
  );

  unsigned long started =
    millis();

  while (
    WiFi.status() != WL_CONNECTED &&
    millis() - started < 20000
  ) {

    Serial.print(".");

    delay(250);
  }

  Serial.println();

  if (
    WiFi.status() != WL_CONNECTED
  ) {

    showError("WiFi failed");

    return false;
  }

  Serial.println(
    "[WIFI] Connected!"
  );

  Serial.print("[WIFI] IP: ");
  Serial.println(WiFi.localIP());

  Serial.print("[WIFI] RSSI: ");
  Serial.println(WiFi.RSSI());

  udp.stop();

  if (!udp.begin(LOCAL_UDP_PORT)) {

    showError("UDP failed");

    return false;
  }

  Serial.println("[UDP] Ready");

  return true;
}

// ==========================================
// 21. INITIALIZE MICROPHONE
// ==========================================

bool initMicrophone() {

  if (!i2s_set_bits(I2S_BITS)) {

    showError("I2S bits failed");

    return false;
  }

  if (!i2s_rxtx_begin(true, false)) {

    showError("I2S init failed");

    return false;
  }

  i2s_set_rate(SAMPLE_RATE);

  delay(1000);

  Serial.println("[MIC] Ready");

  return true;
}

// ==========================================
// 22. READ HIGH WORD
// ==========================================

bool readHighWord(
  int16_t& sample
) {

  int16_t low = 0;
  int16_t high = 0;

  if (!i2s_read_sample(
    &low,
    &high,
    false
  )) {

    return false;
  }

  sample = high;

  return true;
}

// ==========================================
// 23. READ AUDIO FRAME
// ==========================================

bool readFrame(
  int16_t& a,
  int16_t& b
) {

  int16_t sample = 0;

  if (!readHighWord(sample)) {

    return false;
  }

  if (!firstWordPending) {

    firstWord = sample;

    firstWordPending = true;

    return false;
  }

  a = firstWord;
  b = sample;

  firstWordPending = false;

  return true;
}

// ==========================================
// 24. PRE-ROLL MANAGEMENT
// ==========================================

void pushPreRoll(
  int16_t a,
  int16_t b
) {

  preRollBuffer[
    preRollIndex
  ].a = a;

  preRollBuffer[
    preRollIndex
  ].b = b;

  preRollIndex = (
    preRollIndex + 1
  ) % PRE_ROLL_FRAMES;

  if (
    preRollCount < PRE_ROLL_FRAMES
  ) {

    preRollCount++;
  }
}

void clearPreRoll() {

  preRollIndex = 0;
  preRollCount = 0;
}

// ==========================================
// 25. INTEGER HIGH-PASS FILTER
// ==========================================

int32_t highPassFilter(
  int32_t input,
  int32_t& previousInput,
  int32_t& previousOutput
) {

  int32_t output = (
    HIGH_PASS_ALPHA *
    (
      previousOutput +
      input -
      previousInput
    )
  ) / 256;

  previousInput = input;
  previousOutput = output;

  return output;
}

// ==========================================
// 26. RESET VAD
// ==========================================

void resetVADWindow() {

  squareA = 0;
  squareB = 0;

  crossingA = 0;
  crossingB = 0;

  windowFrames = 0;
}

void resetSpeechHistory() {

  for (
    int i = 0;
    i < VAD_HISTORY_SIZE;
    i++
  ) {

    speechHistory[i] = false;
  }

  speechHistoryIndex = 0;
  speechVotes = 0;

  speechDetected = false;
}

void resetFilter() {

  previousInputA = 0;
  previousOutputA = 0;

  previousInputB = 0;
  previousOutputB = 0;

  lastSignA = 0;
  lastSignB = 0;

  resetVADWindow();
}

// ==========================================
// 27. UPDATE NOISE THRESHOLD
// ==========================================

void updateThresholds() {

  startThreshold = max(
    MIN_THRESHOLD,
    noiseFloor * VAD_SENSITIVITY
  );

  stopThreshold = max(
    MIN_STOP_THRESHOLD,
    noiseFloor * STOP_SENSITIVITY
  );
}

// ==========================================
// 28. COLLECT VAD FEATURES
// ==========================================

bool collectVADFrame(
  int16_t a,
  int16_t b
) {

  int32_t filteredA =
    highPassFilter(
      a,
      previousInputA,
      previousOutputA
    );

  int32_t filteredB =
    highPassFilter(
      b,
      previousInputB,
      previousOutputB
    );

  squareA +=
    (int64_t)filteredA *
    filteredA;

  squareB +=
    (int64_t)filteredB *
    filteredB;

  int8_t signA =
    filteredA > 0 ? 1 :
    filteredA < 0 ? -1 : 0;

  int8_t signB =
    filteredB > 0 ? 1 :
    filteredB < 0 ? -1 : 0;

  if (
    signA != 0 &&
    lastSignA != 0 &&
    signA != lastSignA
  ) {
    crossingA++;
  }

  if (
    signB != 0 &&
    lastSignB != 0 &&
    signB != lastSignB
  ) {
    crossingB++;
  }

  if (signA != 0) {

    lastSignA = signA;
  }

  if (signB != 0) {

    lastSignB = signB;
  }

  windowFrames++;

  if (
    windowFrames <
    VAD_WINDOW_FRAMES
  ) {

    return false;
  }

  // Calculate RMS once per window.
  volumeA = sqrt(
    (double)squareA /
    windowFrames
  );

  volumeB = sqrt(
    (double)squareB /
    windowFrames
  );

  if (volumeA >= volumeB) {

    currentVolume = volumeA;

    currentZCR =
      (float)crossingA /
      windowFrames;

  } else {

    currentVolume = volumeB;

    currentZCR =
      (float)crossingB /
      windowFrames;
  }

  resetVADWindow();

  return true;
}

// ==========================================
// 29. CHECK SPEECH CHARACTERISTICS
// ==========================================

bool isSpeechCandidate(
  bool recording
) {

  float threshold =
    recording
      ? stopThreshold
      : startThreshold;

  bool validEnergy =
    currentVolume >= threshold;

  // Slightly wider range while recording
  // to avoid cutting off quiet syllables.
  float minimumZCR =
    recording
      ? 0.008f
      : MIN_ZCR;

  float maximumZCR =
    recording
      ? 0.40f
      : MAX_ZCR;

  bool validFrequency =
    currentZCR >= minimumZCR &&
    currentZCR <= maximumZCR;

  return validEnergy &&
    validFrequency;
}

// ==========================================
// 30. ADAPTIVE NOISE FLOOR
// ==========================================

void adaptNoiseFloor() {

  if (speechDetected) {

    return;
  }

  // Prevent learning loud speech
  // as background noise.
  float upperNoiseLimit = max(
    10.0f,
    noiseFloor * 1.5f
  );

  if (
    currentVolume <= upperNoiseLimit
  ) {

    noiseFloor =
      noiseFloor *
      (1.0f - NOISE_ADAPTATION)
      +
      currentVolume *
      NOISE_ADAPTATION;

    noiseFloor = max(
      1.0f,
      noiseFloor
    );

    updateThresholds();
  }
}

// ==========================================
// 31. SPEECH CONFIRMATION
// ==========================================

bool confirmSpeech(
  bool candidate
) {

  if (
    speechHistory[
      speechHistoryIndex
    ]
  ) {

    speechVotes--;
  }

  speechHistory[
    speechHistoryIndex
  ] = candidate;

  if (candidate) {

    speechVotes++;
  }

  speechHistoryIndex = (
    speechHistoryIndex + 1
  ) % VAD_HISTORY_SIZE;

  return candidate &&
    speechVotes >=
      MIN_SPEECH_WINDOWS;
}

// ==========================================
// 32. DRAIN OLD AUDIO
// ==========================================

void drainMicrophone() {

  unsigned long started =
    millis();

  while (
    millis() - started < 50
  ) {

    int16_t a;
    int16_t b;

    readFrame(a, b);

    yield();
  }
}

// ==========================================
// 33. CALIBRATE AMBIENT NOISE
// ==========================================

bool calibrateMicrophone() {

  setState(CALIBRATING);

  Serial.println(
    "[MIC] Calibrating ambient noise"
  );

  Serial.println(
    "[MIC] Keep fan/AC running"
  );

  Serial.println(
    "[MIC] Do not speak for 5 seconds"
  );

  clearPreRoll();

  resetFilter();

  resetSpeechHistory();

  drainMicrophone();

  double total = 0;

  uint32_t readings = 0;

  unsigned long started =
    millis();

  while (
    millis() - started <
    CALIBRATION_MS
  ) {

    int16_t a;
    int16_t b;

    if (readFrame(a, b)) {

      if (collectVADFrame(a, b)) {

        total += currentVolume;

        readings++;
      }
    }

    yield();
  }

  if (readings == 0) {

    showError("No audio data");

    return false;
  }

  noiseFloor = max(
    1.0f,
    (float)(total / readings)
  );

  updateThresholds();

  resetVADWindow();

  resetSpeechHistory();

  Serial.println();

  Serial.println(
    "===== CALIBRATION RESULT ====="
  );

  Serial.print("[MIC] Noise floor: ");
  Serial.println(noiseFloor);

  Serial.print("[MIC] Start threshold: ");
  Serial.println(startThreshold);

  Serial.print("[MIC] Stop threshold: ");
  Serial.println(stopThreshold);

  Serial.print("[MIC] Readings: ");
  Serial.println(readings);

  Serial.println(
    "=============================="
  );

  return true;
}

// ==========================================
// 34. HTTP REQUEST HELPER
// ==========================================

bool beginRequest(
  HTTPClient& http,
  WiFiClient& client,
  const String& endpoint
) {

  if (
    WiFi.status() != WL_CONNECTED
  ) {

    return false;
  }

  if (!http.begin(
    client,
    String(API_BASE_URL) + endpoint
  )) {

    return false;
  }

  http.setTimeout(10000);

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  http.addHeader(
    "X-Device-Token",
    DEVICE_TOKEN
  );

  http.addHeader(
    "X-Device-Id",
    DEVICE_ID
  );

  if (sessionId != 0) {

    http.addHeader(
      "X-Session-Id",
      String(sessionId)
    );
  }

  return true;
}

// ==========================================
// 35. START RECORDING SESSION
// ==========================================

bool startSession() {

  sessionId = 0;

  sequence = 0;
  packetFrames = 0;

  totalFrames = 0;

  failedPackets = 0;

  WiFiClient client;

  HTTPClient http;

  if (!beginRequest(
    http,
    client,
    "/start"
  )) {

    return false;
  }

  int status = http.POST("{}");

  String response;

  if (status > 0) {

    response = http.getString();
  }

  http.end();

  Serial.print("[SESSION] HTTP: ");
  Serial.println(status);

  if (status != 200) {

    Serial.println(response);

    return false;
  }

  sessionId = strtoul(
    response.c_str(),
    nullptr,
    10
  );

  Serial.print("[SESSION] ID: ");
  Serial.println(sessionId);

  return sessionId != 0;
}

// ==========================================
// 36. LITTLE ENDIAN ENCODING
// ==========================================

void writeU32(
  uint8_t* buffer,
  uint32_t value
) {

  buffer[0] = value & 0xFF;

  buffer[1] =
    (value >> 8) & 0xFF;

  buffer[2] =
    (value >> 16) & 0xFF;

  buffer[3] =
    (value >> 24) & 0xFF;
}

void writeU16(
  uint8_t* buffer,
  uint16_t value
) {

  buffer[0] = value & 0xFF;

  buffer[1] =
    (value >> 8) & 0xFF;
}

// ==========================================
// 37. SEND UDP PACKET
// ==========================================

void sendPacket() {

  if (packetFrames == 0) {

    return;
  }

  writeU32(
    packetBuffer,
    sessionId
  );

  writeU32(
    packetBuffer + 4,
    sequence
  );

  writeU16(
    packetBuffer + 8,
    packetFrames
  );

  writeU16(
    packetBuffer + 10,
    0
  );

  size_t packetSize =
    HEADER_SIZE +
    packetFrames * 4;

  bool sent = false;

  if (udp.beginPacket(
    serverIP,
    UDP_PORT
  )) {

    size_t written = udp.write(
      packetBuffer,
      packetSize
    );

    int result =
      udp.endPacket();

    sent =
      written == packetSize &&
      result == 1;
  }

  if (!sent) {

    failedPackets++;
  }

  sequence++;

  packetFrames = 0;
}

// ==========================================
// 38. APPEND ORIGINAL PCM FRAME
// ==========================================

void appendFrame(
  int16_t a,
  int16_t b
) {

  size_t offset =
    HEADER_SIZE +
    packetFrames * 4;

  writeU16(
    packetBuffer + offset,
    (uint16_t)a
  );

  writeU16(
    packetBuffer + offset + 2,
    (uint16_t)b
  );

  packetFrames++;

  totalFrames++;

  if (
    packetFrames >=
    FRAMES_PER_PACKET
  ) {

    sendPacket();
  }
}

// ==========================================
// 39. SEND PRE-ROLL AUDIO
// ==========================================

uint16_t sendPreRoll() {

  uint16_t count =
    preRollCount;

  uint16_t start = (
    preRollIndex +
    PRE_ROLL_FRAMES -
    preRollCount
  ) % PRE_ROLL_FRAMES;

  for (
    uint16_t i = 0;
    i < count;
    i++
  ) {

    uint16_t index = (
      start + i
    ) % PRE_ROLL_FRAMES;

    appendFrame(
      preRollBuffer[index].a,
      preRollBuffer[index].b
    );

    yield();
  }

  clearPreRoll();

  return count;
}

// ==========================================
// 40. ABORT SESSION
// ==========================================

void abortSession() {

  if (sessionId != 0) {

    WiFiClient client;

    HTTPClient http;

    if (beginRequest(
      http,
      client,
      "/abort"
    )) {

      http.POST("{}");

      http.end();
    }
  }

  sessionId = 0;

  packetFrames = 0;

  clearPreRoll();

  Serial.println(
    "[SESSION] Aborted"
  );
}

// ==========================================
// 41. FINISH SESSION
// ==========================================

bool finishSession(
  unsigned long durationMs,
  unsigned long liveDurationMs,
  uint32_t liveFrames
) {

  sendPacket();

  setState(THINKING);

  WiFiClient client;

  HTTPClient http;

  if (!beginRequest(
    http,
    client,
    "/finish"
  )) {

    return false;
  }

  http.addHeader(
    "X-Total-Packets",
    String(sequence)
  );

  http.addHeader(
    "X-Total-Frames",
    String(totalFrames)
  );

  http.addHeader(
    "X-Duration-Ms",
    String(durationMs)
  );

  int status = http.POST("{}");

  String response;

  if (status > 0) {

    response = http.getString();
  }

  http.end();

  Serial.println();

  Serial.println(
    "===== RECORDING RESULT ====="
  );

  Serial.print("[HTTP] Status: ");
  Serial.println(status);

  Serial.print("[AUDIO] Duration: ");
  Serial.println(durationMs);

  Serial.print("[AUDIO] Total frames: ");
  Serial.println(totalFrames);

  Serial.print("[AUDIO] Live frames/sec: ");

  Serial.println(
    liveFrames * 1000.0f /
    max(1UL, liveDurationMs)
  );

  Serial.print("[UDP] Packets: ");
  Serial.println(sequence);

  Serial.print("[UDP] Send failures: ");
  Serial.println(failedPackets);

  Serial.println(response);

  Serial.println(
    "============================"
  );

  if (status == 200) {

    sessionId = 0;

    return true;
  }

  return false;
}

// ==========================================
// 42. CONTINUOUS AUTO RECORDING
// ==========================================

bool recordConversation() {

  Serial.println();
  Serial.println("[VAD] Speech detected");

  if (!startSession()) {
    showError("Session failed");
    return false;
  }

  setState(RECORDING);

  uint16_t preFrames = sendPreRoll();

  drainMicrophone();

  resetFilter();

  recordStarted = millis();

  unsigned long lastVoiceAt = recordStarted;
  unsigned long lastSampleAt = recordStarted;

  // Confirmation during recording
  uint8_t consecutiveSpeechWindows = 0;

  const uint8_t REQUIRED_SPEECH_WINDOWS = 3;

  float debugVolume = 0;
  float debugZCR = 0;

  Serial.println("[AUDIO] Listening...");

  while (true) {

    int16_t a;
    int16_t b;

    if (readFrame(a, b)) {

      lastSampleAt = millis();

      // Keep original PCM for audio upload.
      appendFrame(a, b);

      // =====================================
      // SMART SILENCE DETECTION
      // =====================================

      if (collectVADFrame(a, b)) {

        bool validSpeech =
          isSpeechCandidate(true);

        debugVolume = currentVolume;
        debugZCR = currentZCR;

        if (validSpeech) {

          if (
            consecutiveSpeechWindows <
            REQUIRED_SPEECH_WINDOWS
          ) {
            consecutiveSpeechWindows++;
          }

        } else {

          consecutiveSpeechWindows = 0;
        }

        // Only confirmed speech can reset
        // the silence timer.
        if (
          consecutiveSpeechWindows >=
          REQUIRED_SPEECH_WINDOWS
        ) {

          lastVoiceAt = millis();
        }
      }
    }

    unsigned long now = millis();

    unsigned long duration =
      now - recordStarted;

    unsigned long silence =
      now - lastVoiceAt;

    // =====================================
    // STOP AFTER 1.5 SECONDS OF SILENCE
    // =====================================

    if (
      duration >= MIN_RECORD_MS &&
      silence >= SILENCE_TIMEOUT_MS
    ) {

      Serial.println();
      Serial.println("[VAD] Silence detected");

      Serial.print("[VAD] Silence duration: ");
      Serial.println(silence);

      Serial.print("[VAD] Last RMS: ");
      Serial.println(debugVolume);

      Serial.print("[VAD] Stop threshold: ");
      Serial.println(stopThreshold);

      Serial.print("[VAD] Last ZCR: ");
      Serial.println(debugZCR, 3);

      break;
    }

    // =====================================
    // MAX RECORDING DURATION
    // =====================================

    if (duration >= MAX_RECORD_MS) {

      Serial.println("[VAD] Max duration reached");

      break;
    }

    // =====================================
    // MICROPHONE FAILURE
    // =====================================

    if (now - lastSampleAt > 1000) {

      abortSession();

      showError("No I2S samples");

      return false;
    }

    // =====================================
    // WIFI FAILURE
    // =====================================

    if (WiFi.status() != WL_CONNECTED) {

      abortSession();

      showError("WiFi lost");

      return false;
    }

    yield();
  }

  // =====================================
  // RECORDING METADATA
  // =====================================

  unsigned long liveDuration =
    millis() - recordStarted;

  unsigned long preRollDuration =
    (unsigned long)preFrames *
    1000UL / SAMPLE_RATE;

  unsigned long durationMs =
    liveDuration + preRollDuration;

  uint32_t liveFrames =
    totalFrames - preFrames;

  if (liveFrames == 0) {

    abortSession();

    showError("Empty recording");

    return false;
  }

  // =====================================
  // FINISH RECORDING
  // =====================================

  if (!finishSession(
    durationMs,
    liveDuration,
    liveFrames
  )) {

    abortSession();

    showError("Finish failed");

    return false;
  }

  return true;
}

// ==========================================
// 43. PROCESS RECORDING
// ==========================================

void processRecording() {

  resetSpeechHistory();

  bool success =
    recordConversation();

  if (success) {

    Serial.println(
      "[AGENT] Recording completed"
    );

    setState(RESULT);
  }

  delay(1500);

  drainMicrophone();

  resetFilter();

  resetSpeechHistory();

  clearPreRoll();

  cooldownUntil =
    millis() + COOLDOWN_MS;

  setState(IDLE);

  Serial.println(
    "[AGENT] Ready automatically"
  );
}

// ==========================================
// 44. OPTIONAL DEBUG COMMANDS
// ==========================================

// These commands are optional.
// Recording is always automatic.

void handleDebugCommands() {

  while (Serial.available()) {

    char command =
      Serial.read();

    if (command == 'c') {

      if (calibrateMicrophone()) {

        cooldownUntil =
          millis() + COOLDOWN_MS;

        setState(IDLE);
      }
    }

    if (command == 'm') {

      Serial.print("[RAM] ");

      Serial.println(
        ESP.getFreeHeap()
      );
    }

    if (command == 's') {

      Serial.println();

      Serial.println(
        "===== AGENT STATUS ====="
      );

      Serial.print("Volume: ");
      Serial.println(currentVolume);

      Serial.print("Noise: ");
      Serial.println(noiseFloor);

      Serial.print("Start: ");
      Serial.println(startThreshold);

      Serial.print("Stop: ");
      Serial.println(stopThreshold);

      Serial.print("ZCR: ");
      Serial.println(currentZCR, 3);

      Serial.print("Speech votes: ");
      Serial.println(speechVotes);

      Serial.print("Heap: ");

      Serial.println(
        ESP.getFreeHeap()
      );

      Serial.println(
        "========================"
      );
    }
  }
}

// ==========================================
// 45. DEBUG LOGGING
// ==========================================

void printDebug() {

  if (
    millis() - lastDebug < 1000
  ) {

    return;
  }

  lastDebug = millis();

  Serial.print("Volume:");
  Serial.print(currentVolume);

  Serial.print("\tNoise:");
  Serial.print(noiseFloor);

  Serial.print("\tStart:");
  Serial.print(startThreshold);

  Serial.print("\tStop:");
  Serial.print(stopThreshold);

  Serial.print("\tZCR:");
  Serial.print(currentZCR, 3);

  Serial.print("\tSpeech:");
  Serial.print(speechDetected ? 1 : 0);

  Serial.print("\tVotes:");
  Serial.print(speechVotes);

  Serial.print("\tHeap:");
  Serial.println(
    ESP.getFreeHeap()
  );
}

// ==========================================
// 46. SETUP
// ==========================================

void setup() {

  Serial.begin(115200);

  delay(500);

  randomSeed(micros());

  Serial.println();

  Serial.println(
    "============================"
  );

  Serial.println(
    "MINI AI AGENT V5.2"
  );

  Serial.println(
    "AUTOMATIC SMART LISTENING"
  );

  Serial.println(
    "============================"
  );

  // Initialize OLED.
  Wire.begin(
    OLED_SDA,
    OLED_SCL
  );

  uint8_t address = 0;

  Wire.beginTransmission(0x3C);

  if (Wire.endTransmission() == 0) {

    address = 0x3C;

  } else {

    Wire.beginTransmission(0x3D);

    if (
      Wire.endTransmission() == 0
    ) {

      address = 0x3D;
    }
  }

  if (address != 0) {

    oledReady = display.begin(
      SSD1306_SWITCHCAPVCC,
      address,
      true,
      false
    );
  }

  Serial.print("[OLED] ");

  Serial.println(
    oledReady
      ? "READY"
      : "NOT FOUND"
  );

  // Connect automatically.
  while (!connectWiFi()) {

    delay(2000);
  }

  // Initialize microphone.
  if (!initMicrophone()) {

    while (true) {

      delay(1000);
    }
  }

  // Learn ambient noise.
  while (!calibrateMicrophone()) {

    delay(2000);
  }

  nextBlink =
    millis() + random(2000, 5000);

  nextEyeMove =
    millis() + random(1500, 4000);

  cooldownUntil =
    millis() + 1000;

  setState(IDLE);

  Serial.println();

  Serial.println(
    "AI AGENT READY"
  );

  Serial.println(
    "[AUTO] Automatic listening enabled"
  );

  Serial.println(
    "[AUTO] No button required"
  );

  Serial.print("[RAM] Free heap: ");

  Serial.println(
    ESP.getFreeHeap()
  );
}

// ==========================================
// 47. MAIN LOOP
// ==========================================

void loop() {

  // ======================================
  // AUTOMATIC WIFI RECONNECT
  // ======================================

  if (
    WiFi.status() != WL_CONNECTED
  ) {

    if (!connectWiFi()) {

      delay(1000);

      return;
    }

    drainMicrophone();

    clearPreRoll();

    resetFilter();

    resetSpeechHistory();

    cooldownUntil =
      millis() + COOLDOWN_MS;

    setState(IDLE);
  }

  // Optional diagnostic commands.
  handleDebugCommands();

  // ======================================
  // READ AUDIO CONTINUOUSLY
  // ======================================

  int16_t a;
  int16_t b;

  if (readFrame(a, b)) {

    // Save recent audio.
    pushPreRoll(a, b);

    // Process each complete VAD window.
    if (collectVADFrame(a, b)) {

      speechDetected =
        isSpeechCandidate(false);

      adaptNoiseFloor();

      bool cooldownFinished = (
        (int32_t)(
          millis() - cooldownUntil
        ) >= 0
      );

      // ==================================
      // AUTOMATIC SPEECH DETECTION
      // ==================================

      if (cooldownFinished) {

        bool confirmed =
          confirmSpeech(
            speechDetected
          );

        if (confirmed) {

          Serial.print(
            "[VAD] Confirmed speech, RMS: "
          );

          Serial.println(
            currentVolume
          );

          processRecording();

          return;
        }

      } else {

        resetSpeechHistory();
      }
    }
  }

  // ======================================
  // OLED IDLE ANIMATION
  // ======================================

  // Avoid screen transfers while speech
  // is being evaluated.

  if (
    speechVotes == 0 &&
    !speechDetected &&
    millis() - lastRender >= 500
  ) {

    lastRender = millis();

    updateAnimation();

    renderFace();
  }

  // ======================================
  // DEBUG
  // ======================================

  printDebug();

  yield();
}
