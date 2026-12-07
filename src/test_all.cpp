// All-sensor health check. Build with: pio run -e alltest -t upload
// Prints one status line per second; the servo sweeps 0 <-> 90 every 2 s.
#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_SHT31.h>
#include <MFRC522.h>
#include <ESP32Servo.h>
#include "config.h"

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
Adafruit_SHT31 sht31;
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);
Servo servo;
bool oledOk = false;

volatile uint32_t ky032Pulses = 0, ky037Edges = 0;
void IRAM_ATTR onKy032() { ky032Pulses = ky032Pulses + 1; }
void IRAM_ATTR onKy037() { ky037Edges = ky037Edges + 1; }

bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

  Serial.print("I2C scan:");
  for (uint8_t a = 1; a < 127; a++)
    if (i2cPresent(a)) Serial.printf(" 0x%02X", a);
  Serial.println();

  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);
  sht31.begin(SHT31_ADDR);

  SPI.begin(PIN_RFID_SCK, PIN_RFID_MISO, PIN_RFID_MOSI, PIN_RFID_SS);
  rfid.PCD_Init();

  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, 500, 2400);

  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MQ3_AO, ADC_11db);
  pinMode(PIN_KY032, INPUT_PULLUP);
  pinMode(PIN_KY037, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_KY032), onKy032, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_KY037), onKy037, CHANGE);
  Serial.println("=== all-sensor check ready ===");
}

void loop() {
  static uint32_t lastServo = 0;
  static bool open = false;
  if (millis() - lastServo >= 2000) {
    lastServo = millis();
    open = !open;
    servo.write(open ? SERVO_OPEN_DEG : SERVO_LOCK_DEG);
  }

  static uint32_t lastReport = 0;
  if (millis() - lastReport < 1000) return;
  lastReport = millis();

  bool oledNow = i2cPresent(OLED_ADDR);
  bool shtNow = i2cPresent(SHT31_ADDR);
  float t = NAN, h = NAN;
  if (shtNow) sht31.readBoth(&t, &h);

  byte ver = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  bool rfidOk = !(ver == 0x00 || ver == 0xFF);
  if (!rfidOk) rfid.PCD_Init();
  static String lastUid = "-";
  if (rfidOk && rfid.PICC_IsNewCardPresent() && rfid.PICC_ReadCardSerial()) {
    lastUid = "";
    for (byte i = 0; i < rfid.uid.size; i++) lastUid += (rfid.uid.uidByte[i] < 0x10 ? "0" : "") + String(rfid.uid.uidByte[i], HEX);
    lastUid.toUpperCase();
    rfid.PICC_HaltA();
  }

  uint32_t mv = 0;
  for (int i = 0; i < 16; i++) mv += analogReadMilliVolts(PIN_MQ3_AO);
  float aoV = mv / 16 / 1000.0f * MQ3_DIVIDER;

  noInterrupts();
  uint32_t p32 = ky032Pulses, e37 = ky037Edges;
  ky032Pulses = ky037Edges = 0;
  interrupts();

  Serial.printf("OLED:%s SHT31:%s %.1fC %.0f%% | RC522:0x%02X %s card:%s | MQ3 AO:%.2fV | KY032(D%d) pulses:%lu lvl:%d | "
                "KY037(D%d) edges:%lu lvl:%d | servo:%d\n",
                oledNow ? "OK" : "MISSING", shtNow ? "OK" : "MISSING", t, h, ver, rfidOk ? "OK" : "MISSING",
                lastUid.c_str(), aoV, PIN_KY032, (unsigned long)p32, digitalRead(PIN_KY032), PIN_KY037,
                (unsigned long)e37, digitalRead(PIN_KY037), open ? SERVO_OPEN_DEG : SERVO_LOCK_DEG);

  if (oledOk) {
    oled.clearDisplay();
    oled.setCursor(0, 0);
    oled.setTextSize(1);
    oled.printf("SHT %s %.1fC %.0f%%\n", shtNow ? "ok" : "--", t, h);
    oled.printf("RFID %s %s\n", rfidOk ? "ok" : "--", lastUid.c_str());
    oled.printf("MQ3 AO %.2fV\n", aoV);
    oled.printf("KY032 p:%lu\n", (unsigned long)p32);
    oled.printf("KY037 e:%lu\n", (unsigned long)e37);
    oled.printf("Servo %d deg\n", open ? SERVO_OPEN_DEG : SERVO_LOCK_DEG);
    oled.display();
  }
}
