// KY-032 obstacle sensor tuning test. Build with: pio run -e ky032 -t upload
// Shows the live pulse rate on D15 so the knob can be tuned: ~0/s with nothing in
// front, a clear jump (or steady LOW) when a hand is in front.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define I2C_SDA 21
#define I2C_SCL 22
#define OLED_ADDR 0x3C
#define KY032_DO_PIN 15  // LOW = obstacle detected (wired to D15)
#define WINDOW_MS 250
#define DETECT_LOW_PCT 50   // pin held LOW for over half the window
#define DETECT_PULSES 2     // or this many short LOW pulses in one window (this module only pulses)
#define HOLD_MS 500         // keep DETECTED this long after the last hit so it doesn't flicker

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
bool oledOk = false;

volatile uint32_t pulseCount = 0;

void IRAM_ATTR onPulse() {
  pulseCount = pulseCount + 1;
}

void show(bool detected, uint32_t ratePerSec, uint32_t lowPct) {
  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.println("KY-032 TEST (D15)");
  oled.println();
  oled.setTextSize(2);
  oled.println(detected ? "DETECTED" : "CLEAR");
  oled.setTextSize(1);
  oled.printf("\nLOW: %lu%%\nnoise: %lu pulses/s", (unsigned long)lowPct, (unsigned long)ratePerSec);
  oled.display();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(KY032_DO_PIN, INPUT_PULLUP);

  Wire.begin(I2C_SDA, I2C_SCL);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);

  attachInterrupt(digitalPinToInterrupt(KY032_DO_PIN), onPulse, FALLING);
  Serial.println("KY-032 test ready");
}

void loop() {
  // Sample the pin level during the window too: a steady LOW (real detection) has no edges.
  static uint32_t windowStart = millis();
  static uint32_t samples = 0, lowSamples = 0;

  samples++;
  if (digitalRead(KY032_DO_PIN) == LOW) lowSamples++;
  delayMicroseconds(200);

  if (millis() - windowStart < WINDOW_MS) return;

  noInterrupts();
  uint32_t pulses = pulseCount;
  pulseCount = 0;
  interrupts();

  uint32_t rate = pulses * (1000 / WINDOW_MS);
  uint32_t lowPct = samples ? lowSamples * 100 / samples : 0;

  static uint32_t lastHit = 0;
  static bool detected = false;
  static uint32_t events = 0;
  static uint32_t eventPulses = 0;
  bool hit = pulses >= DETECT_PULSES || lowPct > DETECT_LOW_PCT;
  if (hit) lastHit = millis();
  bool nowDetected = hit || (lastHit && millis() - lastHit < HOLD_MS);
  if (detected) eventPulses += pulses;

  if (nowDetected != detected) {
    detected = nowDetected;
    if (detected) {
      events++;
      eventPulses = pulses;
      Serial.printf("%8lu ms  DETECTED #%lu  (pulses=%lu low=%lu%%)\n", (unsigned long)millis(),
                    (unsigned long)events, (unsigned long)pulses, (unsigned long)lowPct);
    } else {
      Serial.printf("%8lu ms  CLEAR     (event had %lu pulses)\n", (unsigned long)millis(),
                    (unsigned long)eventPulses);
    }
  }
  show(detected, rate, lowPct);

  windowStart = millis();
  samples = lowSamples = 0;
}
