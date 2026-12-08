// Breath-port sensors: MQ-3 (alcohol), DHT11 (breath humidity), KY-032 (someone at
// the port) and KY-037 (air / sound activity).
#pragma once
#include <Arduino.h>
#include <Wire.h>

typedef struct {
  uint32_t mq3_raw;
  float mq3_ao_v;
  float mq3_bac;   // per mille, estimate
  float temp_c;    // NAN if DHT11 missing
  float rh_pct;    // NAN if DHT11 missing
  float mic_rms;   // 0..1 activity from KY-037 edges since the last sample
  uint32_t mq135_raw;
  float mq135_ao_v;  // MQ-135 module output (room air), volts at AO
} Sample;

void sensorsBegin();
// Call every loop: keeps the KY-032 window and the MQ-3 clean-air baseline moving.
void sensorsUpdate(bool idle);
Sample sensorsRead();          // newest values, no waiting
// Blow window: call sensorsBlowStart() once, then sensorsBlowNext() per sample (10 Hz).
// Returns false when a sample was lost on the way (gateway build) and was filled in.
void sensorsBlowStart();
bool sensorsBlowNext(Sample* out);
bool sensorsNodeOnline();      // gateway build: sensor node heard in the last 3 s
bool sensorsPresence();      // KY-032: something in front of it (now: the key in its slot)
bool sensorsHumidityOk();    // DHT11 gave a reading recently
bool sensorsWarm();          // MQ-3 heater past warm-up
float sensorsBaselineV();
float sensorsRoomAirV();     // MQ-135 AO volts, averaged

// OLED I2C health (Wire, D21/D22). A glitch can leave the OLED holding SDA low, which only a
// power cycle used to clear; i2cRecoverBus() frees the bus in software.
bool i2cPresent(TwoWire& bus, uint8_t addr);
void i2cRecoverBus(TwoWire& bus, int sda, int scl);  // unstick SDA, restart that bus
