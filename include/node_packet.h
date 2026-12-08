// ESP-NOW messages between the breath-port sensor node and the gateway.
// Shared by src/node/node_main.cpp (sender) and src/link.cpp (gateway).
#pragma once
#include <stdint.h>

#define NODE_PACKET_MAGIC 0x314E4D4Bu  // "KMN1"
#define NODE_ACK_MAGIC    0x31414D4Bu  // "KMA1"

// One sample, sent every 100 ms (10 Hz), built exactly like the single-board sensorsRead().
typedef struct __attribute__((packed)) {
  uint32_t magic;
  char node_id[12];
  uint32_t seq;          // +1 per sample; a gap on the gateway = a lost packet
  uint32_t up_ms;        // node millis() when the sample was taken (also MQ-3 warm-up clock)
  uint16_t mq3_raw;      // ADC, 16-read average
  uint16_t mq3_ao_mv;    // MQ-3 AO in mV (divider already undone)
  float temp_c;          // NAN if the DHT11 has no reading in the last 10 s
  float rh_pct;          // NAN if the DHT11 has no reading in the last 10 s
  float mic_rms;         // KY-037 edges in the last 100 ms / MIC_EDGES_FULL, capped at 1
  uint16_t last_rtt_ms;  // round trip of the last acked packet, for the latency metric
  uint16_t retries;      // resends since boot (no MAC-level ack)
} NodePacket;

// Gateway -> node, one per packet: echoes seq and up_ms so the node can time the round trip.
typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint32_t seq;
  uint32_t up_ms;
} NodeAck;
