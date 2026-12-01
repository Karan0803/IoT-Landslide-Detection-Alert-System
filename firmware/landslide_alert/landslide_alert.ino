/*
 * IoT Based Landslide Detection and Alert System
 * Board  : ESP32 DevKit V1
 * Author : Karan K
 *
 * Sensors : Soil moisture (analog), Rain sensor (analog), MPU6050 (tilt),
 *           SW-420 vibration sensor (digital)
 * Outputs : Green / Yellow / Red LEDs, buzzer, SIM800L SMS alert,
 *           ThingSpeak cloud dashboard over Wi-Fi
 *
 * Before uploading: copy secrets.example.h to secrets.h and fill in
 * your Wi-Fi name, password, ThingSpeak key and alert phone number.
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include "secrets.h"

// ---------------- Pin map ----------------
const int SOIL_PIN      = 34;   // ADC1 (works while Wi-Fi is on)
const int RAIN_PIN      = 35;   // ADC1
const int VIBRATION_PIN = 27;   // SW-420 digital output
const int LED_GREEN     = 26;
const int LED_YELLOW    = 32;
const int LED_RED       = 33;
const int BUZZER_PIN    = 25;
const int GSM_RX        = 16;   // ESP32 RX2  <- SIM800L TX
const int GSM_TX        = 17;   // ESP32 TX2  -> SIM800L RX
const uint8_t MPU_ADDR  = 0x68;

// ---------------- Calibration ----------------
// Read the raw ADC value with the probe in dry soil and in wet soil,
// then put those numbers here.
const int SOIL_DRY_RAW = 3500;
const int SOIL_WET_RAW = 1400;
const int RAIN_DRY_RAW = 4095;
const int RAIN_WET_RAW = 1200;

// ---------------- Thresholds ----------------
const float SOIL_HIGH      = 70.0;  // % saturation
const float SOIL_MEDIUM    = 50.0;
const float RAIN_HEAVY     = 60.0;  // % wetness of rain board
const float TILT_HIGH_DEG  = 5.0;   // change from installation angle
const float TILT_MED_DEG   = 2.0;
const int   VIB_HIGH       = 10;    // pulses per second
const int   VIB_MEDIUM     = 3;

// ---------------- Timing ----------------
const unsigned long SAMPLE_MS      = 1000;
const unsigned long CLOUD_MS       = 20000;   // ThingSpeak free: >= 15 s
const unsigned long SMS_COOLDOWN_MS = 5UL * 60UL * 1000UL;

enum RiskLevel { SAFE = 0, WARNING = 1, DANGER = 2 };
const char *LEVEL_NAME[] = { "SAFE", "WARNING", "DANGER" };

volatile int vibrationPulses = 0;
float baselineTilt = 0;
RiskLevel lastSmsLevel = SAFE;
unsigned long lastSmsTime = 0;
unsigned long lastCloudTime = 0;
unsigned long lastSampleTime = 0;

struct Reading {
  float soil;      // %
  float rain;      // %
  float tilt;      // degrees change from baseline
  int   vibration; // pulses in last second
  int   score;
  RiskLevel level;
};

void IRAM_ATTR onVibration() { vibrationPulses++; }

// ---------- MPU6050 ----------
bool mpuInit() {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x6B);  // PWR_MGMT_1
  Wire.write(0x00);  // wake up
  return Wire.endTransmission() == 0;
}

// Angle between the sensor's Z axis and gravity, in degrees
float readTiltDeg() {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x3B);  // ACCEL_XOUT_H
  if (Wire.endTransmission(false) != 0) return NAN;
  if (Wire.requestFrom(MPU_ADDR, (uint8_t)6) != 6) return NAN;
  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();
  int16_t ax = (int16_t)((b[0] << 8) | b[1]);
  int16_t ay = (int16_t)((b[2] << 8) | b[3]);
  int16_t az = (int16_t)((b[4] << 8) | b[5]);
  float mag = sqrt((float)ax * ax + (float)ay * ay + (float)az * az);
  if (mag < 1) return NAN;
  return acos(az / mag) * 180.0 / PI;
}

float calibrateBaselineTilt() {
  float sum = 0; int n = 0;
  for (int i = 0; i < 50; i++) {
    float t = readTiltDeg();
    if (!isnan(t)) { sum += t; n++; }
    delay(20);
  }
  return n ? sum / n : 0;
}

// ---------- Analog helpers ----------
int readAveraged(int pin) {
  long sum = 0;
  for (int i = 0; i < 16; i++) { sum += analogRead(pin); delayMicroseconds(200); }
  return sum / 16;
}

float rawToPercent(int raw, int dryRaw, int wetRaw) {
  float p = (float)(dryRaw - raw) * 100.0 / (dryRaw - wetRaw);
  return constrain(p, 0, 100);
}

// ---------- Risk logic ----------
Reading takeReading() {
  Reading r;
  r.soil = rawToPercent(readAveraged(SOIL_PIN), SOIL_DRY_RAW, SOIL_WET_RAW);
  r.rain = rawToPercent(readAveraged(RAIN_PIN), RAIN_DRY_RAW, RAIN_WET_RAW);

  float t = readTiltDeg();
  r.tilt = isnan(t) ? 0 : fabs(t - baselineTilt);

  noInterrupts();
  r.vibration = vibrationPulses;
  vibrationPulses = 0;
  interrupts();

  int s = 0;
  if (r.soil > SOIL_HIGH) s += 2; else if (r.soil > SOIL_MEDIUM) s += 1;
  if (r.rain > RAIN_HEAVY) s += 1;
  if (r.tilt > TILT_HIGH_DEG) s += 3; else if (r.tilt > TILT_MED_DEG) s += 1;
  if (r.vibration > VIB_HIGH) s += 2; else if (r.vibration > VIB_MEDIUM) s += 1;
  r.score = s;
  r.level = (s >= 4) ? DANGER : (s >= 2) ? WARNING : SAFE;
  return r;
}

void showLevel(RiskLevel level) {
  digitalWrite(LED_GREEN,  level == SAFE);
  digitalWrite(LED_YELLOW, level == WARNING);
  digitalWrite(LED_RED,    level == DANGER);
  if (level == DANGER)       digitalWrite(BUZZER_PIN, HIGH);
  else if (level == WARNING) { digitalWrite(BUZZER_PIN, HIGH); delay(100); digitalWrite(BUZZER_PIN, LOW); }
  else                       digitalWrite(BUZZER_PIN, LOW);
}

// ---------- Wi-Fi + ThingSpeak ----------
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) delay(250);
  Serial.println(WiFi.status() == WL_CONNECTED ? "Wi-Fi connected" : "Wi-Fi not available");
}

void sendToCloud(const Reading &r) {
  connectWiFi();
  if (WiFi.status() != WL_CONNECTED) return;
  HTTPClient http;
  String url = String("http://api.thingspeak.com/update?api_key=") + THINGSPEAK_API_KEY +
               "&field1=" + String(r.soil, 1) + "&field2=" + String(r.rain, 1) +
               "&field3=" + String(r.tilt, 2) + "&field4=" + r.vibration +
               "&field5=" + r.score + "&field6=" + (int)r.level;
  http.begin(url);
  int code = http.GET();
  Serial.printf("ThingSpeak response: %d\n", code);
  http.end();
}

// ---------- SIM800L SMS ----------
bool gsmCommand(const char *cmd, const char *expect, unsigned long timeoutMs) {
  while (Serial2.available()) Serial2.read();
  Serial2.println(cmd);
  String resp; unsigned long start = millis();
  while (millis() - start < timeoutMs) {
    while (Serial2.available()) resp += (char)Serial2.read();
    if (resp.indexOf(expect) >= 0) return true;
  }
  return false;
}

void sendSms(const Reading &r) {
  char msg[160];
  snprintf(msg, sizeof(msg),
           "LANDSLIDE %s! Soil:%.0f%% Rain:%.0f%% Tilt:%.1fdeg Vib:%d/s. Move to a safe place.",
           LEVEL_NAME[r.level], r.soil, r.rain, r.tilt, r.vibration);
  if (!gsmCommand("AT+CMGF=1", "OK", 2000)) { Serial.println("GSM not responding"); return; }
  String cmd = String("AT+CMGS=\"") + ALERT_PHONE + "\"";
  if (!gsmCommand(cmd.c_str(), ">", 5000)) { Serial.println("GSM prompt failed"); return; }
  Serial2.print(msg);
  Serial2.write(26);  // Ctrl+Z sends the SMS
  Serial.println("SMS sent");
}

void maybeAlert(const Reading &r) {
  if (r.level == SAFE) { lastSmsLevel = SAFE; return; }
  bool escalated = r.level > lastSmsLevel;
  bool cooledDown = millis() - lastSmsTime > SMS_COOLDOWN_MS;
  if (escalated || cooledDown) {
    sendSms(r);
    lastSmsLevel = r.level;
    lastSmsTime = millis();
  }
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(9600, SERIAL_8N1, GSM_RX, GSM_TX);
  Wire.begin(21, 22);

  pinMode(LED_GREEN, OUTPUT);
  pinMode(LED_YELLOW, OUTPUT);
  pinMode(LED_RED, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(VIBRATION_PIN, INPUT);
  attachInterrupt(digitalPinToInterrupt(VIBRATION_PIN), onVibration, RISING);
  analogReadResolution(12);

  if (!mpuInit()) Serial.println("MPU6050 not found - check wiring");
  baselineTilt = calibrateBaselineTilt();
  Serial.printf("Baseline tilt: %.2f deg\n", baselineTilt);

  connectWiFi();
  Serial.println("Landslide monitor started");
}

void loop() {
  if (millis() - lastSampleTime < SAMPLE_MS) return;
  lastSampleTime = millis();

  Reading r = takeReading();
  Serial.printf("Soil %.1f%% | Rain %.1f%% | Tilt %.2f | Vib %d | Score %d | %s\n",
                r.soil, r.rain, r.tilt, r.vibration, r.score, LEVEL_NAME[r.level]);

  showLevel(r.level);
  maybeAlert(r);

  if (millis() - lastCloudTime >= CLOUD_MS) {
    lastCloudTime = millis();
    sendToCloud(r);
  }
}
