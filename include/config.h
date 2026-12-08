// KheeMao Box: pins, product rules and sensor calibration in one place.
#pragma once
#include <Arduino.h>

// ---------- Pins (verified on the board 2026-12-07) ----------
#define PIN_I2C_SDA   21  // OLED bus (Wire)
#define PIN_I2C_SCL   22
#define PIN_DHT       25  // DHT11 data, 3V3 supply. On the gateway in the two-board build
#define PIN_RFID_SS   27
#define PIN_RFID_RST  4
#define PIN_RFID_SCK  18
#define PIN_RFID_MOSI 23
#define PIN_RFID_MISO 19
#define PIN_SERVO     13  // MG90S signal
#define PIN_KY032     33  // obstacle at breath port, pulses LOW (not a strapping pin)
#define PIN_KY037     32  // KY-037 sound / blow DO, either polarity
#define PIN_MQ3_AO    34  // ADC1 (works with WiFi). AO -> 10k -> GPIO34 -> 20k -> GND
#define PIN_MQ135_AO  35  // ADC1, room-air reference. Same 10k/20k divider as the MQ-3

#define OLED_ADDR  0x3C

// ---------- Product rules (same values as dashboard/src/data/model.js) ----------
#define NODE_ID            "node-01"
// Scalability demo: the gateway also reports this many simulated nodes (node-02, node-03...),
// marked sim:true so the dashboard tags them SIM and leaves them out of the real metrics.
#define SIM_NODES          2
#define NODE_LABEL         "Breath port"
#define SLOT_COUNT         1      // the box has one key slot
#define LIMIT_BAC          0.2f   // per mille; at or below this the key may be released
#define ELIMINATION        0.15f  // per mille per hour (Widmark beta)
#define LATCH_OPEN_MS      10000  // latch closes itself after this
// 0 = no servo fitted (demo): the latch is still timed (10 s open) and reported to Firestore
// and Discord, but nothing moves. 1 = drive the MG90S on PIN_SERVO.
#define USE_SERVO          1
#define CARD_COOLDOWN_MS   5000   // after a collect, the same card is ignored this long (no instant re-deposit)
#define SERVO_LOCK_DEG     0
#define SERVO_OPEN_DEG     90

// ---------- Blow procedure ----------
#define BLOW_SAMPLES       60     // 6 s at 10 Hz, the window the AI model was trained on
#define LABEL_SAMPLES      100    // 10 s at 10 Hz, label (data collection) mode
#define SAMPLE_PERIOD_MS   100
#define KY032_HIT_PULSES   2      // pulses per 250 ms window that count as "someone there"
#define MIC_EDGES_FULL     20     // KY-037 edges per 100 ms that map to mic_rms = 1.0
#define MIC_BLOW_LEVEL     0.15f  // mic_rms above this marks a sample as "air moving" (also an AI feature)
// Who decides "real breath": 0 = the earlier rule below, 1 = the AI decision tree (demo setting).
// The AI still runs and is reported (verdict, class_probs) either way.
#define AI_DECIDES         1
#define MIN_BLOW_SAMPLES   10     // rule: >= 1 s of air moving
#define MIN_RH_RISE        2.0f   // rule: %RH rise during the blow; skipped if the DHT11 has no reading

// ---------- MQ-3 (estimate until calibrated against a reference) ----------
// Clean-air AO voltage from the first test batch (raw ~145 -> 0.39 V). Replaced at run
// time by a slow-tracking baseline once the sensor has warmed up.
#define MQ3_VC             5.0f   // module supply (VIN)
#define MQ3_DIVIDER        1.5f   // (10k + 20k) / 20k
#define MQ3_CLEAN_AIR_AO_V 0.39f
#define MQ3_CLEAN_RATIO    60.0f  // Rs/R0 in clean air (MQ-3 datasheet)
#define MQ3_CURVE_A        0.3934f  // mg/L = A * (Rs/R0)^B, alcohol curve fit
#define MQ3_CURVE_B        -1.504f
#define BREATH_TO_BLOOD    2.1f   // per mille per mg/L of breath (2100:1 partition)
#define MQ3_WARMUP_MS      120000 // heater warm-up after power-on; label (data collection) blows wait for it

// ---------- Cloud ----------
#define HEARTBEAT_MS       5000   // nodes/node-01 status write (free-quota friendly)
#define CLOUD_QUEUE_MAX    24
