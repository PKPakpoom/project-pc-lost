#include "sensors.h"
#include <Wire.h>
#include <Adafruit_SHT31.h>
#include "config.h"

static Adafruit_SHT31 sht31;
static bool shtOk = false;

static volatile uint32_t ky032Pulses = 0;
static volatile uint32_t ky037Edges = 0;
static void IRAM_ATTR onKy032() { ky032Pulses = ky032Pulses + 1; }
static void IRAM_ATTR onKy037() { ky037Edges = ky037Edges + 1; }

static bool presence = false;
static uint32_t lastHitMs = 0;
static float baselineV = MQ3_CLEAN_AIR_AO_V;

void sensorsBegin() {
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_MQ3_AO, ADC_11db);
  shtOk = sht31.begin(SHT31_ADDR);  // Wire already started by main

  // INPUT_PULLUP: without it the KY-032 line floated and read thousands of fake pulses.
  pinMode(PIN_KY032, INPUT_PULLUP);
  pinMode(PIN_KY037, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_KY032), onKy032, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_KY037), onKy037, CHANGE);
}

static float readAoVolts(uint32_t* rawOut) {
  uint32_t raw = 0, mv = 0;
  for (int i = 0; i < 16; i++) {
    raw += analogRead(PIN_MQ3_AO);
    mv += analogReadMilliVolts(PIN_MQ3_AO);
  }
  if (rawOut) *rawOut = raw / 16;
  return (mv / 16) / 1000.0f * MQ3_DIVIDER;
}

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

  // Clean-air baseline: follow drops quickly, rises very slowly, and only while idle
  // and warm, so a blow or lingering vapor does not drag it up.
  static uint32_t lastBase = 0;
  if (idle && sensorsWarm() && millis() - lastBase >= 1000) {
    lastBase = millis();
    float v = readAoVolts(nullptr);
    baselineV = v < baselineV ? v : baselineV + 0.002f * (v - baselineV);
  }
}

Sample sensorsRead() {
  Sample s;
  s.mq3_ao_v = readAoVolts(&s.mq3_raw);
  s.mq3_bac = max(0.0f, bacFromVolts(s.mq3_ao_v));
  s.temp_c = NAN;
  s.rh_pct = NAN;
  if (shtOk && !sht31.readBoth(&s.temp_c, &s.rh_pct)) {
    s.temp_c = NAN;
    s.rh_pct = NAN;
  }
  noInterrupts();
  uint32_t e = ky037Edges;
  ky037Edges = 0;
  interrupts();
  s.mic_rms = min(1.0f, e / (float)MIC_EDGES_FULL);
  return s;
}

bool sensorsPresence() { return presence; }
bool sensorsShtOk() { return shtOk; }
bool sensorsWarm() { return millis() > MQ3_WARMUP_MS; }
float sensorsBaselineV() { return baselineV; }
