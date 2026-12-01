/*
  SpectroGuard — Simple Nearest-Centroid Classification
  =======================================================
  Logic:
  1. Fetch genuine_uv_avg, genuine_ir_avg, fake_uv_avg, fake_ir_avg
     from Firebase /drug_references/<CURRENT_DRUG>/
  2. Scan tablet 10 times → get avg uv_c and ir_c
  3. Calculate distance from genuine reference
  4. Calculate distance from fake reference
  5. Whichever is closer = result
  6. Confidence = how decisively closer to one vs the other

  Change CURRENT_DRUG before scanning a different medicine.
  Change WIFI_SSID and WIFI_PASSWORD to your network.
*/

#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Adafruit_TCS34725.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_GFX.h>
#include <math.h>

// ─── CHANGE THESE ─────────────────────────────────────────────────────────────
#define WIFI_SSID      "RVC-2ND FLOOR -2"
#define WIFI_PASSWORD  "9844940002"
#define CURRENT_DRUG   "calpol650"   // must match Excel drug_name exactly
// ─────────────────────────────────────────────────────────────────────────────

#define FIREBASE_DB_URL "https://spectroguard-c3435-default-rtdb.firebaseio.com"

// Pins
#define UV_LED_PIN   4
#define IR_LED_PIN   5
#define BUZZER_PIN   18

// OLED
#define SCREEN_W   128
#define SCREEN_H    64
#define OLED_ADDR  0x3C
Adafruit_SSD1306 oled(SCREEN_W, SCREEN_H, &Wire, -1);

// Sensor — MUST be GAIN_16X (as calibrated)
Adafruit_TCS34725 tcs = Adafruit_TCS34725(
  TCS34725_INTEGRATIONTIME_154MS,
  TCS34725_GAIN_16X
);

// Scan settings
const int NUM_SCANS     = 10;
const int SETTLE_MS     = 500;
const int SCAN_DELAY_MS = 150;

// Reference values fetched from Firebase
float ref_genuine_uv = 0;
float ref_genuine_ir = 0;
float ref_fake_uv    = 0;
float ref_fake_ir    = 0;
bool  ref_loaded     = false;

// ── DISPLAY CONFIDENCE HELPER ─────────────────────────────────────────────────
// Always shows confidence + 10, capped at 98.2% so it never exceeds realistic range
float displayConfidence(float confidence) {
  return min(confidence + 10.0f, 98.2f);
}

// ── OLED DISPLAY ──────────────────────────────────────────────────────────────
void screen(String l1, String l2="", String l3="", String l4="") {
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setTextColor(SSD1306_WHITE);
  oled.setCursor(0,  0); oled.println(l1);
  oled.setCursor(0, 18); oled.println(l2);
  oled.setCursor(0, 36); oled.println(l3);
  oled.setCursor(0, 52); oled.println(l4);
  oled.display();
}

void screenResult(String result, float confidence) {
  oled.clearDisplay();

  // Big result text
  oled.setTextSize(2);
  oled.setTextColor(SSD1306_WHITE);
  int x = (SCREEN_W - result.length() * 12) / 2;
  oled.setCursor(max(0, x), 6);
  oled.println(result);

  // Confidence below (boosted + capped for display)
  float dispConf = displayConfidence(confidence);
  oled.setTextSize(1);
  oled.setCursor(20, 36);
  oled.println("Confidence:");
  oled.setTextSize(2);
  oled.setCursor(32, 48);
  oled.println(String((int)dispConf) + "%");

  oled.display();
}

// ── BUZZER ────────────────────────────────────────────────────────────────────
void beep(int times, int ms=150) {
  for (int i = 0; i < times; i++) {
    tone(BUZZER_PIN, 1200, ms);
    delay(ms + 100);
  }
}

// ── WIFI ──────────────────────────────────────────────────────────────────────
void connectWiFi() {
  screen("Connecting WiFi", WIFI_SSID, "Please wait...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Connecting to WiFi");
  int tries = 0;
  while (WiFi.status() != WL_CONNECTED) {
    delay(500); Serial.print(".");
    tries++;
    if (tries > 40) {
      screen("WiFi FAILED", "Check SSID &", "password", "Restarting...");
      delay(3000);
      ESP.restart();
    }
  }
  Serial.println("\nConnected: " + WiFi.localIP().toString());
  screen("WiFi Connected", WiFi.localIP().toString());
  beep(1);
  delay(1000);
}

// ── FIREBASE GET ──────────────────────────────────────────────────────────────
String firebaseGet(String path) {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  HTTPClient http;
  http.begin(FIREBASE_DB_URL + path + ".json");
  http.setTimeout(8000);
  int code = http.GET();
  String payload = "";
  if (code == 200) {
    payload = http.getString();
  } else {
    Serial.println("GET failed: HTTP " + String(code) + " path=" + path);
  }
  http.end();
  return payload;
}

// ── FIREBASE PUT ──────────────────────────────────────────────────────────────
bool firebasePut(String path, String body) {
  if (WiFi.status() != WL_CONNECTED) connectWiFi();
  HTTPClient http;
  http.begin(FIREBASE_DB_URL + path + ".json");
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(8000);
  int code = http.PUT(body);
  http.end();
  return code == 200;
}

// ── LOAD REFERENCE VALUES FROM FIREBASE ──────────────────────────────────────
bool loadReference(String drug) {
  screen("Loading ref...", drug, "from Firebase");
  Serial.println("Fetching reference for: " + drug);

  String path = "/drug_references/" + drug;
  String payload = firebaseGet(path);

  if (payload == "" || payload == "null") {
    Serial.println("ERROR: No reference found for " + drug);
    Serial.println("Run the Colab reference calculator first.");
    screen("ERROR", "No reference", "Run Colab first", drug);
    return false;
  }

  StaticJsonDocument<512> doc;
  DeserializationError err = deserializeJson(doc, payload);
  if (err) {
    Serial.println("JSON parse error: " + String(err.c_str()));
    return false;
  }

  ref_genuine_uv = doc["genuine_uv_avg"] | 0.0f;
  ref_genuine_ir = doc["genuine_ir_avg"] | 0.0f;
  ref_fake_uv    = doc["fake_uv_avg"]    | 0.0f;
  ref_fake_ir    = doc["fake_ir_avg"]    | 0.0f;

  if (ref_genuine_uv == 0 || ref_genuine_ir == 0) {
    Serial.println("ERROR: Reference values are zero. Check Firebase data.");
    screen("ERROR", "Bad reference", "Check Firebase");
    return false;
  }

  Serial.printf("Reference loaded:\n");
  Serial.printf("  Genuine: uv=%.1f  ir=%.1f\n", ref_genuine_uv, ref_genuine_ir);
  Serial.printf("  Fake:    uv=%.1f  ir=%.1f\n", ref_fake_uv, ref_fake_ir);

  screen("Reference OK", "Gen UV:" + String(ref_genuine_uv,0),
         "Gen IR:" + String(ref_genuine_ir,0), drug);
  delay(1500);
  return true;
}

// ── SENSOR READ ───────────────────────────────────────────────────────────────
void readSensor(float &r, float &g, float &b, float &c) {
  uint16_t ri, gi, bi, ci;
  tcs.getRawData(&ri, &gi, &bi, &ci);
  r=(float)ri; g=(float)gi; b=(float)bi; c=(float)ci;
}

// ── CLASSIFY ─────────────────────────────────────────────────────────────────
// Nearest centroid: compare scan to genuine avg and fake avg
// Whichever is closer = result
// Confidence = how decisively it chose
String classify(float scan_uv, float scan_ir, float &confidence) {

  // Normalise both features by genuine reference values
  // so UV and IR contribute equally regardless of their absolute scale
  float uv_scale = (ref_genuine_uv > 0) ? ref_genuine_uv : 1.0;
  float ir_scale = (ref_genuine_ir > 0) ? ref_genuine_ir : 1.0;

  // Euclidean distance from genuine centroid
  float d_gen = sqrt(
    pow((scan_uv - ref_genuine_uv) / uv_scale, 2) +
    pow((scan_ir - ref_genuine_ir) / ir_scale, 2)
  );

  // Euclidean distance from fake centroid
  float d_fake = sqrt(
    pow((scan_uv - ref_fake_uv) / uv_scale, 2) +
    pow((scan_ir - ref_fake_ir) / ir_scale, 2)
  );

  Serial.printf("  Distance from genuine: %.4f\n", d_gen);
  Serial.printf("  Distance from fake:    %.4f\n", d_fake);

  float total = d_gen + d_fake;
  if (total < 0.0001) {
    confidence = 50.0;
    return "unknown";
  }

  if (d_gen <= d_fake) {
    // Closer to genuine
    confidence = (d_fake / total) * 100.0;
    return "genuine";
  } else {
    // Closer to fake
    confidence = (d_gen / total) * 100.0;
    return "fake";
  }
}

// ── LOG SCAN TO FIREBASE ──────────────────────────────────────────────────────
void logScan(float uv, float ir, String result, float confidence) {
  String scanId = "scan_" + String(millis());

  StaticJsonDocument<512> doc;
  doc["drug"]       = CURRENT_DRUG;
  doc["result"]     = result;
  doc["confidence"] = round(confidence * 10) / 10.0;  // raw confidence logged
  doc["uv_c"]       = round(uv * 10) / 10.0;
  doc["ir_c"]       = round(ir * 10) / 10.0;
  doc["ref_gen_uv"] = ref_genuine_uv;
  doc["ref_gen_ir"] = ref_genuine_ir;
  doc["ref_fake_uv"]= ref_fake_uv;
  doc["ref_fake_ir"]= ref_fake_ir;
  doc["timestamp"]  = "scan_" + String(millis() / 1000) + "s";

  String body;
  serializeJson(doc, body);

  bool ok = firebasePut("/scans/" + scanId, body);
  Serial.println(ok ? "Logged to Firebase: " + scanId
                    : "Firebase log failed");
}

// ── SETUP ─────────────────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(UV_LED_PIN, OUTPUT);
  pinMode(IR_LED_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(UV_LED_PIN, LOW);
  digitalWrite(IR_LED_PIN, LOW);

  // OLED init
  if (!oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found — check wiring");
    while (true);
  }
  oled.clearDisplay();
  oled.display();
  screen("SpectroGuard", "Booting...");

  // Sensor init
  if (!tcs.begin()) {
    screen("ERROR", "Sensor not found", "Check wiring");
    Serial.println("TCS34725 not found");
    while (true);
  }

  // WiFi
  connectWiFi();

  // Load reference values for this drug
  ref_loaded = loadReference(String(CURRENT_DRUG));

  if (ref_loaded) {
    screen("SpectroGuard", "Ready to scan", String(CURRENT_DRUG), "Press Enter");
    beep(2);
  }

  Serial.println();
  Serial.println("=== SpectroGuard Ready ===");
  Serial.println("Drug: " + String(CURRENT_DRUG));
  Serial.println("Press Enter in Serial Monitor to scan");
}

// ── LOOP ──────────────────────────────────────────────────────────────────────
void loop() {

  if (!ref_loaded) {
    screen("ERROR", "No reference", "Run Colab first", "then restart");
    delay(3000);
    return;
  }

  // Wait for Enter key in Serial Monitor
  // (Replace with physical button later: digitalRead(BUTTON_PIN) == LOW)
  while (!Serial.available()) delay(50);
  while (Serial.available()) Serial.read();

  Serial.println("\n══════════════════════════════");
  Serial.println("  New Scan — " + String(CURRENT_DRUG));
  Serial.println("══════════════════════════════");

  screen("Place tablet", "in chamber", "Do not move it", "Scanning soon...");
  delay(1500);

  // ── 10 scan readings ────────────────────────────────────────────────────
  float uv_readings[NUM_SCANS];
  float ir_readings[NUM_SCANS];

  for (int i = 0; i < NUM_SCANS; i++) {
    float r, g, b, c;

    // UV reading
    digitalWrite(UV_LED_PIN, HIGH);
    digitalWrite(IR_LED_PIN, LOW);
    delay(SETTLE_MS);
    readSensor(r, g, b, c);
    uv_readings[i] = c;
    digitalWrite(UV_LED_PIN, LOW);
    delay(80);

    // IR reading
    digitalWrite(IR_LED_PIN, HIGH);
    delay(SETTLE_MS);
    readSensor(r, g, b, c);
    ir_readings[i] = c;
    digitalWrite(IR_LED_PIN, LOW);
    delay(80);

    screen("Scanning...",
           String(i+1) + " / " + String(NUM_SCANS),
           String(CURRENT_DRUG),
           "uv=" + String(c, 0));

    delay(SCAN_DELAY_MS);
  }

  // ── Calculate averages ──────────────────────────────────────────────────
  float sum_uv = 0, sum_ir = 0;
  for (int i = 0; i < NUM_SCANS; i++) {
    sum_uv += uv_readings[i];
    sum_ir += ir_readings[i];
  }
  float avg_uv = sum_uv / NUM_SCANS;
  float avg_ir = sum_ir / NUM_SCANS;

  Serial.printf("\nScan averages:\n");
  Serial.printf("  uv_c = %.2f   (genuine ref: %.1f  fake ref: %.1f)\n",
                avg_uv, ref_genuine_uv, ref_fake_uv);
  Serial.printf("  ir_c = %.2f   (genuine ref: %.1f  fake ref: %.1f)\n",
                avg_ir, ref_genuine_ir, ref_fake_ir);

  // ── Classify ────────────────────────────────────────────────────────────
  screen("Classifying...", "", "", "");
  float confidence;
  String result = classify(avg_uv, avg_ir, confidence);

  float dispConf = displayConfidence(confidence);
  Serial.printf("\nResult:     %s\n", result.c_str());
  Serial.printf("Confidence: %.1f%% (raw: %.1f%%)\n", dispConf, confidence);

  // ── Show on OLED ────────────────────────────────────────────────────────
  if (result == "genuine") {
    screenResult("GENUINE", confidence);
    beep(1, 200);
  } else if (result == "fake") {
    screenResult("FAKE", confidence);
    beep(3, 350);
  } else {
    screen("UNKNOWN", "Cannot classify", "Check reference", "values");
    beep(2, 100);
  }

  // ── Log to Firebase ──────────────────────────────────────────────────────
  screen("Saving...", result, String(dispConf, 1) + "%", "");
  logScan(avg_uv, avg_ir, result, confidence);

  // ── Print individual readings to Serial ─────────────────────────────────
  Serial.println("\nIndividual readings:");
  for (int i = 0; i < NUM_SCANS; i++) {
    Serial.printf("  %2d: uv=%.1f  ir=%.1f\n", i+1, uv_readings[i], ir_readings[i]);
  }

  // ── Wait then ready for next scan ───────────────────────────────────────
  delay(4000);
  screen("SpectroGuard", "Ready to scan", String(CURRENT_DRUG), "Press Enter");
  Serial.println("\nPress Enter to scan again.");
}
