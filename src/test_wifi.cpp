// Minimal WiFi check, no sensors. Build with: pio run -e wifitest -t upload
// Scans, says whether WIFI_SSID is visible (2.4 GHz only), then tries to connect.
#include <Arduino.h>
#include <WiFi.h>
#include "secrets.h"

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.printf("WiFi test: looking for \"%s\" (%u chars)\n", WIFI_SSID, (unsigned)strlen(WIFI_SSID));
  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);

  int n = WiFi.scanNetworks();
  Serial.printf("scan found %d networks\n", n);
  bool seen = false;
  for (int i = 0; i < n; i++) {
    bool match = WiFi.SSID(i) == WIFI_SSID;
    seen |= match;
    Serial.printf("  %s%-32s ch %2d  rssi %4d  auth %d\n", match ? "* " : "  ", WiFi.SSID(i).c_str(), WiFi.channel(i),
                  WiFi.RSSI(i), WiFi.encryptionType(i));
  }
  Serial.println(seen ? "hotspot VISIBLE" : "hotspot NOT visible (off, 5 GHz only, or name differs)");

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(250);
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("CONNECTED ip=%s rssi=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    Serial.printf("NOT connected, status=%d (1=no SSID, 4=connect failed/wrong password, 6=disconnected)\n",
                  WiFi.status());
  }
}

void loop() {}
