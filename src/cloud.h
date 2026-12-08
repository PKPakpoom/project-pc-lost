// Firestore (REST) + Discord webhook. Writes mirror bridge/bridge.js in the kheemao-box
// repo (checkIn, writeBlow, collect, writeNodes) so the dashboard reads them unchanged.
// Every event is queued with its millis() time and sent when WiFi, NTP and auth are
// ready, so the locker keeps working offline.
#pragma once
#include <Arduino.h>
#include "sensors.h"

typedef struct {
  String tag;
  int slot;
  uint32_t startedMs, endedMs;  // millis()
  const Sample* samples;
  const bool* blowing;
  int count;
  bool measured;                 // false = no breath detected (decision "retry")
  float bac;
  const char* decision;          // "release" | "hold" | "retry"
  const char* label;             // training label in data-collection mode, else nullptr
  float pValid;                  // AI: probability the blow was a real breath
} BlowRecord;

void cloudBegin();
// Sends at most one queued item per call. Pass false while timing-critical work runs.
void cloudLoop(bool mayBlock);
bool cloudEnabled();
bool cloudOnline();
int cloudPending();

void cloudCheckIn(const String& tag, int slot, uint32_t atMs);
void cloudBlow(const BlowRecord& b);
void cloudCollect(const String& tag, int slot, uint32_t atMs);
// KY-032 at the key slot, checked when the latch closes.
void cloudKeyPresent(int slot, bool present, uint32_t atMs);
void cloudDiscord(const String& text);
