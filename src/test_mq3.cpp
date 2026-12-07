// MQ-3 alcohol sensor test. Build with: pio run -e mq3 -t upload
// AO -> 10k -> GPIO34 -> 20k -> GND, so AO volts = pin volts * 1.5.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define I2C_SDA 21
#define I2C_SCL 22
#define OLED_ADDR 0x3C
#define MQ3_AO_PIN 34   // ADC1, still usable with WiFi on
#define DIVIDER 1.5f    // (10k + 20k) / 20k
#define SAMPLES 16

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
bool oledOk = false;

void setup() {
  Serial.begin(115200);
  delay(500);
  analogReadResolution(12);
  analogSetPinAttenuation(MQ3_AO_PIN, ADC_11db);  // full ~0-3.1 V range

  Wire.begin(I2C_SDA, I2C_SCL);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);
  Serial.println("MQ-3 test ready");
}

void loop() {
  static uint32_t minRaw = 4095, maxRaw = 0;
  static uint32_t lastPrint = 0;

  uint32_t raw = 0, mv = 0;
  for (int i = 0; i < SAMPLES; i++) {
    raw += analogRead(MQ3_AO_PIN);
    mv += analogReadMilliVolts(MQ3_AO_PIN);  // uses the chip's ADC calibration
  }
  raw /= SAMPLES;
  mv /= SAMPLES;
  float pinV = mv / 1000.0f;
  float aoV = pinV * DIVIDER;
  minRaw = min(minRaw, raw);
  maxRaw = max(maxRaw, raw);

  if (oledOk) {
    oled.clearDisplay();
    oled.setTextSize(1);
    oled.setCursor(0, 0);
    oled.println("MQ-3 TEST (D34)");
    oled.setTextSize(3);
    oled.println(raw);
    oled.setTextSize(1);
    oled.printf("pin %.2fV  AO %.2fV\nmin %lu  max %lu", pinV, aoV, (unsigned long)minRaw, (unsigned long)maxRaw);
    oled.display();
  }

  if (millis() - lastPrint >= 1000) {
    lastPrint = millis();
    Serial.printf("raw=%4lu  pin=%.2fV  AO=%.2fV  min=%lu max=%lu\n", (unsigned long)raw, pinV, aoV,
                  (unsigned long)minRaw, (unsigned long)maxRaw);
  }
  delay(100);
}
