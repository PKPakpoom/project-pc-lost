// KY-037 sound sensor test. Build with: pio run -e ky037 -t upload
// DO polarity differs between modules, so count edges in both directions:
// ~0 edges/s when quiet, a burst on a clap. Tune the knob so it's quiet at rest.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

#define I2C_SDA 21
#define I2C_SCL 22
#define OLED_ADDR 0x3C
#define KY037_DO_PIN 5  // D5
#define WINDOW_MS 50
#define HOLD_MS 300     // keep SOUND shown this long after the last edge

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
bool oledOk = false;

volatile uint32_t edgeCount = 0;

void IRAM_ATTR onEdge() {
  edgeCount = edgeCount + 1;
}

void show(bool sound, int level, uint32_t events, uint32_t edgesPerSec) {
  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.println("KY-037 TEST (D5)");
  oled.println();
  oled.setTextSize(2);
  oled.println(sound ? "SOUND!" : "quiet");
  oled.setTextSize(1);
  oled.printf("\nDO=%d events:%lu\nedges/s: %lu", level, (unsigned long)events, (unsigned long)edgesPerSec);
  oled.display();
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(KY037_DO_PIN, INPUT_PULLUP);

  Wire.begin(I2C_SDA, I2C_SCL);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);

  attachInterrupt(digitalPinToInterrupt(KY037_DO_PIN), onEdge, CHANGE);
  Serial.printf("KY-037 test ready. Resting DO=%d\n", digitalRead(KY037_DO_PIN));
}

void loop() {
  static uint32_t windowStart = millis();
  static uint32_t lastHit = 0, events = 0, eventEdges = 0;
  static uint32_t secEdges = 0, secStart = millis(), edgesPerSec = 0;
  static bool sound = false;

  if (millis() - windowStart < WINDOW_MS) return;
  windowStart = millis();

  noInterrupts();
  uint32_t edges = edgeCount;
  edgeCount = 0;
  interrupts();

  secEdges += edges;
  if (millis() - secStart >= 1000) {
    edgesPerSec = secEdges;
    secEdges = 0;
    secStart = millis();
  }

  if (edges > 0) lastHit = millis();
  bool nowSound = lastHit && millis() - lastHit < HOLD_MS;
  if (sound) eventEdges += edges;

  if (nowSound != sound) {
    sound = nowSound;
    if (sound) {
      events++;
      eventEdges = edges;
      Serial.printf("%8lu ms  SOUND #%lu\n", (unsigned long)millis(), (unsigned long)events);
    } else {
      Serial.printf("%8lu ms  quiet  (event had %lu edges)\n", (unsigned long)millis(), (unsigned long)eventEdges);
    }
  }
  show(sound, digitalRead(KY037_DO_PIN), events, edgesPerSec);
}
