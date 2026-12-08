#include "sensors.h"
#include <Wire.h>
#include <DHTesp.h>
#include "config.h"
#ifdef USE_REMOTE_NODE
#include "link.h"
#endif

// DHT11 is wired to this board in both builds (gateway D25 since the split).
static uint32_t lastDhtOkMs = 0;

// DHTesp reads in a critical section; the Adafruit DHT library lost its timing (always NaN)
// once WiFi was running.
static DHTesp dht;
static float lastTemp = NAN, lastHum = NAN;
static uint32_t lastDhtReadMs = 0;

// DHT11 can measure about once a second; between measurements return the last values.
static void dhtPoll() {
  if (lastDhtReadMs && millis() - lastDhtReadMs < 1100) return;
  lastDhtReadMs = millis();
  TempAndHumidity v = dht.getTempAndHumidity();
  if (dht.getStatus() == DHTesp::ERROR_NONE) {
    lastTemp = v.temperature;
    lastHum = v.humidity;
    if (!lastDhtOkMs) Serial.printf("DHT11 ok: %.1f C, %.0f %%\n", lastTemp, lastHum);
    lastDhtOkMs = millis();
  }
}

static volatile uint32_t ky032Pulses = 0;
static volatile uint32_t ky037Edges = 0;
static void IRAM_ATTR onKy032() { ky032Pulses = ky032Pulses + 1; }
#ifndef USE_REMOTE_NODE
static void IRAM_ATTR onKy037() { ky037Edges = ky037Edges + 1; }
#endif

static bool presence = false;
static uint32_t lastHitMs = 0;
static float baselineV = MQ3_CLEAN_AIR_AO_V;

bool i2cPresent(TwoWire& bus, uint8_t addr) {
  bus.beginTransmission(addr);
  return bus.endTransmission() == 0;
}

void i2cRecoverBus(TwoWire& bus, int sda, int scl) {
  bus.end();
  // A device stuck mid-byte holds SDA low; up to 9 SCL pulses let it finish and release.
  pinMode(sda, INPUT_PULLUP);
  pinMode(scl, OUTPUT_OPEN_DRAIN);
  digitalWrite(scl, HIGH);
  for (int i = 0; i < 9 && digitalRead(sda) == LOW; i++) {
    digitalWrite(scl, LOW);
    delayMicroseconds(5);
    digitalWrite(scl, HIGH);
    delayMicroseconds(5);
  }
  // STOP condition: SDA low -> high while SCL is high.
  pinMode(sda, OUTPUT_OPEN_DRAIN);
  digitalWrite(sda, LOW);
  delayMicroseconds(5);
  digitalWrite(scl, HIGH);
  delayMicroseconds(5);
  digitalWrite(sda, HIGH);
  delayMicroseconds(5);
  bus.begin(sda, scl);
  bus.setTimeOut(50);
}

void sensorsBegin() {
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MQ135_AO, ADC_11db);
  // INPUT_PULLUP: without it the KY-032 line floated and read thousands of fake pulses.
  pinMode(PIN_KY032, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_KY032), onKy032, FALLING);
  dht.setup(PIN_DHT, DHTesp::DHT11);
#ifndef USE_REMOTE_NODE
  // MQ-3 and KY-037 on this board (single-board build). In the gateway build they are on
  // the sensor node and arrive over ESP-NOW.
  analogSetPinAttenuation(PIN_MQ3_AO, ADC_11db);
  pinMode(PIN_KY037, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_KY037), onKy037, CHANGE);
#endif
}

// Both gas sensors sit behind the same 10k/20k divider, so the same scale applies.
static float readPinAoVolts(int pin, uint32_t* rawOut) {
  uint32_t raw = 0, mv = 0;
  for (int i = 0; i < 16; i++) {
    raw += analogRead(pin);
    mv += analogReadMilliVolts(pin);
  }
  if (rawOut) *rawOut = raw / 16;
  return (mv / 16) / 1000.0f * MQ3_DIVIDER;
}
#ifdef USE_REMOTE_NODE
// MQ-3 AO from the node's newest packet (the node already undid the divider).
static float readAoVolts(uint32_t* rawOut) {
  NodePacket p;
  if (!linkLatest(&p)) return NAN;
  if (rawOut) *rawOut = p.mq3_raw;
  return p.mq3_ao_mv / 1000.0f;
}
#else
static float readAoVolts(uint32_t* rawOut) { return readPinAoVolts(PIN_MQ3_AO, rawOut); }
#endif

// Rs is proportional to (Vc - V) / V, so Rs/R0 needs no load-resistor value.
static float bacFromVolts(float v) {
  v = constrain(v, 0.01f, MQ3_VC - 0.01f);
  float b = constrain(baselineV, 0.01f, MQ3_VC - 0.01f);
  float rsOverClean = ((MQ3_VC - v) / v) / ((MQ3_VC - b) / b);
  float ratio = MQ3_CLEAN_RATIO * rsOverClean;
  float mgPerL = MQ3_CURVE_A * powf(ratio, MQ3_CURVE_B);
  return mgPerL * BREATH_TO_BLOOD;
}

void sensorsUpdate(bool idle) {
  // KY-032 only pulses while it sees something, so count pulses per 250 ms window
  // and hold "present" for 500 ms after the last busy window.
  static uint32_t windowStart = 0;
  if (millis() - windowStart >= 250) {
    windowStart = millis();
    noInterrupts();
    uint32_t p = ky032Pulses;
    ky032Pulses = 0;
    interrupts();
    if (p >= KY032_HIT_PULSES) lastHitMs = millis();
    presence = lastHitMs && millis() - lastHitMs < 500;
  }

  // Keep the DHT11 reading fresh while idle too, so a missing sensor is noticed and the
  // pre-blow humidity is current.
  if (idle) dhtPoll();

  // Clean-air baseline: follow drops quickly, rises very slowly, and only while idle
  // and warm, so a blow or lingering vapor does not drag it up.
  static uint32_t lastBase = 0;
  if (idle && sensorsWarm() && millis() - lastBase >= 1000) {
    lastBase = millis();
    float v = readAoVolts(nullptr);
    if (!isnan(v)) baselineV = v < baselineV ? v : baselineV + 0.002f * (v - baselineV);
  }
}

#ifdef USE_REMOTE_NODE
static Sample fromPacket(const NodePacket& p) {
  Sample s;
  s.mq3_raw = p.mq3_raw;
  s.mq3_ao_v = p.mq3_ao_mv / 1000.0f;
  s.mq3_bac = max(0.0f, bacFromVolts(s.mq3_ao_v));
  dhtPoll();  // DHT11 is on the gateway; the node's temp/rh fields are not used
  bool fresh = lastDhtOkMs && millis() - lastDhtOkMs < 10000;
  s.temp_c = fresh ? lastTemp : NAN;
  s.rh_pct = fresh ? lastHum : NAN;
  s.mic_rms = p.mic_rms;
  s.mq135_ao_v = readPinAoVolts(PIN_MQ135_AO, &s.mq135_raw);  // MQ-135 stays on the gateway
  return s;
}

Sample sensorsRead() {
  NodePacket p = {};
  if (linkLatest(&p)) return fromPacket(p);
  Sample s = fromPacket(p);
  s.mq3_ao_v = s.mq3_bac = s.temp_c = s.rh_pct = NAN;
  s.mic_rms = 0;
  return s;
}

static uint32_t blowSeq = 0;
static Sample lastBlowSample;
void sensorsBlowStart() {
  NodePacket p;
  blowSeq = linkLatest(&p) ? p.seq : 0;
  lastBlowSample = sensorsRead();
}
// The blow window is the next consecutive seqs from the node, so its timing is the node's
// 10 Hz clock. A lost packet is filled with the previous sample and reported as missing.
bool sensorsBlowNext(Sample* out) {
  NodePacket p;
  bool got = linkNext(blowSeq, &p, 250);
  blowSeq++;
  if (got) lastBlowSample = fromPacket(p);
  *out = lastBlowSample;
  return got;
}
bool sensorsNodeOnline() { return linkOnline(); }
bool sensorsHumidityOk() { return lastDhtOkMs && millis() - lastDhtOkMs < 10000; }
bool sensorsWarm() {
  NodePacket p;
  return linkOnline() && linkLatest(&p) && p.up_ms > MQ3_WARMUP_MS;  // the heater is on the node
}
#else
static uint32_t blowTickMs = 0;
void sensorsBlowStart() {
  sensorsRead();  // clears mic edges counted before the blow
  blowTickMs = millis();
}
bool sensorsBlowNext(Sample* out) {
  while (millis() - blowTickMs < SAMPLE_PERIOD_MS) delay(1);
  blowTickMs = millis();
  *out = sensorsRead();
  return true;
}
bool sensorsNodeOnline() { return true; }
bool sensorsHumidityOk() { return lastDhtOkMs && millis() - lastDhtOkMs < 10000; }
bool sensorsWarm() { return millis() > MQ3_WARMUP_MS; }

Sample sensorsRead() {
  Sample s;
  s.mq3_ao_v = readAoVolts(&s.mq3_raw);
  s.mq3_bac = max(0.0f, bacFromVolts(s.mq3_ao_v));
  s.mq135_ao_v = readPinAoVolts(PIN_MQ135_AO, &s.mq135_raw);
  dhtPoll();
  bool fresh = sensorsHumidityOk();
  s.temp_c = fresh ? lastTemp : NAN;
  s.rh_pct = fresh ? lastHum : NAN;
  noInterrupts();
  uint32_t e = ky037Edges;
  ky037Edges = 0;
  interrupts();
  s.mic_rms = min(1.0f, e / (float)MIC_EDGES_FULL);
  return s;
}
#endif

bool sensorsPresence() { return presence; }
float sensorsBaselineV() { return baselineV; }
float sensorsRoomAirV() { return readPinAoVolts(PIN_MQ135_AO, nullptr); }
