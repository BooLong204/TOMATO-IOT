#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h> // <- Bạn đã include đúng thư viện này
#include <DHT.h>
#include <BH1750.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <math.h>

// ==== FIX tương thích attenuation cho mọi phiên bản ESP32 core ====
#include "driver/adc.h"      // định nghĩa ADC_ATTEN_DB_11 (core 3.x)
#include "esp32-hal-adc.h"   // analogSetPinAttenuation()

#ifndef ADC_ATTEN_ENUM
  #if defined(ADC_ATTEN_DB_11)
    #define ADC_ATTEN_ENUM ADC_ATTEN_DB_11
  #elif defined(ADC_ATTENDB_11)
    #define ADC_ATTEN_ENUM ADC_ATTENDB_11
  #elif defined(ADC_11db)
    // core cũ dùng số nguyên; ép về enum
    #define ADC_ATTEN_ENUM ((adc_attenuation_t)ADC_11db)
  #else
    // fallback (3 ≈ 11 dB trên đa số bản)
    #define ADC_ATTEN_ENUM ((adc_attenuation_t)3)
  #endif
#endif

// ===== OLED =====
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET   -1
#define OLED_ADDR    0x3C

// =================================================================
// LỖI #1: SỬA TỪ Adafruit_SSD1306 THÀNH Adafruit_SH110X
// =================================================================
//
// =================================================================
// LỖI #4 (SỬA LỖI TRỪU TƯỢNG): SỬA TỪ Adafruit_SH110X (lớp cha)
// THÀNH Adafruit_SH1106G (lớp con cụ thể cho 128x64)
// =================================================================
Adafruit_SH1106G display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);


// ===== Cảm biến =====
const int SOIL_PIN = 34;   // FC-28 AO -> GPIO34 (ADC1)
const int DHT_PIN  = 4;    // DHT11 DATA -> GPIO4
#define DHTTYPE DHT11
const int LED_PIN  = 27;   // Relay LED
const int FAN_PIN  = 26;   // Relay FAN 12V
const int PUMP_PIN = 25;   // Relay PUMP 12V


// Reuse LED pin nếu bạn muốn đèn cảnh báo trùng LED1
// Hoặc chọn 1 chân riêng cho đèn cảnh báo:
#ifndef LIGHT_PIN
#define LIGHT_PIN 2     // ví dụ: GPIO2, sửa theo phần cứng của bạn
#endif



// ===== ACS712 =====
const int   ACS_PIN          = 35;     // OUT -> GPIO35 (ADC1)
const float ADC_REF_V        = 3.3f;   // ADC ref ~3.3 V
const int   ADC_RES          = 4095;   // 12-bit
const float ACS_SENS_V_PER_A = 0.100f; // 0.185f(5A) | 0.100f(20A) | 0.066f(30A)
float acsVzero           = 1.65f;  // sẽ calibrate ở setup
bool  acMeasureRMS         = false;  // false=DC, true=AC RMS

DHT dht(DHT_PIN, DHTTYPE);
BH1750 lightMeter;

// ===== Soil calib =====
const int NUM_SAMPLES = 10;
int adc_air   = 4000;  // khô
int adc_water = 2000;  // ướt

// ===== WiFi + MQTT =====
const char *ssid         = "Linh Nguyen 5G";
const char *password     = "88888888";
const char *mqtt_broker  = "1561a194af06490ab8eb9f2eca10dee7.s1.eu.hivemq.cloud";
const char *mqtt_username= "xuanvu";
const char *mqtt_password= "Xuanvu1502@@@";
const int   mqtt_port    = 8883;

// --- Topic SUB ---
const char *sub_topic_led   = "MQTT_ESP32/LED1";
const char *sub_topic_fan   = "MQTT_ESP32/FAN1";
const char *sub_topic_pump  = "MQTT_ESP32/PUMP1";
const char *sub_topic_mode  = "MQTT_ESP32/MODE";
// ==== NEW: LIGHT topics ====
const char* SUB_LIGHT         = "MQTT_ESP32/LIGHT";




// --- Topic PUB ---
const char *pub_topic_led   = "MQTT_ESP32/LED1/status";
const char *pub_topic_fan   = "MQTT_ESP32/FAN1/status";
const char *pub_topic_pump  = "MQTT_ESP32/PUMP1/status";
const char *pub_sensors     = "MQTT_ESP32/sensors";
const char *pub_topic_mode  = "MQTT_ESP32/MODE/status";
const char* PUB_LIGHT_STATUS = "MQTT_ESP32/LIGHT/status";
WiFiClientSecure espClient;
PubSubClient client(espClient);

// ===== Trạng thái =====
bool ledState  = false;
bool fanState  = false;
bool pumpState = false;
bool autoMode  = false;     // false=THU CONG, true=TU DONG

// ===== Buttons (có hiệu lực cả khi AUTO) =====
const int BTN_LED_PIN  = 18;   // nút LED
const int BTN_FAN_PIN  = 19;   // nút FAN
const int BTN_PUMP_PIN = 23;   // nút PUMP

volatile bool btnLedIRQ  = false;
volatile bool btnFanIRQ  = false;
volatile bool btnPumpIRQ = false;

uint32_t btnLedLastMs  = 0;
uint32_t btnFanLastMs  = 0;
uint32_t btnPumpLastMs = 0;

const uint32_t BTN_DEBOUNCE_MS = 120;

// Manual override để AUTO không giật lại ngay
const uint32_t OVERRIDE_MS = 10000; // 10 giây
uint32_t ledOverrideUntil  = 0;
uint32_t fanOverrideUntil  = 0;
uint32_t pumpOverrideUntil = 0;

void IRAM_ATTR isrBtnLED()  { btnLedIRQ  = true; }
void IRAM_ATTR isrBtnFAN()  { btnFanIRQ  = true; }
void IRAM_ATTR isrBtnPUMP() { btnPumpIRQ = true; }

unsigned long prevMs = 0;
const unsigned long intervalMs = 5000; // gửi mỗi 5s

// ===== Ngưỡng & Hysteresis =====
const float LUX_DARK_MAX   = 100;
const float LUX_BRIGHT_MIN = 1000;
const int   SOIL_DRY_MAX   = 30;
const int   SOIL_WET_MIN   = 70;
const float TEMP_COOL_MAX  = 25;
const float TEMP_HOT_MIN   = 35;

const float LUX_ON_MAX     = 120;    // lux < 120 -> bật đèn
const float LUX_OFF_MIN    = 200;    // lux > 200 -> tắt đèn
const float TEMP_FAN_ON    = 33.0;   // >= 33 bật quạt
const float TEMP_FAN_OFF = 30.0;   // <= 30 tắt quạt
const int   SOIL_PUMP_ON   = 30;   // <= 30 bật bơm
const int   SOIL_PUMP_OFF = 45;   // >= 45 tắt bơm

// ===== Helpers =====
int readSoilADC() {
  long acc = 0;
  for (int i = 0; i < NUM_SAMPLES; i++) { acc += analogRead(SOIL_PIN); delay(3); }
  return (int)(acc / NUM_SAMPLES);
}
int adcToPercent(int raw, int dryADC, int wetADC) {
  if (dryADC == wetADC) return 0;
  long num = (long)dryADC - raw;
  long den = (long)dryADC - wetADC;
  int pct = (int)(100L * num / den);
  if (pct < 0)   pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

// ===== ACS712 =====
void calibrateACS() {
  const int N = 800;
  long acc = 0;
  for (int i = 0; i < N; i++) { acc += analogRead(ACS_PIN); delay(2); }
  float v = (acc / (float)N) * (ADC_REF_V / ADC_RES);
  acsVzero = v;
}
float readCurrentDC() {
  const int N = 80;
  long acc = 0;
  for (int i = 0; i < N; i++) { acc += analogRead(ACS_PIN); delayMicroseconds(200); }
  float v = (acc / (float)N) * (ADC_REF_V / ADC_RES);
  return (v - acsVzero) / ACS_SENS_V_PER_A;
}
float readCurrentACRMS(unsigned long window_ms = 120) {
  unsigned long t0 = millis();
  double sumsq = 0.0;
  unsigned long n = 0;
  while (millis() - t0 < window_ms) {
    int raw = analogRead(ACS_PIN);
    float v = raw * (ADC_REF_V / ADC_RES) - acsVzero;
    sumsq += (double)v * (double)v;
    n++;
    delayMicroseconds(150);
  }
  if (n == 0) return 0.0f;
  float vrms = sqrt(sumsq / (double)n);
  return vrms / ACS_SENS_V_PER_A;
}

// ===== Publish =====
void publishStatusLED(const char* status) {
  StaticJsonDocument<128> doc; doc["status"] = status;
  char buffer[128]; serializeJson(doc, buffer);
  client.publish(pub_topic_led, buffer);
}
void publishStatusFAN(const char* status) {
  StaticJsonDocument<128> doc; doc["status"] = status;
  char buffer[128]; serializeJson(doc, buffer);
  client.publish(pub_topic_fan, buffer);
}
void publishStatusPUMP(const char* status) {
  StaticJsonDocument<128> doc; doc["status"] = status;
  char buffer[128]; serializeJson(doc, buffer);
  client.publish(pub_topic_pump, buffer);
}
void publishStatusMODE() {
  StaticJsonDocument<128> doc; doc["mode"] = autoMode ? "AUTO" : "MANUAL";
  char buffer[128]; serializeJson(doc, buffer);
  client.publish(pub_topic_mode, buffer, true);
}

// ===== Điều khiển =====
void handleLedCmd(const char* cmd) {
  if (strcmp(cmd, "on") == 0)  { ledState = true;  digitalWrite(LED_PIN, HIGH); publishStatusLED("LED ON"); }
  else if (strcmp(cmd, "off")==0){ ledState = false; digitalWrite(LED_PIN, LOW);  publishStatusLED("LED OFF");}
}
void handleFanCmd(const char* cmd) {
  if (strcmp(cmd, "on") == 0)  { fanState = true;  digitalWrite(FAN_PIN, HIGH); publishStatusFAN("FAN ON"); }
  else if (strcmp(cmd, "off")==0){ fanState = false; digitalWrite(FAN_PIN, LOW);  publishStatusFAN("FAN OFF");}
}
void handlePumpCmd(const char* cmd) {
  if (strcmp(cmd, "on") == 0)  { pumpState = true;  digitalWrite(PUMP_PIN, HIGH); publishStatusPUMP("PUMP ON"); }
  else if (strcmp(cmd, "off")==0){ pumpState = false; digitalWrite(PUMP_PIN, LOW);  publishStatusPUMP("PUMP OFF");}
}

// ===== MQTT callback =====
void callback(char *topic, byte *payload, unsigned int length) {
  String message; message.reserve(length+1);
  for (unsigned int i = 0; i < length; i++) message += (char)payload[i];

  // MODE
  if (String(topic) == String(sub_topic_mode)) {
    DynamicJsonDocument d(128);
    if (deserializeJson(d, message) == DeserializationError::Ok) {
      const char* m = d["mode"] | "";
      if (String(m).equalsIgnoreCase("AUTO"))   autoMode = true;
      else if (String(m).equalsIgnoreCase("MANUAL")) autoMode = false;
      publishStatusMODE();
    }
    return;
  }

  // ==== NEW: LIGHT control on dedicated topic ====
  if (String(topic) == String(SUB_LIGHT)) {
    DynamicJsonDocument d(128);
    if (deserializeJson(d, message) == DeserializationError::Ok) {
      String v = String(d["light"] | "");
      v.toLowerCase();

      if (v == "on") {
        digitalWrite(LIGHT_PIN, HIGH);
        pubLightStatus(true);
      } else if (v == "off") {
        digitalWrite(LIGHT_PIN, LOW);
        pubLightStatus(false);
      } else {
        // Giá trị không hợp lệ -> phản hồi trạng thái hiện tại
        bool isOn = (digitalRead(LIGHT_PIN) == HIGH);
        pubLightStatus(isOn);
      }
    } else {
      // JSON không hợp lệ -> phản hồi trạng thái hiện tại
      bool isOn = (digitalRead(LIGHT_PIN) == HIGH);
      pubLightStatus(isOn);
    }
    return; // đã xử lý LIGHT, thoát callback
  }

  // Lệnh tay từ MQTT: có hiệu lực cả khi AUTO và tạo override
  DynamicJsonDocument doc(256);
  if (deserializeJson(doc, message) == DeserializationError::Ok) {
    uint32_t now = millis();
    if (doc.containsKey("led"))  { const char* cmd = doc["led"];  if (cmd) { handleLedCmd(cmd);  ledOverrideUntil  = now + OVERRIDE_MS; } }
    if (doc.containsKey("fan"))  { const char* cmd = doc["fan"];  if (cmd) { handleFanCmd(cmd);  fanOverrideUntil  = now + OVERRIDE_MS; } }
    if (doc.containsKey("pump")) { const char* cmd = doc["pump"]; if (cmd) { handlePumpCmd(cmd); pumpOverrideUntil = now + OVERRIDE_MS; } }
  }
}

// ===== WiFi/MQTT =====
void setup_wifi() {
  WiFi.begin(ssid, password);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.println("\nWiFi connected. IP: " + WiFi.localIP().toString());
}
void reconnect_mqtt() {
  while (!client.connected()) {
    String client_id = "esp32-" + String(WiFi.macAddress());
    Serial.print("Connecting MQTT...");
    if (client.connect(client_id.c_str(), mqtt_username, mqtt_password)) {
      Serial.println("OK");
      client.subscribe(sub_topic_led);
      client.subscribe(sub_topic_fan);
      client.subscribe(sub_topic_pump);
      client.subscribe(sub_topic_mode);
      client.subscribe(SUB_LIGHT);    // NEW: nhận lệnh LIGHT {"light":"on/off"}

      publishStatusLED("ESP32 online");
      publishStatusFAN("ESP32 online");
      publishStatusPUMP("ESP32 online");
      publishStatusMODE();
    } else {
      Serial.print("failed, rc="); Serial.println(client.state());
      delay(2000);
    }
  }
}

// ===== OLED UI =====
void drawUI(int soilPct, float tC, float hPct, float lux, float currA) {
  display.clearDisplay();
  display.setTextSize(1);
  
  // =================================================================
  // LỖI #2: SỬA TỪ SSD1306_WHITE THÀNH SH110X_WHITE
  // =================================================================
  display.setTextColor(SH110X_WHITE);

  int y = 0;
  const int dy = 9;

  display.setCursor(0, y);
  display.print(F("Mode: "));
  display.print(autoMode ? F("TU DONG") : F("THU CONG"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("Nhiet: "));
  if (isnan(tC)) display.print(F("--.-")); else display.print(tC, 1);
  display.print(F("C"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("Am KK: "));
  if (isnan(hPct)) display.print(F("--")); else display.print((int)hPct);
  display.print(F("%"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("Dat : "));
  display.print(soilPct); display.print(F("%"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("Sang: "));
  if (lux < 0) display.print(F("--")); else display.print((long)lux);
  display.print(F("lx"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("Dong: "));
  display.print(currA, 2); display.print(F("A"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("LED:")); display.print(ledState ? F("ON") : F("OFF"));
  display.print(F("    "));
  display.print(F("FAN:")); display.print(fanState ? F("ON") : F("OFF"));
  y += dy;

  display.setCursor(0, y);
  display.print(F("PUMP:")); display.print(pumpState ? F("ON ") : F("OFF"));

  display.display();
}

void pubLightStatus(bool on) {
  StaticJsonDocument<128> doc;
  doc["status"] = on ? "LIGHT ON" : "LIGHT OFF";
  char buf[128];
  size_t n = serializeJson(doc, buf, sizeof(buf));
  client.publish(PUB_LIGHT_STATUS, buf, false); // retain=false
}


// ===== SETUP =====
void setup() {
  Serial.begin(115200);

  pinMode(LED_PIN, OUTPUT);  digitalWrite(LED_PIN, LOW);
  pinMode(FAN_PIN, OUTPUT);  digitalWrite(FAN_PIN, LOW);
  pinMode(PUMP_PIN, OUTPUT); digitalWrite(PUMP_PIN, LOW);

  // Buttons: INPUT_PULLUP, nhấn = LOW (ngắt FALLING)
  pinMode(BTN_LED_PIN,  INPUT_PULLUP);
  pinMode(BTN_FAN_PIN,  INPUT_PULLUP);
  pinMode(BTN_PUMP_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(BTN_LED_PIN),  isrBtnLED,  FALLING);
  attachInterrupt(digitalPinToInterrupt(BTN_FAN_PIN),  isrBtnFAN,  FALLING);
  attachInterrupt(digitalPinToInterrupt(BTN_PUMP_PIN), isrBtnPUMP, FALLING);

  // I2C + OLED
  Wire.begin(21, 22);
  
  // =================================================================
  // LỖI #3: SỬA LỆNH begin(), BỎ SSD1306_SWITCHCAPVCC
  // =================================================================
  if (!display.begin(OLED_ADDR, true)) { // true = reset
    Serial.println(F("SH110X allocation failed"));
    while (true) delay(1000); 
  }
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SH110X_WHITE);
  display.setCursor(0,0);
  display.println("Dang khoi dong...");
  display.display();

  // Sensors
  dht.begin();
  if (!lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE)) {
    Serial.println(F("BH1750 not found"));
    display.println("Loi BH1750"); display.display();
  }


  // ADC cho ACS712
  analogReadResolution(12);
  analogSetPinAttenuation(ACS_PIN, ADC_ATTEN_ENUM);   // <== dòng đã FIX
  calibrateACS(); // KHÔNG tải khi khởi động

  // WiFi + MQTT
  display.println("Dang ket noi WiFi...");
  display.display();
  setup_wifi();
  display.println("Da ket noi WiFi!");
  display.println("IP: " + WiFi.localIP().toString());
  display.display();
  delay(1000);

  espClient.setInsecure(); // không dùng root CA
  client.setServer(mqtt_broker, mqtt_port);
  client.setCallback(callback);
  reconnect_mqtt();
  
  pinMode(LIGHT_PIN, OUTPUT);
  digitalWrite(LIGHT_PIN, LOW);   // mặc định tắt
  pubLightStatus(false);

// ... sau khi client.connect(...) thành công:
client.subscribe(SUB_LIGHT);    // ==== NEW: subscribe LIGHT control ====

  
}

// ===== LOOP =====
void loop() {
  if (!client.connected()) reconnect_mqtt();
  client.loop();

  // ==== XỬ LÝ NÚT (có hiệu lực cả khi AUTO) ====
  uint32_t now = millis();

  if (btnLedIRQ) {
    btnLedIRQ = false;
    if (now - btnLedLastMs > BTN_DEBOUNCE_MS && digitalRead(BTN_LED_PIN) == LOW) {
      btnLedLastMs = now;
      if (ledState) handleLedCmd("off"); else handleLedCmd("on");
      ledOverrideUntil = now + OVERRIDE_MS;
    }
  }
  if (btnFanIRQ) {
    btnFanIRQ = false;
    if (now - btnFanLastMs > BTN_DEBOUNCE_MS && digitalRead(BTN_FAN_PIN) == LOW) {
      btnFanLastMs = now;
      if (fanState) handleFanCmd("off"); else handleFanCmd("on");
      fanOverrideUntil = now + OVERRIDE_MS;
    }
  }
  if (btnPumpIRQ) {
    btnPumpIRQ = false;
    if (now - btnPumpLastMs > BTN_DEBOUNCE_MS && digitalRead(BTN_PUMP_PIN) == LOW) {
      btnPumpLastMs = now;
      if (pumpState) handlePumpCmd("off"); else handlePumpCmd("on");
      pumpOverrideUntil = now + OVERRIDE_MS;
    }
  }

  


  // ==== CHU KỲ CẬP NHẬT ====
  if (now - prevMs >= intervalMs) {
    prevMs = now;

    int soilRaw = readSoilADC();
    int soilPct = adcToPercent(soilRaw, adc_air, adc_water);

    float hR = dht.readHumidity();
    float tC = dht.readTemperature();
    float lux = lightMeter.readLightLevel();

    float currA = acMeasureRMS ? readCurrentACRMS(120) : readCurrentDC();

    // ======= TỰ ĐỘNG (khi AUTO) tôn trọng override =======
    if (autoMode) {
      if (lux >= 0 && now > ledOverrideUntil) {
        if (!ledState && lux < LUX_ON_MAX)      handleLedCmd("on");
        else if (ledState && lux > LUX_OFF_MIN) handleLedCmd("off");
      }
      if (!isnan(tC) && now > fanOverrideUntil) {
        if (!fanState && tC >= TEMP_FAN_ON)     handleFanCmd("on");
        else if (fanState && tC <= TEMP_FAN_OFF) handleFanCmd("off");
      }
      if (now > pumpOverrideUntil) {
        if (!pumpState && soilPct <= SOIL_PUMP_ON)    handlePumpCmd("on");
        else if (pumpState && soilPct >= SOIL_PUMP_OFF) handlePumpCmd("off");
      }
    }

    // OLED
    drawUI(soilPct, tC, hR, lux, currA);

    // Serial log
    Serial.printf("Mode=%s Soil=%d%% Temp=%.1fC Humi=%.0f%% Lux=%.0f LED=%s FAN=%s PUMP=%s I=%.2fA\n",
                  autoMode ? "AUTO" : "MANUAL",
                  soilPct, tC, hR, lux,
                  ledState ? "ON" : "OFF",
                  fanState ? "ON" : "OFF",
                  pumpState ? "ON" : "OFF",
                  currA);

    // Publish
    StaticJsonDocument<320> doc;
    doc["soil"] = soilPct;
    doc["temp"] = tC;
    doc["humi"] = hR;
    doc["lux"]  = lux;
    doc["curr"] = currA;
    doc["led"]  = ledState ? "ON" : "OFF";
    doc["fan"]  = fanState ? "ON" : "OFF";
    doc["pump"] = pumpState ? "ON" : "OFF";
    char buffer[320]; serializeJson(doc, buffer);
    client.publish(pub_sensors, buffer);
  }
}