// Gateway side of the ESP-NOW link to the breath-port sensor node (gateway build only,
// -DUSE_REMOTE_NODE). The node streams one NodePacket per 100 ms; the gateway acks each one.
#pragma once
#include <Arduino.h>
#include "node_packet.h"

typedef struct {
  uint32_t sent;        // packets the node has sent (from its seq numbers)
  uint32_t received;    // packets that arrived here
  uint32_t latencyMs;   // node -> gateway, half the node's measured round trip
  uint32_t lastSeenMs;  // gateway millis() of the last packet
} LinkStats;

void linkBegin();
void linkLoop();                     // call every loop: drains the receive buffer, sends acks
bool linkOnline();                   // a packet in the last 3 s
bool linkLatest(NodePacket* out);    // newest packet; false if none yet
// Next packet in seq order after `afterSeq` (waits up to timeoutMs). Returns false on timeout.
bool linkNext(uint32_t afterSeq, NodePacket* out, uint32_t timeoutMs);
LinkStats linkStats();
