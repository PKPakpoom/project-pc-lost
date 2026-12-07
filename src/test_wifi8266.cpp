// Minimal WiFi check for an ESP8266 board (power/cable sanity check).
// Build with: pio run -e wifi8266 -t upload
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include "secrets.h"

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.printf("\nESP8266 WiFi test: looking for \"%s\"\n", WIFI_SSID);
  WiFi.mode(WIFI_STA);

  int n = WiFi.scanNetworks();
  Serial.printf("scan found %d networks\n", n);
  bool seen = false;
  for (int i = 0; i < n; i++) {
    bool match = WiFi.SSID(i) == WIFI_SSID;
    seen |= match;
    Serial.printf("  %s%-32s ch %2d  rssi %4d\n", match ? "* " : "  ", WiFi.SSID(i).c_str(), WiFi.channel(i), WiFi.RSSI(i));
  }
  Serial.println(seen ? "hotspot VISIBLE" : "hotspot NOT visible (off, 5 GHz only, or name differs)");

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(250);
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("CONNECTED ip=%s rssi=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    Serial.printf("NOT connected, status=%d (1=no SSID, 4=connect failed/wrong password)\n", WiFi.status());
  }
}

void loop() {}
