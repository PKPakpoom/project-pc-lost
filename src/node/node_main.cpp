// KheeMao Box breath-port sensor node (power-board ESP32).
// Reads MQ-3, DHT11 and KY-037 at 10 Hz and streams each sample to the gateway over ESP-NOW.
// No Firebase, no WiFi connection: the radio only follows the hotspot's channel, because the
// gateway's ESP-NOW runs on whatever channel its WiFi connection uses.
// Build with: pio run -e node -t upload
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <DHTesp.h>
#include "config.h"
#include "secrets.h"
#include "node_packet.h"

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static uint8_t gatewayMac[6];
static bool gatewayKnown = false;
static uint8_t channel = 1;
static uint32_t channelSetMs = 0, lastScanMs = 0;

static DHTesp dht;
static float temp = NAN, rh = NAN;
static uint32_t lastDhtReadMs = 0, lastDhtOkMs = 0;

static volatile uint32_t micEdges = 0;
static void IRAM_ATTR onMic() { micEdges = micEdges + 1; }

// Filled by the radio callbacks (WiFi task), read in loop().
static volatile bool ackPending = false;
static volatile uint32_t ackUpMs = 0, lastAckMs = 0;
static volatile uint8_t ackFrom[6];
static volatile int sendResult = -1;  // -1 waiting, 0 delivered, 1 failed
static uint16_t lastRttMs = 0, retries = 0;
static uint32_t seq = 0;

static void onRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (len != sizeof(NodeAck)) return;
  NodeAck a;
  memcpy(&a, data, sizeof(a));
  if (a.magic != NODE_ACK_MAGIC) return;
  for (int i = 0; i < 6; i++) ackFrom[i] = info->src_addr[i];
  ackUpMs = a.up_ms;
  lastAckMs = millis();
  ackPending = true;
}
static void onSent(const wifi_tx_info_t*, esp_now_send_status_t status) {
  sendResult = status == ESP_NOW_SEND_SUCCESS ? 0 : 1;
}

static void setChannel(uint8_t ch) {
  channel = ch;
  channelSetMs = millis();
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
}

// The gateway sits on the hotspot's channel; find it by scanning for the SSID.
static bool findHotspotChannel() {
  lastScanMs = millis();
  int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) == WIFI_SSID) {
      Serial.printf("hotspot \"%s\" on channel %d\n", WIFI_SSID, (int)WiFi.channel(i));
      setChannel(WiFi.channel(i));
      WiFi.scanDelete();
      return true;
    }
  }
  WiFi.scanDelete();
  Serial.println("hotspot not found: hopping channels until the gateway answers");
  return false;
}

static void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) return;
  esp_now_peer_info_t p = {};
  memcpy(p.peer_addr, mac, 6);
  p.channel = 0;  // current channel
  p.encrypt = false;
  esp_now_add_peer(&p);
}

// Same averaging and scaling as the gateway's readPinAoVolts().
static void readMq3(NodePacket& p) {
  uint32_t r = 0, m = 0;
  for (int i = 0; i < 16; i++) {
    r += analogRead(PIN_MQ3_AO);
    m += analogReadMilliVolts(PIN_MQ3_AO);
  }
  p.mq3_raw = r / 16;
  p.mq3_ao_mv = (uint16_t)((m / 16) * MQ3_DIVIDER);
}

static void pollDht() {
  if (lastDhtReadMs && millis() - lastDhtReadMs < 1100) return;
  lastDhtReadMs = millis();
  TempAndHumidity v = dht.getTempAndHumidity();
  if (dht.getStatus() != DHTesp::ERROR_NONE) return;
  temp = v.temperature;
  rh = v.humidity;
  lastDhtOkMs = millis();
}

// Unicast gets a MAC-level ack: resend up to 3 times. Broadcast (gateway unknown) has none.
static void sendPacket(const NodePacket& p) {
  const uint8_t* to = gatewayKnown ? gatewayMac : BROADCAST;
  for (int attempt = 0; attempt < (gatewayKnown ? 4 : 1); attempt++) {
    if (attempt) retries++;
    sendResult = -1;
    if (esp_now_send(to, (const uint8_t*)&p, sizeof(p)) != ESP_OK) continue;
    uint32_t t0 = millis();
    while (sendResult < 0 && millis() - t0 < 20) delay(1);
    if (sendResult == 0) return;
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MQ3_AO, ADC_11db);
  dht.setup(PIN_DHT, DHTesp::DHT11);
  pinMode(PIN_KY037, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_KY037), onMic, CHANGE);

  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);  // the old board browned out at full power
  WiFi.disconnect();
  findHotspotChannel();
  Serial.printf("KheeMao node %s, MAC %s\n", NODE_ID, WiFi.macAddress().c_str());
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    return;
  }
  esp_now_register_recv_cb(onRecv);
  esp_now_register_send_cb(onSent);
  addPeer(BROADCAST);
  Serial.println("node ready, streaming at 10 Hz");
}

void loop() {
  static uint32_t nextMs = 0, lastHopMs = 0, lastLogMs = 0;

  if (ackPending) {
    ackPending = false;
    lastRttMs = (uint16_t)min<uint32_t>(millis() - ackUpMs, 65535);
    if (!gatewayKnown) {
      for (int i = 0; i < 6; i++) gatewayMac[i] = ackFrom[i];
      addPeer(gatewayMac);
      gatewayKnown = true;
      Serial.printf("gateway found on channel %d\n", channel);
    }
  }
  // Lost the gateway for 3 s: go back to broadcast and look for its channel again.
  bool heard = lastAckMs && millis() - lastAckMs < 3000;
  if (gatewayKnown && !heard) {
    gatewayKnown = false;
    Serial.println("gateway lost");
  }
  // Give each channel 1.5 s to get an ack before moving on. A scan blocks for ~2 s, so scan
  // only every 15 s; in between, step through channels.
  if (!heard && millis() - channelSetMs > 1500 && millis() - lastHopMs > 600) {
    lastHopMs = millis();
    if (millis() - lastScanMs > 15000) {
      lastScanMs = millis();
      if (findHotspotChannel()) return;
    }
    setChannel(channel % 13 + 1);
  }

  pollDht();
  if ((int32_t)(millis() - nextMs) < 0) return;
  nextMs = millis() + SAMPLE_PERIOD_MS;

  NodePacket p = {};
  p.magic = NODE_PACKET_MAGIC;
  strncpy(p.node_id, NODE_ID, sizeof(p.node_id) - 1);
  p.seq = ++seq;
  p.up_ms = millis();
  readMq3(p);
  bool dhtFresh = lastDhtOkMs && millis() - lastDhtOkMs < 10000;
  p.temp_c = dhtFresh ? temp : NAN;
  p.rh_pct = dhtFresh ? rh : NAN;
  noInterrupts();
  uint32_t e = micEdges;
  micEdges = 0;
  interrupts();
  p.mic_rms = min(1.0f, e / (float)MIC_EDGES_FULL);
  p.last_rtt_ms = lastRttMs;
  p.retries = retries;
  sendPacket(p);

  if (millis() - lastLogMs > 2000) {
    lastLogMs = millis();
    Serial.printf("seq %lu ch %d gw %s rtt %u ms retries %u | MQ3 %.2fV T %.1f RH %.0f mic %.2f\n",
                  (unsigned long)p.seq, channel, gatewayKnown ? "ok" : "searching", lastRttMs, retries,
                  p.mq3_ao_mv / 1000.0f, p.temp_c, p.rh_pct, p.mic_rms);
  }
}
