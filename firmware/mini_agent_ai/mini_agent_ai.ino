
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <Wire.h>
#include <I2S.h>
#include <core_esp8266_i2s.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <math.h>

#include "config.h"

// ==========================================
// 1. OLED
// ==========================================

Adafruit_SSD1306 display(
  128,
  64,
  &Wire,
  -1
);

bool oledReady = false;

// ==========================================
// 2. AGENT STATE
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

// ==========================================
// 3. AUDIO VARIABLES
// ==========================================

#define BUFFER_WORDS 256

uint32_t audioBuffer[BUFFER_WORDS];

float noiseFloor = 0;
float voiceThreshold = 10;
float currentVolume = 0;

int voiceWindows = 0;

unsigned long lastRender = 0;
unsigned long lastDebug = 0;
unsigned long lastAttempt = 0;
unsigned long cooldownUntil = 0;

// ==========================================
// 4. OLED DETECTION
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
// 5. CENTERED TEXT
// ==========================================

void drawText(
  const String& text,
  int y
) {
  if (!oledReady) return;

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  int x = (128 - text.length() * 6) / 2;

  display.setCursor(max(0, x), y);
  display.print(text);
}

// ==========================================
// 6. DRAW FACE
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
    23, y, 25, height,
    5, SSD1306_WHITE
  );

  display.fillRoundRect(
    80, y, 25, height,
    5, SSD1306_WHITE
  );
}

void drawSmile() {
  for (int i = 0; i <= 22; i++) {

    float t = (float)i / 22;

    int y = 43 + 28 * t * (1 - t);

    display.fillCircle(
      53 + i,
      y,
      1,
      SSD1306_WHITE
    );
  }
}

void drawVisualizer() {

  for (int i = 0; i < 9; i++) {

    int h = random(3, 18);

    display.fillRoundRect(
      39 + i * 6,
      44 - h / 2,
      4,
      h,
      1,
      SSD1306_WHITE
    );
  }
}

// ==========================================
// 7. RENDER SCREEN
// ==========================================

void renderFace() {

  if (!oledReady) return;

  display.clearDisplay();

  switch (currentState) {

    case CONNECTING:

      drawText("MINI AI AGENT", 10);
      drawText("Connecting WiFi", 30);
      drawText("Please wait...", 45);

      break;

    case CALIBRATING:

      drawText("CALIBRATING", 15);
      drawText("Please quiet", 35);

      break;

    case IDLE:

      drawEyes(
        28,
        millis() % 4000 < 130
      );

      drawSmile();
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
      drawText("RECORDING...", 56);

      break;

    case THINKING:

      drawEyes(25);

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

      drawEyes(20);
      drawText("Audio received!", 40);
      drawText("Upload success", 54);

      break;

    case ERROR_STATE:

      display.drawLine(
        28, 10, 45, 30,
        SSD1306_WHITE
      );

      display.drawLine(
        45, 10, 28, 30,
        SSD1306_WHITE
      );

      display.drawLine(
        83, 10, 100, 30,
        SSD1306_WHITE
      );

      display.drawLine(
        100, 10, 83, 30,
        SSD1306_WHITE
      );

      drawText("CONNECTION ERROR", 42);

      break;
  }

  display.display();
}

// ==========================================
// 8. CHANGE STATE
// ==========================================

void setState(AgentState state) {

  currentState = state;

  Serial.print("State: ");
  Serial.println((int)state);

  renderFace();
}

// ==========================================
// 9. WIFI CONNECTION
// ==========================================

bool connectWiFi() {

  setState(CONNECTING);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);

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
    Serial.println("WiFi failed");
    return false;
  }

  Serial.println("WiFi connected");

  Serial.print("IP Address: ");
  Serial.println(WiFi.localIP());

  Serial.print("RSSI: ");
  Serial.println(WiFi.RSSI());

  return true;
}

// ==========================================
// 10. CHECK BACKEND
// ==========================================

bool checkBackend() {

  WiFiClient client;

  if (!client.connect(API_HOST, API_PORT)) {

    Serial.println("Backend unavailable");
    return false;
  }

  client.print(
    String("GET /api/health HTTP/1.1\r\n") +
    "Host: " + API_HOST + "\r\n" +
    "Connection: close\r\n\r\n"
  );

  client.setTimeout(3000);

  String status =
    client.readStringUntil('\n');

  Serial.println(status);

  client.stop();

  return status.startsWith("HTTP/1.1 200");
}

// ==========================================
// 11. MICROPHONE VOLUME
// ==========================================

float readVolume() {

  double sumA = 0;
  double sumB = 0;

  double squareA = 0;
  double squareB = 0;

  int count = 0;

  unsigned long started = millis();

  while (millis() - started < 40) {

    int16_t a;
    int16_t b;

    if (i2s_read_sample(&a, &b, false)) {

      sumA += a;
      sumB += b;

      squareA += (double)a * a;
      squareB += (double)b * b;

      count++;
    }

    yield();
  }

  if (count == 0) return -1;

  double meanA = sumA / count;
  double meanB = sumB / count;

  double rmsA = sqrt(
    max(
      0.0,
      squareA / count -
      meanA * meanA
    )
  );

  double rmsB = sqrt(
    max(
      0.0,
      squareB / count -
      meanB * meanB
    )
  );

  return max(rmsA, rmsB);
}

// ==========================================
// 12. CALIBRATION
// ==========================================

bool calibrateMicrophone() {

  setState(CALIBRATING);

  double total = 0;
  int count = 0;

  unsigned long started = millis();

  while (millis() - started < 3000) {

    float volume = readVolume();

    if (volume >= 0) {

      total += volume;
      count++;
    }

    yield();
  }

  if (count == 0) return false;

  noiseFloor = total / count;

  voiceThreshold = max(
    MIN_THRESHOLD,
    noiseFloor * VAD_SENSITIVITY
  );

  Serial.print("Noise floor: ");
  Serial.println(noiseFloor);

  Serial.print("Voice threshold: ");
  Serial.println(voiceThreshold);

  return true;
}

// ==========================================
// 13. RELIABLE SOCKET WRITE
// ==========================================

bool writeAll(
  WiFiClient& client,
  const uint8_t* data,
  size_t length
) {

  size_t sent = 0;

  unsigned long lastProgress = millis();

  while (sent < length) {

    if (!client.connected()) {
      return false;
    }

    size_t written = client.write(
      data + sent,
      length - sent
    );

    if (written > 0) {

      sent += written;

      lastProgress = millis();
    }

    if (
      millis() - lastProgress > 3000
    ) {
      return false;
    }

    yield();
  }

  return true;
}

// ==========================================
// 14. SEND CHUNK
// ==========================================

bool sendChunk(
  WiFiClient& client,
  const uint8_t* data,
  size_t length
) {

  if (length == 0) return true;

  char header[20];

  int headerLength = snprintf(
    header,
    sizeof(header),
    "%x\r\n",
    (unsigned int)length
  );

  if (!writeAll(
    client,
    (const uint8_t*)header,
    headerLength
  )) return false;

  if (!writeAll(
    client,
    data,
    length
  )) return false;

  return writeAll(
    client,
    (const uint8_t*)"\r\n",
    2
  );
}

// ==========================================
// 15. STREAM AUDIO TO BACKEND
// ==========================================

bool recordAndUpload() {

  if (
    WiFi.status() != WL_CONNECTED
  ) {
    return false;
  }

  setState(LISTENING);

  WiFiClient client;

  client.setNoDelay(true);
  client.setTimeout(10000);

  if (
    !client.connect(
      API_HOST,
      API_PORT
    )
  ) {
    Serial.println("API connection failed");
    return false;
  }

  setState(RECORDING);

  String headers =
    String("POST ") + API_PATH +
    " HTTP/1.1\r\n";

  headers += String("Host: ") +
    API_HOST + "\r\n";

  headers +=
    "Content-Type: application/octet-stream\r\n";

  headers +=
    "Transfer-Encoding: chunked\r\n";

  headers +=
    "Connection: close\r\n";

  headers += String("X-Device-Token: ") +
    DEVICE_TOKEN + "\r\n";

  headers += String("X-Device-Id: ") +
    DEVICE_ID + "\r\n";

  headers += String("X-Sample-Rate: ") +
    SAMPLE_RATE + "\r\n";

  headers += String("X-Bits: ") +
    I2S_BITS + "\r\n";

  headers += String("X-Duration-Ms: ") +
    (RECORD_SECONDS * 1000) + "\r\n";

  headers += "\r\n";

  if (!writeAll(
    client,
    (const uint8_t*)headers.c_str(),
    headers.length()
  )) {
    client.stop();
    return false;
  }

  // Drain old samples for a bounded time
  unsigned long drainStart = millis();

  while (millis() - drainStart < 20) {

    int16_t a, b;

    i2s_read_sample(&a, &b, false);

    yield();
  }

  // Capture audio
  unsigned long started = millis();

  size_t index = 0;

  uint32_t totalWords = 0;

  while (
    millis() - started <
    RECORD_SECONDS * 1000UL
  ) {

    int16_t lowWord;
    int16_t highWord;

    if (i2s_read_sample(
      &lowWord,
      &highWord,
      false
    )) {

      uint32_t raw =
        ((uint32_t)(uint16_t)highWord << 16) |
        (uint16_t)lowWord;

      audioBuffer[index++] = raw;

      totalWords++;

      if (index >= BUFFER_WORDS) {

        if (!sendChunk(
          client,
          (const uint8_t*)audioBuffer,
          index * sizeof(uint32_t)
        )) {

          client.stop();
          return false;
        }

        index = 0;
      }
    }

    yield();
  }

  // Remaining samples
  if (index > 0) {

    if (!sendChunk(
      client,
      (const uint8_t*)audioBuffer,
      index * sizeof(uint32_t)
    )) {

      client.stop();
      return false;
    }
  }

  // End HTTP chunked body
  if (!writeAll(
    client,
    (const uint8_t*)"0\r\n\r\n",
    5
  )) {

    client.stop();
    return false;
  }

  Serial.print("Words sent: ");
  Serial.println(totalWords);

  Serial.print("Bytes sent: ");
  Serial.println(totalWords * 4);

  setState(THINKING);

  // Read backend response
  String status =
    client.readStringUntil('\n');

  Serial.println(status);

  bool success =
    totalWords > 0 &&
    status.startsWith("HTTP/1.1 200");

  unsigned long responseStart = millis();

  while (
    (client.connected() || client.available()) &&
    millis() - responseStart < 10000
  ) {

    while (client.available()) {
      Serial.write(client.read());
    }

    yield();
  }

  Serial.println();

  client.stop();

  return success;
}

// ==========================================
// 16. HANDLE RECORDING
// ==========================================

void handleRecording() {

  voiceWindows = 0;

  bool success = recordAndUpload();

  if (success) {

    setState(RESULT);

  } else {

    Serial.println("Upload failed");

    setState(ERROR_STATE);
  }

  delay(2000);

  cooldownUntil = millis() + 1500;

  setState(IDLE);
}

// ==========================================
// 17. SERIAL DEBUG
// ==========================================

void printDebug() {

  if (
    millis() - lastDebug < 500
  ) return;

  lastDebug = millis();

  Serial.print("Volume:");
  Serial.print(currentVolume);

  Serial.print("\tThreshold:");
  Serial.print(voiceThreshold);

  Serial.print("\tHeap:");
  Serial.println(ESP.getFreeHeap());
}

// ==========================================
// 18. SETUP
// ==========================================

void setup() {

  Serial.begin(115200);

  delay(500);

  randomSeed(micros());

  // OLED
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

  // WiFi
  if (!connectWiFi()) {

    setState(ERROR_STATE);
  }

  if (WiFi.status() == WL_CONNECTED) {
    checkBackend();
  }

  // I2S
  if (!i2s_set_bits(I2S_BITS)) {

    Serial.println("I2S bits error");

    setState(ERROR_STATE);

    while (true) delay(1000);
  }

  if (!i2s_rxtx_begin(true, false)) {

    Serial.println("I2S init error");

    setState(ERROR_STATE);

    while (true) delay(1000);
  }

  i2s_set_rate(SAMPLE_RATE);

  delay(1000);

  if (!calibrateMicrophone()) {

    Serial.println("Calibration failed");

    setState(ERROR_STATE);

    while (true) delay(1000);
  }

  setState(IDLE);

  Serial.println("AI Agent Ready!");

  Serial.println("r = Manual record");
  Serial.println("c = Recalibrate");
  Serial.println("m = Free RAM");
}

// ==========================================
// 19. MAIN LOOP
// ==========================================

void loop() {

  // WiFi reconnection
  if (
    WiFi.status() != WL_CONNECTED
  ) {

    if (
      millis() - lastAttempt > 5000
    ) {

      lastAttempt = millis();

      if (connectWiFi()) {

        setState(IDLE);

      } else {

        setState(ERROR_STATE);
      }
    }

    delay(100);

    return;
  }

  // Serial commands
  while (Serial.available()) {

    char command = Serial.read();

    if (command == 'r') {

      handleRecording();

      return;
    }

    if (command == 'c') {

      if (calibrateMicrophone()) {
        setState(IDLE);
      } else {
        setState(ERROR_STATE);
      }
    }

    if (command == 'm') {

      Serial.println(
        ESP.getFreeHeap()
      );
    }
  }

  // Microphone VAD
  float volume = readVolume();

  if (volume < 0) {

    Serial.println("No audio data");

    delay(100);

    return;
  }

  currentVolume = volume;

  if (
    (int32_t)(millis() - cooldownUntil) >= 0
  ) {

    if (
      currentVolume >= voiceThreshold
    ) {

      voiceWindows++;

    } else {

      voiceWindows = 0;
    }

    if (voiceWindows >= 3) {

      handleRecording();

      return;
    }
  }

  if (millis() - lastRender >= 100) {

    lastRender = millis();

    renderFace();
  }

  printDebug();

  yield();
}
