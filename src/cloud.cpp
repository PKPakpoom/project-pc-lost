#include "cloud.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <deque>
#include <sys/time.h>
#include "config.h"
#include "secrets.h"
#include "breath_model.h"
#ifdef USE_REMOTE_NODE
#include "link.h"
#endif

// Timestamps are stored as "@@M<millis>@@" and turned into epoch ms at send time,
// so events that happen before NTP sync (or while offline) still get correct times.
static const char* TS_OPEN = "@@M";

typedef enum { ITEM_FIRESTORE, ITEM_DISCORD } ItemKind;
typedef struct {
  ItemKind kind;
  String body;
  uint8_t failures;
} Item;

static std::deque<Item> queue;
static WiFiClientSecure tls;

static String idToken, refreshToken;
static uint32_t tokenExpiresMs = 0;
static uint32_t nextTryMs = 0;
static uint32_t lastHeartbeatMs = 0;
static uint32_t sentCount = 0, okCount = 0, lastRttMs = 0;
static bool bootQueued = false;

bool cloudEnabled() { return strlen(WIFI_SSID) > 0; }
int cloudPending() { return queue.size(); }

static bool timeSynced() { return time(nullptr) > 1700000000; }

static uint64_t epochMsAt(uint32_t atMillis) {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  uint64_t nowEpoch = (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
  return nowEpoch - (uint32_t)(millis() - atMillis);
}

bool cloudOnline() {
  return cloudEnabled() && WiFi.status() == WL_CONNECTED && timeSynced() && idToken.length() > 0;
}

// ---------- Firestore typed-value helpers ----------
static String docName(const String& path) {
  return String("projects/") + FIREBASE_PROJECT_ID + "/databases/(default)/documents/" + path;
}
static void fStr(JsonObject f, const char* k, const String& v) { f[k]["stringValue"] = v; }
static void fInt(JsonObject f, const char* k, long v) { f[k]["integerValue"] = String(v); }
static void fBool(JsonObject f, const char* k, bool v) { f[k]["booleanValue"] = v; }
static void fNull(JsonObject f, const char* k) { f[k]["nullValue"] = nullptr; }
static void fTs(JsonObject f, const char* k, uint32_t atMs) { f[k]["integerValue"] = String(TS_OPEN) + atMs + "@@"; }
static void fDbl(JsonObject f, const char* k, float v) {
  if (isnan(v)) return fNull(f, k);
  f[k]["doubleValue"] = round(v * 1000) / 1000.0;
}

// mask == nullptr: replace the whole document (Firestore set). Otherwise merge those fields.
static JsonObject addWrite(JsonDocument& doc, const String& path, std::initializer_list<const char*> mask) {
  JsonObject w = doc["writes"].add<JsonObject>();
  w["update"]["name"] = docName(path);
  JsonObject fields = w["update"]["fields"].to<JsonObject>();
  if (mask.size()) {
    JsonArray paths = w["updateMask"]["fieldPaths"].to<JsonArray>();
    for (const char* m : mask) paths.add(m);
    paths.add("written_at");
  }
  fTs(fields, "written_at", millis());
  return fields;
}
static void addSetWrite(JsonDocument& doc, const String& path, JsonObject* out) { *out = addWrite(doc, path, {}); }

static void enqueue(ItemKind kind, const String& body) {
  if (!cloudEnabled()) return;
  if (queue.size() >= CLOUD_QUEUE_MAX) {
    Serial.println("[cloud] queue full, dropping oldest");
    queue.pop_front();
  }
  queue.push_back({kind, body, 0});
}

static void enqueueCommit(JsonDocument& doc) {
  String body;
  serializeJson(doc, body);
  enqueue(ITEM_FIRESTORE, body);
}

static String resolveTimes(const String& in) {
  String out;
  int pos = 0;
  while (true) {
    int a = in.indexOf(TS_OPEN, pos);
    if (a < 0) break;
    int b = in.indexOf("@@", a + 3);
    out += in.substring(pos, a);
    out += String((unsigned long long)epochMsAt(in.substring(a + 3, b).toInt()));
    pos = b + 2;
  }
  return out + in.substring(pos);
}

// ---------- HTTP ----------
static int post(const String& url, const String& body, const char* contentType, String* response, bool auth) {
  HTTPClient http;
  http.setTimeout(8000);
  if (!http.begin(tls, url)) return -1;
  http.addHeader("Content-Type", contentType);
  if (auth) http.addHeader("Authorization", "Bearer " + idToken);
  uint32_t t0 = millis();
  int code = http.POST(body);
  lastRttMs = millis() - t0;
  if (response) *response = http.getString();
  http.end();
  return code;
}

static bool signIn() {
  String url, body, resp;
  JsonDocument req;
  if (refreshToken.length()) {
    url = String("https://securetoken.googleapis.com/v1/token?key=") + FIREBASE_API_KEY;
    body = "grant_type=refresh_token&refresh_token=" + refreshToken;
    if (post(url, body, "application/x-www-form-urlencoded", &resp, false) == 200) {
      JsonDocument r;
      deserializeJson(r, resp);
      idToken = r["id_token"].as<String>();
      refreshToken = r["refresh_token"].as<String>();
      tokenExpiresMs = millis() + (r["expires_in"].as<String>().toInt() - 300) * 1000UL;
      return true;
    }
  }
  url = String("https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=") + FIREBASE_API_KEY;
  req["email"] = FIREBASE_EMAIL;
  req["password"] = FIREBASE_PASSWORD;
  req["returnSecureToken"] = true;
  serializeJson(req, body);
  int code = post(url, body, "application/json", &resp, false);
  if (code != 200) {
    Serial.printf("[cloud] sign-in failed (%d): %s\n", code, resp.substring(0, 160).c_str());
    return false;
  }
  JsonDocument r;
  deserializeJson(r, resp);
  idToken = r["idToken"].as<String>();
  refreshToken = r["refreshToken"].as<String>();
  tokenExpiresMs = millis() + (r["expiresIn"].as<String>().toInt() - 300) * 1000UL;
  Serial.println("[cloud] signed in to Firebase");
  return true;
}

static bool sendItem(Item& it) {
  String resp;
  int code;
  if (it.kind == ITEM_DISCORD) {
    code = post(DISCORD_WEBHOOK_URL, it.body, "application/json", &resp, false);
  } else {
    String url = String("https://firestore.googleapis.com/v1/projects/") + FIREBASE_PROJECT_ID +
                 "/databases/(default)/documents:commit";
    sentCount++;
    code = post(url, resolveTimes(it.body), "application/json", &resp, true);
    if (code == 200) okCount++;
    if (code == 401) idToken = "";  // force a fresh sign-in
  }
  if (code >= 200 && code < 300) return true;
  Serial.printf("[cloud] %s write failed (%d): %s\n", it.kind == ITEM_DISCORD ? "discord" : "firestore", code,
                resp.substring(0, 200).c_str());
  return false;
}

static void heartbeat() {
  JsonDocument doc;
  // MQ-135 sits on the gateway, so its room-air reading goes with the gateway's metrics.
  JsonObject gw = addWrite(doc, "metrics/gateway", {"mq135_ao_v", "mq135_at"});
  fDbl(gw, "mq135_ao_v", sensorsRoomAirV());
  fTs(gw, "mq135_at", millis());
#ifdef USE_REMOTE_NODE
  // Node -> gateway over ESP-NOW: packets the node sent vs. packets that arrived here.
  // Not written until the node has been heard, so the dashboard shows it offline.
  LinkStats ls = linkStats();
  if (ls.lastSeenMs) {
    JsonObject f;
    addSetWrite(doc, "nodes/" NODE_ID, &f);
    fStr(f, "label", NODE_LABEL);
    fBool(f, "sim", false);
    fTs(f, "last_seen", ls.lastSeenMs);
    fInt(f, "latency_ms", ls.latencyMs);
    fInt(f, "sent", ls.sent);
    fInt(f, "received", ls.received);
  }
#else
  JsonObject f;
  addSetWrite(doc, "nodes/" NODE_ID, &f);
  fStr(f, "label", NODE_LABEL);
  fBool(f, "sim", false);
  fTs(f, "last_seen", millis());
  fInt(f, "latency_ms", lastRttMs);
  // One board, no separate node: "sent/received" count our own Firestore commits.
  fInt(f, "sent", sentCount);
  fInt(f, "received", okCount);
#endif
#if SIM_NODES > 0
  // Simulated nodes: each "sends" 10 packets/s like node-01 and loses about 1 in 200.
  static uint32_t simSent[SIM_NODES] = {}, simReceived[SIM_NODES] = {};
  for (int i = 0; i < SIM_NODES; i++) {
    uint32_t n = HEARTBEAT_MS / SAMPLE_PERIOD_MS;
    simSent[i] += n;
    simReceived[i] += n - (esp_random() % 200 < n ? 1 : 0);
    JsonObject s;
    addSetWrite(doc, "nodes/node-" + String(i + 2 < 10 ? "0" : "") + String(i + 2), &s);
    fStr(s, "label", "Simulated node " + String(i + 2));
    fBool(s, "sim", true);
    fTs(s, "last_seen", millis());
    fInt(s, "latency_ms", 3 + esp_random() % 6);
    fInt(s, "sent", simSent[i]);
    fInt(s, "received", simReceived[i]);
  }
#endif
  String body;
  serializeJson(doc, body);
  Item it = {ITEM_FIRESTORE, body, 0};
  sendItem(it);
}

void cloudBegin() {
  if (!cloudEnabled()) {
    Serial.println("[cloud] WIFI_SSID empty: running offline");
    return;
  }
  tls.useBuiltinCACertBundle();
  WiFi.mode(WIFI_STA);
  // Full TX power browned out the board on USB power with the MQ-3 heater and servo attached.
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  configTime(0, 0, "pool.ntp.org", "time.google.com");

  // Boot marker, plus the AI model's held-out accuracy for the dashboard.
  JsonDocument doc;
  JsonObject f = addWrite(doc, "metrics/gateway", {"boot_at", "simulated", "ai_accuracy", "ai_accuracy_sample"});
  fTs(f, "boot_at", millis());
  fBool(f, "simulated", false);
  fDbl(f, "ai_accuracy", BREATH_MODEL_TEST_ACCURACY);
  fBool(f, "ai_accuracy_sample", false);
  enqueueCommit(doc);
  bootQueued = true;
}

void cloudLoop(bool mayBlock) {
  if (!cloudEnabled()) return;
  // Report connection progress whenever it changes, so a silent stall shows where it stops.
  static int lastWifi = -1;
  static bool lastSynced = false;
  int wifi = WiFi.status();
  bool synced = wifi == WL_CONNECTED && timeSynced();
  if (wifi != lastWifi || synced != lastSynced) {
    Serial.printf("[cloud] WiFi status %d (3=connected, 1=hotspot not found, 4/6=wrong password or lost)%s\n", wifi,
                  synced ? ", clock synced" : "");
    lastWifi = wifi;
    lastSynced = synced;
  }
  if (!mayBlock) return;
  if (wifi != WL_CONNECTED || !synced) return;
  if (millis() < nextTryMs) return;

  if (idToken.length() == 0 || (int32_t)(millis() - tokenExpiresMs) > 0) {
    if (!signIn()) {
      nextTryMs = millis() + 10000;
      return;
    }
  }

  if (!queue.empty()) {
    Item& it = queue.front();
    if (sendItem(it)) {
      queue.pop_front();
    } else if (++it.failures >= 5) {
      Serial.println("[cloud] giving up on one item after 5 tries");
      queue.pop_front();
    } else {
      nextTryMs = millis() + 3000;
    }
    return;
  }

  if (millis() - lastHeartbeatMs >= HEARTBEAT_MS) {
    lastHeartbeatMs = millis();
    heartbeat();
  }
}

// ---------- Events (shapes from bridge.js) ----------
void cloudCheckIn(const String& tag, int slot, uint32_t atMs) {
  JsonDocument doc;
  JsonObject g;
  addSetWrite(doc, "guests/" + tag, &g);
  fInt(g, "slot", slot);
  fTs(g, "checked_in_at", atMs);
  fNull(g, "bac");
  fNull(g, "measured_at");
  fNull(g, "collected_at");
  JsonObject s;
  addSetWrite(doc, "slots/" + String(slot), &s);
  fStr(s, "tag_uid", tag);
  fBool(s, "latch_open", false);
  fNull(s, "opened_at");
  enqueueCommit(doc);
}

void cloudBlow(const BlowRecord& b) {
  JsonDocument doc;
  // Firestore auto-ids are 20 random characters; make one locally.
  static const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
  String id;
  for (int i = 0; i < 20; i++) id += abc[esp_random() % 62];

  JsonObject f;
  addSetWrite(doc, "blows/" + id, &f);
  fStr(f, "node_id", NODE_ID);
  fStr(f, "tag_uid", b.tag);
  fInt(f, "slot", b.slot);
  fTs(f, "started_at", b.startedMs);
  fTs(f, "ended_at", b.endedMs);
  JsonArray values = f["samples"]["arrayValue"]["values"].to<JsonArray>();
  for (int i = 0; i < b.count; i++) {
    JsonObject sf = values.add<JsonObject>()["mapValue"]["fields"].to<JsonObject>();
    fDbl(sf, "mq3_bac", b.samples[i].mq3_bac);
    fInt(sf, "mq3_raw", b.samples[i].mq3_raw);
    fDbl(sf, "rh_pct", b.samples[i].rh_pct);
    fDbl(sf, "temp_c", b.samples[i].temp_c);
    fDbl(sf, "mic_rms", b.samples[i].mic_rms);
    fInt(sf, "mq135_raw", b.samples[i].mq135_raw);
    fDbl(sf, "mq135_ao_v", b.samples[i].mq135_ao_v);
    fBool(sf, "blowing", b.blowing[i]);
  }
  // On-device AI: breath validity (valid_breath / invalid).
  JsonObject probs = f["class_probs"]["mapValue"]["fields"].to<JsonObject>();
  fDbl(probs, "valid_breath", b.pValid);
  fDbl(probs, "invalid", 1 - b.pValid);
  fStr(f, "verdict", b.pValid > 0.5f ? "valid_breath" : "invalid");
  if (b.measured) fDbl(f, "bac", b.bac); else fNull(f, "bac");
  fStr(f, "decision", b.decision);
  // Data-collection blow: only the labelled sample is written, no guest or slot changes.
  if (b.label) {
    fStr(f, "label", b.label);
    enqueueCommit(doc);
    return;
  }

  if (b.measured) {
    JsonObject g = addWrite(doc, "guests/" + b.tag, {"bac", "measured_at"});
    fDbl(g, "bac", b.bac);
    fTs(g, "measured_at", b.endedMs);
  }
  if (strcmp(b.decision, "release") == 0) {
    JsonObject s = addWrite(doc, "slots/" + String(b.slot), {"tag_uid", "latch_open", "opened_at"});
    fStr(s, "tag_uid", b.tag);
    fBool(s, "latch_open", true);
    fTs(s, "opened_at", b.endedMs);
  }
  enqueueCommit(doc);
}

void cloudKeyPresent(int slot, bool present, uint32_t atMs) {
  JsonDocument doc;
  JsonObject s = addWrite(doc, "slots/" + String(slot), {"key_present", "key_checked_at"});
  fBool(s, "key_present", present);
  fTs(s, "key_checked_at", atMs);
  enqueueCommit(doc);
}

void cloudCollect(const String& tag, int slot, uint32_t atMs) {
  JsonDocument doc;
  JsonObject g = addWrite(doc, "guests/" + tag, {"collected_at"});
  fTs(g, "collected_at", atMs);
  JsonObject s;
  addSetWrite(doc, "slots/" + String(slot), &s);
  fNull(s, "tag_uid");
  fBool(s, "latch_open", false);
  fNull(s, "opened_at");
  enqueueCommit(doc);
}

void cloudDiscord(const String& text) {
  if (strlen(DISCORD_WEBHOOK_URL) == 0) return;
  JsonDocument doc;
  doc["content"] = text;
  String body;
  serializeJson(doc, body);
  enqueue(ITEM_DISCORD, body);
}
