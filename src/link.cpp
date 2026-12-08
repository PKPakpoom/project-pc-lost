#ifdef USE_REMOTE_NODE
#include "link.h"
#include <WiFi.h>
#include <esp_now.h>
#include "config.h"

// Packets are kept by seq so the blow window can be rebuilt in order, whatever the arrival
// timing. Everything below is written by the radio callback (WiFi task) under this lock.
#define HIST 128
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static NodePacket hist[HIST];
static NodePacket latest;
static bool haveLatest = false;
static uint32_t lastSeenMs = 0;
// Delivery counters. A node reboot restarts its seq; the counts so far are carried over.
static uint32_t firstSeq = 0, received = 0, carrySent = 0, carryReceived = 0;

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Runs in the WiFi task, not in loop(): the ack goes out at once even while loop() is busy
// with a blocking HTTPS call. The ack is broadcast so no peer has to be added in here; the
// node learns the gateway's MAC from it and then sends unicast.
static void onRecv(const esp_now_recv_info_t*, const uint8_t* data, int len) {
  if (len != sizeof(NodePacket)) return;
  NodePacket p;
  memcpy(&p, data, sizeof(p));
  if (p.magic != NODE_PACKET_MAGIC) return;

  NodeAck a = {NODE_ACK_MAGIC, p.seq, p.up_ms};
  esp_now_send(BROADCAST, (const uint8_t*)&a, sizeof(a));

  portENTER_CRITICAL(&mux);
  if (!haveLatest || p.seq + 50 < latest.seq) {  // first packet, or the node rebooted
    if (haveLatest) {
      carrySent += latest.seq - firstSeq + 1;
      carryReceived += received;
    }
    firstSeq = p.seq;
    received = 0;
  }
  if (!haveLatest || p.seq != latest.seq) received++;  // a resend of the same seq counts once
  if (!haveLatest || p.seq >= latest.seq || p.seq + 50 < latest.seq) latest = p;
  hist[p.seq % HIST] = p;
  haveLatest = true;
  lastSeenMs = millis();
  portEXIT_CRITICAL(&mux);
}

void linkBegin() {
  // ESP-NOW shares the radio with the WiFi connection and uses its channel. Modem sleep
  // makes the radio miss ESP-NOW frames, so it stays awake.
  if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  if (esp_now_init() != ESP_OK) {
    Serial.println("[link] ESP-NOW init failed");
    return;
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;
  esp_now_add_peer(&peer);
  esp_now_register_recv_cb(onRecv);
  Serial.printf("[link] ESP-NOW ready, gateway MAC %s\n", WiFi.macAddress().c_str());
}

void linkLoop() {
  static bool wasOnline = false;
  bool on = linkOnline();
  if (on != wasOnline) {
    wasOnline = on;
    Serial.printf("[link] node %s %s\n", NODE_ID, on ? "online" : "OFFLINE");
  }
}

bool linkOnline() {
  portENTER_CRITICAL(&mux);
  bool on = haveLatest && millis() - lastSeenMs < 3000;
  portEXIT_CRITICAL(&mux);
  return on;
}

bool linkLatest(NodePacket* out) {
  portENTER_CRITICAL(&mux);
  bool ok = haveLatest;
  if (ok) *out = latest;
  portEXIT_CRITICAL(&mux);
  return ok;
}

bool linkNext(uint32_t afterSeq, NodePacket* out, uint32_t timeoutMs) {
  uint32_t t0 = millis();
  do {
    portENTER_CRITICAL(&mux);
    const NodePacket& h = hist[(afterSeq + 1) % HIST];
    bool ok = h.magic == NODE_PACKET_MAGIC && h.seq == afterSeq + 1;
    if (ok) *out = h;
    portEXIT_CRITICAL(&mux);
    if (ok) return true;
    delay(2);
  } while (millis() - t0 < timeoutMs);
  return false;
}

LinkStats linkStats() {
  LinkStats s = {};
  portENTER_CRITICAL(&mux);
  if (haveLatest) {
    s.sent = carrySent + latest.seq - firstSeq + 1;
    s.received = carryReceived + received;
    s.latencyMs = latest.last_rtt_ms / 2;
    s.lastSeenMs = lastSeenMs;
  }
  portEXIT_CRITICAL(&mux);
  return s;
}
#endif
