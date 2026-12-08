// KheeMao Box gateway + breath port on one ESP32.
// Tap an unknown card -> deposit key in a free slot. Tap a known card -> blow test;
// the latch opens only if a real blow was detected and the alcohol estimate is at or
// below LIMIT_BAC. Events go to Firestore and Discord (see cloud.h).
#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <MFRC522.h>
#include <ESP32Servo.h>
#include <Preferences.h>
#include "config.h"
#include "sensors.h"
#include "cloud.h"
#include "breath_model.h"
#ifdef USE_REMOTE_NODE
#include "link.h"
#endif

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);
#if USE_SERVO
Servo latch;
#endif
Preferences store;  // NVS: survives reboot

bool oledOk = false;
String slotTag[SLOT_COUNT + 1];  // index 1..SLOT_COUNT, "" = empty

typedef enum { ST_IDLE, ST_DEPOSIT, ST_RELEASE, ST_RESULT } State;
State state = ST_IDLE;
uint32_t stateUntil = 0;
int activeSlot = 0;

// ---------- OLED ----------
void screen(const String& title, const String& big, const String& l1 = "", const String& l2 = "") {
  if (!oledOk) return;
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.println(title);
  oled.setCursor(0, 14);
  oled.setTextSize(big.length() <= 10 ? 2 : 1);
  oled.println(big);
  oled.setTextSize(1);
  oled.setCursor(0, 40);
  oled.println(l1);
  oled.println(l2);
  oled.display();
}

int freeSlots() {
  int n = 0;
  for (int s = 1; s <= SLOT_COUNT; s++) n += slotTag[s].isEmpty();
  return n;
}

// Data-collection mode: set over USB serial with "label <name>", ended with "label off".
// Every tap then records one labelled blow; no deposit, no latch, no guest/slot writes.
String collectLabel;

bool rfidAlive();

// Which sensors are not working right now (empty = all good). The box only takes a card
// when this is empty. KY-032 and KY-037 cannot be checked this way: both are silent when
// nothing is in front of them, which looks the same as a loose wire.
String sensorFaults(const Sample& x) {
  String f;
  auto add = [&](const char* name) { f += (f.length() ? " " : "") + String(name); };
  if (!sensorsNodeOnline()) {
    add("NODE");
  } else {
    // The ADC tops out near 3.1 V at the pin (~4.65 V at AO after the divider): above 4.5 V the
    // reading is clipped (divider leg loose, or heater just switched on) and the BAC is nonsense.
    if (isnan(x.mq3_ao_v) || x.mq3_ao_v < 0.05f || x.mq3_ao_v > 4.5f) add("MQ3");
    if (!sensorsHumidityOk()) add("DHT11");
  }
  if (isnan(x.mq135_ao_v) || x.mq135_ao_v < 0.05f || x.mq135_ao_v > 4.5f) add("MQ135");
  if (!rfidAlive()) add("RFID");
  return f;
}

void showIdle() {
  String net = !cloudEnabled() ? "offline" : cloudOnline() ? "online" : "connecting";
  if (cloudPending()) net += " (" + String(cloudPending()) + " queued)";
  if (!collectLabel.isEmpty()) {
    screen("LABEL MODE", collectLabel, "Tap card, then blow", sensorsWarm() ? net : "MQ-3 warming up");
    return;
  }
  // Idle: live sensor values under the prompt (8 rows of 21 characters).
  if (!oledOk) return;
  Sample x = sensorsRead();
  String faults = sensorFaults(x);
  bool warm = sensorsWarm();
  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  if (faults.length()) oled.println("NOT READY: fix");
  else oled.printf("KHEEMAO  %d/%d free\n", freeSlots(), SLOT_COUNT);
  oled.setTextSize(faults.length() ? 1 : 2);
  if (faults.length()) oled.println(faults + "\n");
  else oled.println(warm ? "Tap card" : "Warming");
  oled.setTextSize(1);
  oled.printf("MQ3 %.2fV bac %.2f\n", x.mq3_ao_v, x.mq3_bac);
  oled.printf("MQ135 air %.2fV\n", x.mq135_ao_v);
  if (isnan(x.temp_c)) oled.println("DHT11 no data");
  else oled.printf("T %.1fC  RH %.0f%%\n", x.temp_c, x.rh_pct);
  oled.printf("mic %.2f  key %s\n", x.mic_rms, sensorsPresence() ? "in" : "none");
#ifdef USE_REMOTE_NODE
  if (!sensorsNodeOnline()) net = "NODE OFFLINE";
#endif
  oled.print(warm || !sensorsNodeOnline() ? net : "MQ-3 warming up");
  oled.display();
}

String fmtEta(float bac) {
  int min = (int)ceilf((bac - LIMIT_BAC) / ELIMINATION * 60);
  if (min < 60) return String(min) + " min";
  char buf[16];
  snprintf(buf, sizeof(buf), "%d h %02d m", min / 60, min % 60);
  return buf;
}

void showResult(uint32_t ms) {
  state = ST_RESULT;
  stateUntil = millis() + ms;
}

// ---------- Slots (NVS) ----------
void loadSlots() {
  store.begin("kheemao", false);
  for (int s = 1; s <= SLOT_COUNT; s++) slotTag[s] = store.getString(("s" + String(s)).c_str(), "");
  collectLabel = store.getString("label", "");  // label mode survives a reset mid-collection
  if (collectLabel.length()) Serial.printf("label mode: %s (restored)\n", collectLabel.c_str());
}
void saveSlot(int s, const String& tag) {
  slotTag[s] = tag;
  store.putString(("s" + String(s)).c_str(), tag);
}
int slotOf(const String& tag) {
  for (int s = 1; s <= SLOT_COUNT; s++)
    if (slotTag[s] == tag) return s;
  return 0;
}

// ---------- RFID ----------
bool rfidAlive() {
  byte v = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  return !(v == 0x00 || v == 0xFF);
}

// Returns the UID of a newly tapped card, or "" if none. Ignores the same card for 2 s.
String readCard() {
  static uint32_t lastCheck = 0;
  if (millis() - lastCheck > 2000) {
    lastCheck = millis();
    if (!rfidAlive()) {
      Serial.println("RFID RC522 เซนเซอไม่ติด");
      rfid.PCD_Init();
      return "";
    }
  }
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) return "";
  char uid[24] = "";
  int pos = 0;
  for (byte i = 0; i < rfid.uid.size && pos < (int)sizeof(uid) - 4; i++) {
    pos += snprintf(uid + pos, sizeof(uid) - pos, "%02X%s", rfid.uid.uidByte[i], i < rfid.uid.size - 1 ? ":" : "");
  }
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();

  static String lastUid;
  static uint32_t lastSeen = 0;
  bool repeat = lastUid == uid && millis() - lastSeen < 2000;
  lastSeen = millis();
  lastUid = uid;
  return repeat ? "" : String(uid);
}

// ---------- Flows ----------
// A card still on the reader when the latch closes after a collect would otherwise be read as
// a new deposit straight away.
static String lastCollectedTag;
static uint32_t lastCollectedMs = 0;

void openLatch(int slot, State st) {
#if USE_SERVO
  latch.write(SERVO_OPEN_DEG);
#endif
  activeSlot = slot;
  state = st;
  stateUntil = millis() + LATCH_OPEN_MS;
}

void deposit(const String& tag) {
  int slot = 0;
  for (int s = 1; s <= SLOT_COUNT && !slot; s++)
    if (slotTag[s].isEmpty()) slot = s;
  if (!slot) {
    screen("LOCKER FULL", "No slot", "All " + String(SLOT_COUNT) + " slots hold keys");
    return showResult(3000);
  }
  saveSlot(slot, tag);
  Serial.printf("check-in %s -> slot %d\n", tag.c_str(), slot);
  cloudCheckIn(tag, slot, millis());
  cloudDiscord("Key deposited: tag `" + tag + "` -> slot " + slot);
  screen("KEY DEPOSIT", "Slot " + String(slot), "Put your key in now", "Latch closes in 10 s");
  openLatch(slot, ST_DEPOSIT);
}

// The 11 model inputs, computed exactly like features() in tools/train_breath.py.
static void breathFeatures(const Sample* s, int n, float* f) {
  float micSum = 0, micMax = 0, micSq = 0, rh0 = NAN, rhMax = NAN, t0 = NAN, tMax = NAN;
  float mqMax = 0, mqMin = 1e9, base = 0;
  int air = 0, onset = n, run = 0, longest = 0, bursts = 0;
  bool prev = false;
  for (int i = 0; i < n; i++) {
    float m = s[i].mic_rms;
    bool on = m >= MIC_BLOW_LEVEL;
    micSum += m;
    micSq += m * m;
    micMax = max(micMax, m);
    air += on;
    if (on && onset == n) onset = i;
    run = on ? run + 1 : 0;
    longest = max(longest, run);
    bursts += on && !prev;
    prev = on;
    if (!isnan(s[i].rh_pct)) {
      if (isnan(rh0)) rh0 = s[i].rh_pct;
      rhMax = isnan(rhMax) ? s[i].rh_pct : max(rhMax, s[i].rh_pct);
    }
    if (!isnan(s[i].temp_c)) {
      if (isnan(t0)) t0 = s[i].temp_c;
      tMax = isnan(tMax) ? s[i].temp_c : max(tMax, s[i].temp_c);
    }
    mqMax = max(mqMax, (float)s[i].mq3_raw);
    mqMin = min(mqMin, (float)s[i].mq3_raw);
    if (i < 5) base += s[i].mq3_raw / 5.0f;
  }
  float mean = micSum / n;
  f[0] = air;
  f[1] = mean;
  f[2] = micMax;
  f[3] = isnan(rh0) ? 0 : rhMax - rh0;
  f[4] = isnan(t0) ? 0 : tMax - t0;
  f[5] = mqMax - base;
  f[6] = base - mqMin;
  f[7] = onset;
  f[8] = longest;
  f[9] = bursts;
  f[10] = sqrtf(max(0.0f, micSq / n - mean * mean));  // population std, like statistics.pstdev
}

// Blocking ~6 s: the blow window is timing-critical, so no cloud work runs during it.
void blowTest(const String& tag, int slot) {
  // Tap = ready: blowing starts at once.
  if (!sensorsNodeOnline()) {
    screen("NODE OFFLINE", "No sensor", "Breath node not heard", "Check its power bank");
    return showResult(4000);
  }
  const char* label = collectLabel.isEmpty() ? nullptr : collectLabel.c_str();
  if (label && !sensorsWarm()) {
    int left = (MQ3_WARMUP_MS - millis()) / 1000;
    screen("PLEASE WAIT", "Warming", "MQ-3 heating up", "Try again in " + String(left) + " s");
    return showResult(3000);
  }
  const int n = label ? LABEL_SAMPLES : BLOW_SAMPLES;
  static Sample samples[max(BLOW_SAMPLES, LABEL_SAMPLES)];
  static bool blowing[max(BLOW_SAMPLES, LABEL_SAMPLES)];
  sensorsBlowStart();
  uint32_t started = millis();
  int airSamples = 0, missing = 0;
  for (int i = 0; i < n; i++) {
    missing += !sensorsBlowNext(&samples[i]);
    blowing[i] = samples[i].mic_rms >= MIC_BLOW_LEVEL;
    airSamples += blowing[i];
    if (i % 5 == 0 && label) {
      const Sample& x = samples[i];
      char l1[24], l2[24], l3[24];
      snprintf(l1, sizeof(l1), "MQ3 %.2fV bac %.2f", x.mq3_ao_v, x.mq3_bac);
      snprintf(l2, sizeof(l2), "RH %.0f%% T %.1fC", x.rh_pct, x.temp_c);
      snprintf(l3, sizeof(l3), "mic %.2f air %d", x.mic_rms, airSamples);
      screen("REC " + collectLabel, String((n - i) / 10.0f, 1) + " s", l1, String(l2) + "\n" + l3);
    } else if (i % 5 == 0) {
      screen("BLOW NOW", String((n - i) / 10.0f, 1) + " s", "Blow steadily", "into the port");
    }
  }
  uint32_t ended = millis();

  // On-device AI (decision tree from tools/train_breath.py): was this a real breath?
  float feat[BREATH_MODEL_FEATURES];
  breathFeatures(samples, min(n, BREATH_MODEL_WINDOW), feat);
  float pValid = breathModelPredict(feat);
  // More than 5 of 60 samples lost on the radio link: don't judge a damaged window.
  bool linkOk = missing <= 5;
#if AI_DECIDES
  bool measured = linkOk && pValid > 0.5f;
#else
  // Earlier rule (before the AI): enough mic activity and a humidity rise.
  bool humidOk = isnan(samples[0].rh_pct) || feat[3] >= MIN_RH_RISE;
  bool measured = linkOk && airSamples >= MIN_BLOW_SAMPLES && humidOk;
#endif
  float bac = 0;
  for (int i = 0; i < n; i++) bac = max(bac, samples[i].mq3_bac);
  bac = roundf(bac * 1000) / 1000;
  const char* decision = !measured ? "retry" : bac <= LIMIT_BAC ? "release" : "hold";

  Serial.printf("blow %s slot %d: air=%d mic_std=%.2f rh rise=%.0f, AI P(valid)=%.2f, bac=%.3f, lost %d -> %s\n",
                tag.c_str(), slot, airSamples, feat[10], feat[3], pValid, bac, missing, decision);
  cloudBlow({tag, slot, started, ended, samples, blowing, n, measured, bac, decision, label, pValid});

  if (label) {
    static int collected = 0;
    collected++;
    Serial.printf("label %s: sample %d saved\n", label, collected);
    screen("SAVED", collectLabel, "Sample " + String(collected), "Tap for next blow");
    return showResult(3000);
  }

  char bacStr[16];
  snprintf(bacStr, sizeof(bacStr), "%.2f", bac);
  if (!linkOk) {
    screen("LINK LOST", "Try again", String(missing) + " samples lost", "Key stays locked");
    return showResult(4000);
  }
  if (!measured) {
    cloudDiscord("Blow rejected: tag `" + tag + "` slot " + slot + ", no real breath detected (AI P=" +
                 String(pValid, 2) + "). Key stays locked.");
    screen("NOT A BREATH", "Try again", "Blow steadily 6 s", "Key stays locked");
    return showResult(4000);
  }
  if (strcmp(decision, "hold") == 0) {
    cloudDiscord("Over limit: tag `" + tag + "` slot " + slot + ", " + bacStr + " per mille (estimate). Clear in about " +
                 fmtEta(bac) + ".");
    screen("OVER LIMIT", String(bacStr) + " pm", "Key stays locked", "Clear in ~" + fmtEta(bac));
    return showResult(5000);
  }
  cloudDiscord("Clear: tag `" + tag + "` slot " + slot + ", " + bacStr + " per mille (estimate). Latch open.");
  screen("CLEAR", String(bacStr) + " pm", "Take your key", "Latch closes in 10 s");
  openLatch(slot, ST_RELEASE);
}

void closeLatch() {
#if USE_SERVO
  latch.write(SERVO_LOCK_DEG);
#endif
  // KY-032 watches the key slot. Recorded and reported only: it can false-trigger from IR
  // reflections, so it never blocks the latch.
  bool keyIn = sensorsPresence();
  if (state == ST_DEPOSIT && !keyIn) {
    Serial.printf("slot %d: no key detected after deposit\n", activeSlot);
    cloudDiscord("Warning: no key detected in slot " + String(activeSlot) + " after deposit.");
  }
  if (state == ST_RELEASE && keyIn) {
    Serial.printf("slot %d: key still detected after release\n", activeSlot);
    cloudDiscord("Warning: key still detected in slot " + String(activeSlot) + " after release.");
  }
  if (state == ST_RELEASE) {
    String tag = slotTag[activeSlot];
    Serial.printf("collected %s from slot %d\n", tag.c_str(), activeSlot);
    cloudCollect(tag, activeSlot, millis());
    lastCollectedTag = tag;
    lastCollectedMs = millis();
    cloudDiscord("Key collected: tag `" + tag + "` from slot " + activeSlot);
    saveSlot(activeSlot, "");
  }
  cloudKeyPresent(activeSlot, keyIn, millis());
  state = ST_IDLE;
}

// ---------- Main ----------
void setup() {
  Serial.begin(115200);
  delay(300);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setTimeOut(50);  // a stuck device must not hang the whole loop
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);
  else Serial.println("OLED เซนเซอไม่ติด");

  SPI.begin(PIN_RFID_SCK, PIN_RFID_MISO, PIN_RFID_MOSI, PIN_RFID_SS);
  rfid.PCD_Init();
  if (!rfidAlive()) Serial.println("RFID RC522 เซนเซอไม่ติด");

#if USE_SERVO
  latch.setPeriodHertz(50);
  latch.attach(PIN_SERVO, 500, 2400);
  latch.write(SERVO_LOCK_DEG);
#endif

  sensorsBegin();
  loadSlots();
  for (int s = 1; s <= SLOT_COUNT; s++)
    if (slotTag[s].length()) Serial.printf("slot %d holds %s (restored)\n", s, slotTag[s].c_str());

  cloudBegin();
#ifdef USE_REMOTE_NODE
  linkBegin();  // after WiFi is up: ESP-NOW runs on the WiFi connection's channel
#endif
  Serial.println("KheeMao Box ready");
}

void loop() {
  sensorsUpdate(state == ST_IDLE);
  cloudLoop(true);
#ifdef USE_REMOTE_NODE
  linkLoop();
#endif

  if ((state == ST_DEPOSIT || state == ST_RELEASE) && (int32_t)(millis() - stateUntil) >= 0) closeLatch();
  if (state == ST_RESULT && (int32_t)(millis() - stateUntil) >= 0) state = ST_IDLE;
  if (state != ST_IDLE) return;

  static bool mqReadyShown = false;
  if (!mqReadyShown && sensorsWarm()) {
    mqReadyShown = true;
    Serial.println("MQ-3 ready (warmed up)");
  }

  static bool dhtWarned = false;
  if (!dhtWarned && millis() > 10000 && !sensorsHumidityOk()) {
    dhtWarned = true;
    Serial.println("DHT11 เซนเซอไม่ติด");
  }

  // Every 2 s while idle: if the OLED I2C bus is stuck, free it and re-init the OLED,
  // instead of needing a USB unplug.
  static uint32_t lastI2cCheck = 0;
  if (millis() - lastI2cCheck > 2000) {
    lastI2cCheck = millis();
    if (!i2cPresent(Wire, OLED_ADDR)) {
      i2cRecoverBus(Wire, PIN_I2C_SDA, PIN_I2C_SCL);
      oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR, true, false);  // Wire already started
      if (oledOk) oled.setTextColor(SSD1306_WHITE);
      Serial.printf("OLED bus recovered: %s\n", oledOk ? "ok" : "missing");
    }
  }

  static uint32_t lastIdleDraw = 0;
  if (millis() - lastIdleDraw > 1000) {
    lastIdleDraw = millis();
    showIdle();
  }

  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    if (cmd.startsWith("label ")) {
      collectLabel = cmd.substring(6);
      collectLabel.trim();
      if (collectLabel == "off") collectLabel = "";
      store.putString("label", collectLabel);
      Serial.printf("label mode: %s\n", collectLabel.isEmpty() ? "off" : collectLabel.c_str());
    }
  }

  String tag = readCard();
  if (tag.isEmpty()) return;
  if (tag == lastCollectedTag && millis() - lastCollectedMs < CARD_COOLDOWN_MS) {
    Serial.printf("card %s ignored: just collected\n", tag.c_str());
    return;
  }
  // Only work when every checkable sensor answers and the MQ-3 is warm.
  String faults = sensorFaults(sensorsRead());
  if (faults.length()) {
    Serial.printf("card refused, sensors not working: %s\n", faults.c_str());
    screen("NOT READY", "Sensors", "Not working:", faults);
    return showResult(3000);
  }
  if (!sensorsWarm()) {
    screen("PLEASE WAIT", "Warming", "MQ-3 heating up", "about 2 min after power-on");
    return showResult(3000);
  }
  if (!collectLabel.isEmpty()) return blowTest(tag, 0);
  int slot = slotOf(tag);
  if (slot) blowTest(tag, slot);
  else deposit(tag);
}
