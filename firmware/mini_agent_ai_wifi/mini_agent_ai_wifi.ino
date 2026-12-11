
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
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
// 2. API CONFIGURATION
// ==========================================

// Jangan tambahkan /upload di akhir URL
#define API_BASE_URL "http://192.168.1.26:5005/api/audio"

#define DEVICE_ID "mini-ai-001"
#define DEVICE_TOKEN "testdtdsd"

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
// VDD -> 3V3
// GND -> GND
// SCK -> D7 / GPIO13
// WS  -> D5 / GPIO14
// SD  -> D6 / GPIO12
// L/R -> GND

#define I2S_BITS 24
#define SAMPLE_RATE 16000

#define SAMPLE_WINDOW_MS 40

// ==========================================
// 5. AUDIO BUFFER
// ==========================================

#define CHUNK_WORDS 1024
#define PRE_ROLL_WORDS 2048

uint32_t audioBuffer[CHUNK_WORDS];
uint32_t preRollBuffer[PRE_ROLL_WORDS];

size_t chunkIndex = 0;

size_t preRollIndex = 0;
size_t preRollCount = 0;

// ==========================================
// 6. RECORDING CONFIGURATION
// ==========================================

#define SILENCE_TIMEOUT_MS 1500
#define MIN_RECORD_DURATION_MS 1000
#define MAX_RECORD_DURATION_MS 15000

#define CALIBRATION_MS 3000
#define COOLDOWN_MS 1500

#define MIN_VOICE_WINDOWS 2

#define VAD_SENSITIVITY 1.15f
#define MIN_THRESHOLD 10.0f
#define MAX_THRESHOLD 30000.0f

float noiseFloor = 0;
float voiceThreshold = 10;
float currentVolume = 0;

float rmsHigh = 0;
float rmsLow = 0;

int voiceWindows = 0;

bool autoRecording = true;

// ==========================================
// 7. AUDIO MODE
// ==========================================

enum AudioMode {
  HIGH_WORD,
  LOW_WORD,
  MAX_CHANNEL
};

AudioMode audioMode = HIGH_WORD;

const char* audioModeNames[] = {
  "HIGH_WORD",
  "LOW_WORD",
  "MAX_CHANNEL"
};

// ==========================================
// 8. AGENT STATE
// ==========================================

enum AgentState {
  CONNECTING,
  CALIBRATING,
  IDLE,
  LISTENING,
  RECORDING,
  THINKING,
  RESULT,
  ERROR_STATE
};

AgentState currentState = CONNECTING;

const char* stateNames[] = {
  "CONNECTING",
  "CALIBRATING",
  "IDLE",
  "LISTENING",
  "RECORDING",
  "THINKING",
  "RESULT",
  "ERROR"
};

String errorMessage = "";

// ==========================================
// 9. SESSION VARIABLES
// ==========================================

String sessionId = "";

uint32_t sequence = 0;

uint32_t totalBytes = 0;
uint32_t totalWords = 0;
uint32_t nonZeroWords = 0;

uint32_t uploadTimeMs = 0;

unsigned long recordStarted = 0;
unsigned long lastVoiceAt = 0;

unsigned long cooldownUntil = 0;
unsigned long lastRender = 0;
unsigned long lastDebug = 0;

WiFiClient apiClient;

// ==========================================
// 10. FACE ANIMATION
// ==========================================

bool blinking = false;

unsigned long nextBlink = 0;
unsigned long blinkStarted = 0;

int eyeOffset = 0;
int targetEyeOffset = 0;

unsigned long nextEyeMove = 0;

// ==========================================
// 11. FIND OLED
// ==========================================

uint8_t findOLED() {
  const uint8_t addresses[] = {
    0x3C,
    0x3D
  };

  for (int i = 0; i < 2; i++) {
    Wire.beginTransmission(addresses[i]);

    if (Wire.endTransmission() == 0) {
      return addresses[i];
    }
  }

  return 0;
}

// ==========================================
// 12. DRAW CENTERED TEXT
// ==========================================

void drawText(
  const String& text,
  int y
) {
  if (!oledReady) return;

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  int width = (int)text.length() * 6;

  int x = (128 - width) / 2;

  display.setCursor(
    max(0, x),
    y
  );

  display.print(text);
}

// ==========================================
// 13. DRAW EYES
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
// 14. DRAW CURVE
// ==========================================

void drawCurve(
  int x,
  int y,
  int width,
  int depth,
  bool inverted
) {
  for (int i = 0; i <= width; i++) {
    float t = (float)i / width;

    float curve =
      4.0f * t * (1.0f - t);

    int py = inverted
      ? y - depth * curve
      : y + depth * curve;

    display.fillCircle(
      x + i,
      py,
      1,
      SSD1306_WHITE
    );
  }
}

// ==========================================
// 15. DRAW AUDIO VISUALIZER
// ==========================================

void drawVisualizer() {
  float ratio =
    currentVolume /
    max(1.0f, voiceThreshold);

  int level = constrain(
    (int)(ratio * 8),
    3,
    18
  );

  for (int i = 0; i < 9; i++) {
    int height = constrain(
      level -
      abs(4 - i) * 2 +
      random(0, 3),
      2,
      18
    );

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
// 16. UPDATE ANIMATION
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
// 17. RENDER OLED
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
      drawText("3 seconds", 49);
      break;

    case IDLE:

      drawEyes(28, blinking);

      drawCurve(
        53, 43, 22, 7, false
      );

      drawText("READY", 56);
      break;

    case LISTENING:

      drawEyes(28);
      drawVisualizer();

      drawText("LISTENING", 56);
      break;

    case RECORDING:

      drawEyes(28);
      drawVisualizer();

      drawText(
        "LISTENING " +
        String(
          (millis() - recordStarted)
          / 1000
        ) + "s",
        56
      );

      break;

    case THINKING:

      drawEyes(24);

      for (int i = 0; i < 3; i++) {
        display.fillCircle(
          53 + i * 11,
          44,
          i == (millis() / 200) % 3
            ? 3 : 1,
          SSD1306_WHITE
        );
      }

      drawText("PROCESSING", 56);
      break;

    case RESULT:

      drawCurve(
        23, 26, 25, 13, true
      );

      drawCurve(
        80, 26, 25, 13, true
      );

      drawText("Audio received!", 39);
      drawText("Recording done", 53);

      break;

    case ERROR_STATE:

      display.drawLine(
        28, 10, 45, 28,
        SSD1306_WHITE
      );

      display.drawLine(
        45, 10, 28, 28,
        SSD1306_WHITE
      );

      display.drawLine(
        83, 10, 100, 28,
        SSD1306_WHITE
      );

      display.drawLine(
        100, 10, 83, 28,
        SSD1306_WHITE
      );

      drawText("ERROR", 37);
      drawText(errorMessage, 51);

      break;
  }

  display.display();
}

// ==========================================
// 18. STATE MANAGEMENT
// ==========================================

void setState(AgentState state) {
  currentState = state;

  Serial.print("[STATE] ");
  Serial.println(stateNames[state]);

  renderFace();
}

void showError(const String& message) {
  errorMessage = message;

  Serial.print("[ERROR] ");
  Serial.println(message);

  setState(ERROR_STATE);
}

// ==========================================
// 19. CONNECT WIFI
// ==========================================

bool connectWiFi() {
  setState(CONNECTING);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);

  WiFi.setAutoReconnect(true);

  WiFi.setSleepMode(
    WIFI_NONE_SLEEP
  );

  WiFi.begin(
    WIFI_SSID,
    WIFI_PASSWORD
  );

  unsigned long started = millis();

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

  Serial.println("[WIFI] Connected!");

  Serial.print("[WIFI] IP: ");
  Serial.println(WiFi.localIP());

  Serial.print("[WIFI] RSSI: ");
  Serial.println(WiFi.RSSI());

  Serial.print("[API] Base URL: ");
  Serial.println(API_BASE_URL);

  return true;
}

// ==========================================
// 20. INITIALIZE MICROPHONE
// ==========================================

bool initMicrophone() {
  Serial.println("[MIC] Initializing");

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
// 21. READ RAW AUDIO
// ==========================================

bool readAudioWord(
  uint32_t& raw,
  int16_t& low,
  int16_t& high
) {
  if (
    !i2s_read_sample(
      &low,
      &high,
      false
    )
  ) {
    return false;
  }

  raw =
    ((uint32_t)(uint16_t)high << 16) |
    (uint16_t)low;

  return true;
}

// ==========================================
// 22. PRE-ROLL BUFFER
// ==========================================

void pushPreRoll(uint32_t raw) {
  preRollBuffer[preRollIndex] = raw;

  preRollIndex =
    (preRollIndex + 1)
    % PRE_ROLL_WORDS;

  if (
    preRollCount < PRE_ROLL_WORDS
  ) {
    preRollCount++;
  }
}

void clearPreRoll() {
  preRollIndex = 0;
  preRollCount = 0;
}

// ==========================================
// 23. RMS CALCULATION
// ==========================================

float calculateRMS(
  double sum,
  double square,
  uint32_t count
) {
  if (count == 0) return 0;

  double mean = sum / count;

  double variance =
    square / count -
    mean * mean;

  return sqrt(
    max(0.0, variance)
  );
}

float selectVolume(
  float high,
  float low
) {
  switch (audioMode) {

    case HIGH_WORD:
      return high;

    case LOW_WORD:
      return low;

    case MAX_CHANNEL:
      return max(high, low);
  }

  return high;
}

// ==========================================
// 24. READ MICROPHONE VOLUME
// ==========================================

float readVolume(
  bool storePreRoll = true
) {
  double sumHigh = 0;
  double sumLow = 0;

  double squareHigh = 0;
  double squareLow = 0;

  uint32_t count = 0;

  unsigned long started = millis();

  while (
    millis() - started <
    SAMPLE_WINDOW_MS
  ) {
    uint32_t raw;

    int16_t low = 0;
    int16_t high = 0;

    if (
      readAudioWord(raw, low, high)
    ) {
      sumHigh += high;
      sumLow += low;

      squareHigh +=
        (double)high * high;

      squareLow +=
        (double)low * low;

      if (storePreRoll) {
        pushPreRoll(raw);
      }

      count++;
    }

    yield();
  }

  if (count == 0) return -1;

  rmsHigh = calculateRMS(
    sumHigh,
    squareHigh,
    count
  );

  rmsLow = calculateRMS(
    sumLow,
    squareLow,
    count
  );

  return selectVolume(
    rmsHigh,
    rmsLow
  );
}

// ==========================================
// 25. MICROPHONE CALIBRATION
// ==========================================

bool calibrateMicrophone() {
  setState(CALIBRATING);

  Serial.println(
    "[MIC] Please stay quiet"
  );

  Serial.print("[MIC] Mode: ");

  Serial.println(
    audioModeNames[audioMode]
  );

  double total = 0;

  uint32_t count = 0;

  unsigned long started = millis();

  while (
    millis() - started <
    CALIBRATION_MS
  ) {
    float volume =
      readVolume(false);

    if (volume >= 0) {
      total += volume;
      count++;
    }

    yield();
  }

  if (count == 0) {
    showError("No mic samples");

    return false;
  }

  noiseFloor = total / count;

  voiceThreshold = constrain(
    noiseFloor * VAD_SENSITIVITY,
    MIN_THRESHOLD,
    MAX_THRESHOLD
  );

  voiceWindows = 0;

  clearPreRoll();

  Serial.print("[MIC] Noise floor: ");
  Serial.println(noiseFloor);

  Serial.print("[MIC] Threshold: ");
  Serial.println(voiceThreshold);

  Serial.println(
    "[MIC] Calibration complete"
  );

  return true;
}

// ==========================================
// 26. HTTP REQUEST HELPER
// ==========================================

bool beginRequest(
  HTTPClient& http,
  const String& endpoint
) {
  if (
    WiFi.status() != WL_CONNECTED
  ) {
    return false;
  }

  // Fixed API_BASE_URL declaration
  String url =
    String(API_BASE_URL) + endpoint;

  if (!http.begin(apiClient, url)) {
    Serial.println(
      "[HTTP] Begin failed"
    );

    return false;
  }

  http.setTimeout(5000);

  http.setReuse(true);

  http.addHeader(
    "X-Device-Token",
    DEVICE_TOKEN
  );

  http.addHeader(
    "X-Device-Id",
    DEVICE_ID
  );

  if (sessionId.length() > 0) {
    http.addHeader(
      "X-Session-Id",
      sessionId
    );
  }

  return true;
}

// ==========================================
// 27. START RECORDING SESSION
// ==========================================

bool startSession() {
  sessionId = "";

  sequence = 0;

  totalBytes = 0;
  totalWords = 0;
  nonZeroWords = 0;

  uploadTimeMs = 0;

  chunkIndex = 0;

  HTTPClient http;

  if (!beginRequest(http, "/start")) {
    return false;
  }

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  http.addHeader(
    "X-Sample-Rate",
    String(SAMPLE_RATE)
  );

  http.addHeader(
    "X-Bits",
    String(I2S_BITS)
  );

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

  sessionId = response;

  sessionId.trim();

  if (sessionId.length() != 36) {
    Serial.println(
      "[SESSION] Invalid ID"
    );

    sessionId = "";

    return false;
  }

  Serial.print("[SESSION] ID: ");
  Serial.println(sessionId);

  return true;
}

// ==========================================
// 28. SEND AUDIO CHUNK
// ==========================================

bool sendChunk() {
  if (chunkIndex == 0) {
    return true;
  }

  HTTPClient http;

  if (!beginRequest(http, "/chunk")) {
    return false;
  }

  http.addHeader(
    "Content-Type",
    "application/octet-stream"
  );

  http.addHeader(
    "X-Sequence",
    String(sequence)
  );

  size_t bytes =
    chunkIndex * sizeof(uint32_t);

  unsigned long started = millis();

  int status = http.POST(
    (uint8_t*)audioBuffer,
    bytes
  );

  String response;

  if (status > 0) {
    response = http.getString();
  }

  http.end();

  uploadTimeMs +=
    millis() - started;

  if (status != 200) {
    Serial.print("[CHUNK] Error: ");
    Serial.println(status);

    Serial.println(response);

    return false;
  }

  totalBytes += bytes;

  sequence++;

  chunkIndex = 0;

  if (sequence % 10 == 0) {
    Serial.print("[CHUNK] Count: ");
    Serial.print(sequence);

    Serial.print(" Bytes: ");
    Serial.println(totalBytes);
  }

  return true;
}

// ==========================================
// 29. APPEND AUDIO
// ==========================================

bool appendWord(uint32_t raw) {
  audioBuffer[chunkIndex++] = raw;

  totalWords++;

  if (raw != 0) {
    nonZeroWords++;
  }

  if (
    chunkIndex >= CHUNK_WORDS
  ) {
    return sendChunk();
  }

  return true;
}

// ==========================================
// 30. SEND PRE-ROLL AUDIO
// ==========================================

bool sendPreRoll() {
  size_t start = (
    preRollIndex +
    PRE_ROLL_WORDS -
    preRollCount
  ) % PRE_ROLL_WORDS;

  size_t count = preRollCount;

  for (size_t i = 0; i < count; i++) {
    size_t index =
      (start + i)
      % PRE_ROLL_WORDS;

    if (
      !appendWord(
        preRollBuffer[index]
      )
    ) {
      return false;
    }

    yield();
  }

  clearPreRoll();

  return true;
}

// ==========================================
// 31. FINISH RECORDING SESSION
// ==========================================

bool finishSession(
  unsigned long durationMs
) {
  if (!sendChunk()) {
    return false;
  }

  setState(THINKING);

  HTTPClient http;

  if (
    !beginRequest(http, "/finish")
  ) {
    return false;
  }

  http.setTimeout(15000);

  http.addHeader(
    "Content-Type",
    "application/json"
  );

  http.addHeader(
    "X-Duration-Ms",
    String(max(1UL, durationMs))
  );

  http.addHeader(
    "X-Total-Chunks",
    String(sequence)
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

  Serial.print("[FINISH] HTTP: ");
  Serial.println(status);

  Serial.print("[AUDIO] Duration: ");
  Serial.println(durationMs);

  Serial.print("[AUDIO] Chunks: ");
  Serial.println(sequence);

  Serial.print("[AUDIO] Bytes: ");
  Serial.println(totalBytes);

  Serial.print("[AUDIO] NonZero: ");
  Serial.println(nonZeroWords);

  Serial.print("[AUDIO] HTTP time: ");
  Serial.println(uploadTimeMs);

  Serial.println(response);

  if (status == 200) {
    sessionId = "";

    apiClient.stop();

    return true;
  }

  return false;
}

// ==========================================
// 32. ABORT SESSION
// ==========================================

void abortSession() {
  if (sessionId.length() > 0) {
    HTTPClient http;

    if (
      beginRequest(http, "/abort")
    ) {
      http.addHeader(
        "Content-Type",
        "application/json"
      );

      int status = http.POST("{}");

      if (status > 0) {
        http.getString();
      }

      http.end();
    }
  }

  sessionId = "";

  chunkIndex = 0;

  clearPreRoll();

  apiClient.stop();

  Serial.println(
    "[SESSION] Aborted"
  );
}

// ==========================================
// 33. CONTINUOUS VOICE RECORDING
// ==========================================

bool recordConversation() {
  setState(LISTENING);

  if (!startSession()) {
    apiClient.stop();

    showError("Session failed");

    return false;
  }

  recordStarted = millis();

  lastVoiceAt = recordStarted;

  setState(RECORDING);

  if (!sendPreRoll()) {
    abortSession();

    showError("Pre-roll failed");

    return false;
  }

  // Start silence timer after pre-roll
  lastVoiceAt = millis();

  double sumHigh = 0;
  double sumLow = 0;

  double squareHigh = 0;
  double squareLow = 0;

  uint32_t sampleCount = 0;

  unsigned long windowStarted =
    millis();

  unsigned long lastSampleAt =
    millis();

  while (true) {
    unsigned long now = millis();

    uint32_t raw;

    int16_t low = 0;
    int16_t high = 0;

    // Capture audio samples
    if (
      readAudioWord(raw, low, high)
    ) {
      lastSampleAt = millis();

      sumHigh += high;
      sumLow += low;

      squareHigh +=
        (double)high * high;

      squareLow +=
        (double)low * low;

      sampleCount++;

      if (!appendWord(raw)) {
        abortSession();

        showError("Chunk failed");

        return false;
      }
    }

    now = millis();

    // Stop when microphone provides no samples
    if (
      now - lastSampleAt > 6000
    ) {
      abortSession();

      showError("No mic samples");

      return false;
    }

    // ======================================
    // CALCULATE VOICE ACTIVITY
    // ======================================

    if (
      now - windowStarted >=
      SAMPLE_WINDOW_MS
    ) {
      if (sampleCount > 0) {
        rmsHigh = calculateRMS(
          sumHigh,
          squareHigh,
          sampleCount
        );

        rmsLow = calculateRMS(
          sumLow,
          squareLow,
          sampleCount
        );

        currentVolume = selectVolume(
          rmsHigh,
          rmsLow
        );

        // Extend recording while voice exists
        if (
          currentVolume >=
          voiceThreshold
        ) {
          lastVoiceAt = now;
        }
      }

      sumHigh = 0;
      sumLow = 0;

      squareHigh = 0;
      squareLow = 0;

      sampleCount = 0;

      windowStarted = now;
    }

    // ======================================
    // SILENCE DETECTION
    // ======================================

    unsigned long duration =
      now - recordStarted;

    unsigned long silence =
      now - lastVoiceAt;

    if (
      duration >=
        MIN_RECORD_DURATION_MS &&
      silence >=
        SILENCE_TIMEOUT_MS
    ) {
      Serial.println(
        "[VAD] Silence detected"
      );

      break;
    }

    // ======================================
    // MAXIMUM DURATION
    // ======================================

    if (
      duration >=
      MAX_RECORD_DURATION_MS
    ) {
      Serial.println(
        "[VAD] Max duration reached"
      );

      break;
    }

    // ======================================
    // MANUAL STOP
    // ======================================

    if (Serial.available()) {
      char command = Serial.read();

      if (command == 'x') {
        Serial.println(
          "[COMMAND] Stop recording"
        );

        break;
      }
    }

    // ======================================
    // OLED UPDATE
    // ======================================

    if (
      now - lastRender >= 250
    ) {
      lastRender = now;

      renderFace();
    }

    // ======================================
    // RECORDING DEBUG
    // ======================================

    if (
      now - lastDebug >= 500
    ) {
      lastDebug = now;

      Serial.print("[REC] Volume:");

      Serial.print(currentVolume);

      Serial.print(" Threshold:");

      Serial.print(voiceThreshold);

      Serial.print(" Silence:");

      Serial.print(silence);

      Serial.print(" Duration:");

      Serial.print(duration);

      Serial.print(" Chunks:");

      Serial.print(sequence);

      Serial.print(" Heap:");

      Serial.println(
        ESP.getFreeHeap()
      );
    }

    yield();
  }

  unsigned long durationMs =
    millis() - recordStarted;

  if (
    totalWords == 0 ||
    nonZeroWords == 0
  ) {
    abortSession();

    showError("Empty recording");

    return false;
  }

  if (!finishSession(durationMs)) {
    abortSession();

    showError("Finish failed");

    return false;
  }

  return true;
}

// ==========================================
// 34. DRAIN MICROPHONE
// ==========================================

void drainMicrophone() {
  unsigned long started = millis();

  while (
    millis() - started < 100
  ) {
    uint32_t raw;

    int16_t low = 0;
    int16_t high = 0;

    readAudioWord(
      raw,
      low,
      high
    );

    yield();
  }
}

// ==========================================
// 35. PROCESS RECORDING
// ==========================================

void processRecording() {
  voiceWindows = 0;

  bool success =
    recordConversation();

  if (success) {
    Serial.println(
      "[AGENT] Recording success!"
    );

    setState(RESULT);
  }

  delay(2000);

  clearPreRoll();

  drainMicrophone();

  cooldownUntil =
    millis() + COOLDOWN_MS;

  setState(IDLE);
}

// ==========================================
// 36. CHANGE AUDIO MODE
// ==========================================

void changeAudioMode(
  AudioMode mode
) {
  audioMode = mode;

  Serial.print("[MIC] New mode: ");

  Serial.println(
    audioModeNames[audioMode]
  );

  if (calibrateMicrophone()) {
    cooldownUntil =
      millis() + COOLDOWN_MS;

    setState(IDLE);
  }
}

// ==========================================
// 37. PRINT AGENT STATUS
// ==========================================

void printStatus() {
  Serial.println();
  Serial.println(
    "======= AGENT STATUS ======="
  );

  Serial.print("WiFi: ");

  Serial.println(
    WiFi.status() == WL_CONNECTED
      ? "CONNECTED"
      : "DISCONNECTED"
  );

  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  Serial.print("API: ");
  Serial.println(API_BASE_URL);

  Serial.print("Audio mode: ");

  Serial.println(
    audioModeNames[audioMode]
  );

  Serial.print("Volume: ");
  Serial.println(currentVolume);

  Serial.print("High RMS: ");
  Serial.println(rmsHigh);

  Serial.print("Low RMS: ");
  Serial.println(rmsLow);

  Serial.print("Noise floor: ");
  Serial.println(noiseFloor);

  Serial.print("Threshold: ");
  Serial.println(voiceThreshold);

  Serial.print("Auto recording: ");

  Serial.println(
    autoRecording ? "ON" : "OFF"
  );

  Serial.print("Free RAM: ");

  Serial.println(
    ESP.getFreeHeap()
  );

  Serial.println(
    "============================"
  );
}

// ==========================================
// 38. SERIAL COMMANDS
// ==========================================

bool handleSerial() {
  while (Serial.available()) {
    char command = Serial.read();

    switch (command) {

      case 'r':

        Serial.println(
          "[COMMAND] Manual recording"
        );

        processRecording();

        return true;

      case 'c':

        if (calibrateMicrophone()) {
          setState(IDLE);
        }

        return true;

      case 'a':

        autoRecording =
          !autoRecording;

        voiceWindows = 0;

        clearPreRoll();

        Serial.print("[VAD] Auto: ");

        Serial.println(
          autoRecording
            ? "ON"
            : "OFF"
        );

        break;

      case '1':

        changeAudioMode(
          HIGH_WORD
        );

        return true;

      case '2':

        changeAudioMode(
          LOW_WORD
        );

        return true;

      case '3':

        changeAudioMode(
          MAX_CHANNEL
        );

        return true;

      case 'm':

        Serial.print("[RAM] ");

        Serial.println(
          ESP.getFreeHeap()
        );

        break;

      case 's':

        printStatus();

        break;
    }
  }

  return false;
}

// ==========================================
// 39. DEBUG OUTPUT
// ==========================================

void printDebug() {
  if (
    millis() - lastDebug < 500
  ) {
    return;
  }

  lastDebug = millis();

  Serial.print("Volume:");

  Serial.print(currentVolume);

  Serial.print("\tHigh:");

  Serial.print(rmsHigh);

  Serial.print("\tLow:");

  Serial.print(rmsLow);

  Serial.print("\tThreshold:");

  Serial.print(voiceThreshold);

  Serial.print("\tVoice:");

  Serial.print(
    currentVolume >= voiceThreshold
      ? 1 : 0
  );

  Serial.print("\tHeap:");

  Serial.println(
    ESP.getFreeHeap()
  );
}

// ==========================================
// 40. SETUP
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
    "MINI AI AGENT V4.1"
  );

  Serial.println(
    "ESP8266 + OLED + INMP441"
  );

  Serial.println(
    "============================"
  );

  // Initialize OLED
  Wire.begin(
    OLED_SDA,
    OLED_SCL
  );

  uint8_t address = findOLED();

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

  // Connect WiFi
  if (!connectWiFi()) {
    delay(2000);
  }

  // Initialize microphone
  if (!initMicrophone()) {
    while (true) {
      delay(1000);
    }
  }

  // Calibrate microphone
  if (!calibrateMicrophone()) {
    while (true) {
      delay(1000);
    }
  }

  nextBlink =
    millis() + random(2000, 5000);

  nextEyeMove =
    millis() + random(1500, 4000);

  cooldownUntil =
    millis() + 1000;

  setState(IDLE);

  Serial.println();
  Serial.println("AI AGENT READY");

  Serial.println(
    "r = Manual recording"
  );

  Serial.println(
    "x = Stop recording"
  );

  Serial.println(
    "c = Recalibrate"
  );

  Serial.println(
    "a = Toggle auto recording"
  );

  Serial.println(
    "1 = High word"
  );

  Serial.println(
    "2 = Low word"
  );

  Serial.println(
    "3 = Max channel"
  );

  Serial.println(
    "m = Free RAM"
  );

  Serial.println(
    "s = Status"
  );

  Serial.print("[RAM] Free heap: ");

  Serial.println(
    ESP.getFreeHeap()
  );
}

// ==========================================
// 41. MAIN LOOP
// ==========================================

void loop() {

  // ======================================
  // WIFI RECONNECT
  // ======================================

  if (
    WiFi.status() != WL_CONNECTED
  ) {
    apiClient.stop();

    if (!connectWiFi()) {
      delay(2000);

      return;
    }

    clearPreRoll();

    voiceWindows = 0;

    drainMicrophone();

    cooldownUntil =
      millis() + COOLDOWN_MS;

    setState(IDLE);
  }

  // ======================================
  // SERIAL COMMANDS
  // ======================================

  if (handleSerial()) {
    return;
  }

  // ======================================
  // READ MICROPHONE
  // ======================================

  float volume =
    readVolume();

  if (volume < 0) {
    Serial.println(
      "[MIC] No samples"
    );

    delay(100);

    return;
  }

  currentVolume = volume;

  // ======================================
  // AUTO RECORDING
  // ======================================

  if (
    autoRecording &&
    (int32_t)(
      millis() - cooldownUntil
    ) >= 0
  ) {
    if (
      currentVolume >=
      voiceThreshold
    ) {
      voiceWindows++;
    } else {
      voiceWindows = 0;
    }

    if (
      voiceWindows >=
      MIN_VOICE_WINDOWS
    ) {
      processRecording();

      return;
    }
  }

  // ======================================
  // OLED ANIMATION
  // ======================================

  if (
    millis() - lastRender >= 100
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
