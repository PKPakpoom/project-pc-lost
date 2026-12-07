// Breath-port sensors: MQ-3 (alcohol), SHT31 (breath humidity), KY-032 (someone at
// the port) and KY-037 (air / sound activity).
#pragma once
#include <Arduino.h>

typedef struct {
  uint32_t mq3_raw;
  float mq3_ao_v;
  float mq3_bac;   // per mille, estimate
  float temp_c;    // NAN if SHT31 missing
  float rh_pct;    // NAN if SHT31 missing
  float mic_rms;   // 0..1 activity from KY-037 edges since the last sample
} Sample;

void sensorsBegin();
// Call every loop: keeps the KY-032 window and the MQ-3 clean-air baseline moving.
void sensorsUpdate(bool idle);
Sample sensorsRead();
bool sensorsPresence();      // KY-032: someone is at the breath port
bool sensorsShtOk();
bool sensorsWarm();          // MQ-3 heater past warm-up
float sensorsBaselineV();
