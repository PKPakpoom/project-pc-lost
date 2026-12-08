// Basic sensor test with every value read straight from its pins.
// Humidity/temperature now come from a DHT11 on D25 (SHT31 removed).
// Build with: pio run -e basic -t upload
#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <MFRC522.h>
#include <ESP32Servo.h>
#include <DHT.h>
#include "config.h"

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);
Servo servo;
bool oledOk = false;

// ---------- DHT11 (replaces SHT31). One wire, 3V3 supply, data on D25. ----------
#define PIN_DHT 25
DHT dht(PIN_DHT, DHT11);

// ---------- KY sensors: count edges by interrupt ----------
volatile uint32_t ky032Edges = 0, ky037Edges = 0;
void IRAM_ATTR onKy032() { ky032Edges = ky032Edges + 1; }
void IRAM_ATTR onKy037() { ky037Edges = ky037Edges + 1; }

void setup() {
  Serial.begin(115200);
  delay(500);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);

  SPI.begin(PIN_RFID_SCK, PIN_RFID_MISO, PIN_RFID_MOSI, PIN_RFID_SS);
  rfid.PCD_Init();

  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, 500, 2400);

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MQ3_AO, ADC_11db);
  analogSetPinAttenuation(PIN_MQ135_AO, ADC_11db);
  pinMode(PIN_KY032, INPUT_PULLUP);
  pinMode(PIN_KY037, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_KY032), onKy032, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_KY037), onKy037, CHANGE);

  // Idle level of the DHT22 data line: the module's own pull-up should hold it at 1.
  pinMode(PIN_DHT, INPUT);
  delay(5);
  int noPull = digitalRead(PIN_DHT);
  pinMode(PIN_DHT, INPUT_PULLDOWN);
  delay(5);
  int vsPullDown = digitalRead(PIN_DHT);
  Serial.printf("DHT11 OUT(D%d) idle: %d, against pull-down: %d  (1/1 = module powered and wired)\n", PIN_DHT,
                noPull, vsPullDown);
  dht.begin();
  Serial.println("basic test ready (DHT11 on D25)");
}

void loop() {
  static uint32_t lastServo = 0, lastReport = 0;
  static bool open = false;
  if (millis() - lastServo >= 2000) {
    lastServo = millis();
    open = !open;
    servo.write(open ? SERVO_OPEN_DEG : SERVO_LOCK_DEG);
  }
  if (millis() - lastReport < 1000) return;
  lastReport = millis();

  // DHT11 can measure about once a second; 2 s is safe; keep the last reading in between.
  static float t = NAN, h = NAN;
  static uint32_t lastDht = 0;
  if (millis() - lastDht >= 2000) {
    lastDht = millis();
    t = dht.readTemperature();
    h = dht.readHumidity();
  }
  const char* sht = isnan(t) || isnan(h) ? "no data" : "ok";

  byte ver = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  bool rfidOk = !(ver == 0x00 || ver == 0xFF);
  if (!rfidOk) rfid.PCD_Init();
  static String uid = "-";
  if (rfidOk && rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
    uid = "";
    for (byte i = 0; i < rfid.uid.size; i++) uid += (rfid.uid.uidByte[i] < 0x10 ? "0" : "") + String(rfid.uid.uidByte[i], HEX);
    uid.toUpperCase();
    rfid.PICC_HaltA();
  }

  uint32_t mv = 0;
  for (int i = 0; i < 16; i++) mv += analogReadMilliVolts(PIN_MQ3_AO);
  float aoV = mv / 16 / 1000.0f * MQ3_DIVIDER;
  mv = 0;
  for (int i = 0; i < 16; i++) mv += analogReadMilliVolts(PIN_MQ135_AO);
  float airV = mv / 16 / 1000.0f * MQ3_DIVIDER;

  noInterrupts();
  uint32_t e32 = ky032Edges, e37 = ky037Edges;
  ky032Edges = ky037Edges = 0;
  interrupts();
  int l32 = digitalRead(PIN_KY032), l37 = digitalRead(PIN_KY037);

  Serial.printf("DHT11:%s %.1fC %.0f%% | RFID:0x%02X %s %s | MQ3 AO:%.2fV | MQ135 AO:%.2fV | KY032 lvl:%d edges:%lu | KY037 lvl:%d "
                "edges:%lu | servo:%d\n",
                sht, t, h, ver, rfidOk ? "OK" : "MISSING", uid.c_str(), aoV, airV, l32, (unsigned long)e32, l37,
                (unsigned long)e37, open ? SERVO_OPEN_DEG : SERVO_LOCK_DEG);

  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  if (strcmp(sht, "ok") == 0) oled.printf("DHT %.1fC %.0f%%\n", t, h);
  else oled.printf("DHT %s\n", sht);
  oled.printf("RFID %s %s\n", rfidOk ? "ok" : "--", uid.c_str());
  oled.printf("MQ3 %.2fV  MQ135 %.2fV\n", aoV, airV);
  oled.printf("KY032 %d e:%lu\n", l32, (unsigned long)e32);
  oled.printf("KY037 %d e:%lu\n", l37, (unsigned long)e37);
  oled.printf("Servo %d\n", open ? SERVO_OPEN_DEG : SERVO_LOCK_DEG);
  oled.display();
}
