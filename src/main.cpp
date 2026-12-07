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

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);
Servo latch;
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

void showIdle() {
  String net = !cloudEnabled() ? "offline" : cloudOnline() ? "online" : "connecting";
  if (cloudPending()) net += " (" + String(cloudPending()) + " queued)";
  screen("KHEEMAO BOX", "Tap card", String(freeSlots()) + "/" + SLOT_COUNT + " slots free",
         sensorsWarm() ? net : "MQ-3 warming up");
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
void openLatch(int slot, State st) {
  latch.write(SERVO_OPEN_DEG);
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

// Blocking ~6 s: the blow window is timing-critical, so no cloud work runs during it.
void blowTest(const String& tag, int slot) {
  String title = "SLOT " + String(slot);
  if (!sensorsWarm()) {
    int left = (MQ3_WARMUP_MS - millis()) / 1000;
    screen("PLEASE WAIT", "Warming", "Alcohol sensor heating", "Try again in " + String(left) + " s");
    return showResult(3000);
  }

  screen(title, "Step up", "Stand at the breath port");
  uint32_t deadline = millis() + PRESENCE_WAIT_MS;
  while (!sensorsPresence() && millis() < deadline) {
    sensorsUpdate(false);
    delay(20);
  }
  if (!sensorsPresence()) {
    screen("TIMED OUT", "Tap again", "Nobody at the port");
    return showResult(3000);
  }

  static Sample samples[BLOW_SAMPLES];
  static bool blowing[BLOW_SAMPLES];
  Sample pre = sensorsRead();  // baseline humidity; also clears old mic edges
  uint32_t started = millis();
  int airSamples = 0;
  float rhMax = pre.rh_pct;
  for (int i = 0; i < BLOW_SAMPLES; i++) {
    uint32_t t = millis();
    samples[i] = sensorsRead();
    blowing[i] = samples[i].mic_rms >= MIC_BLOW_LEVEL;
    airSamples += blowing[i];
    if (!isnan(samples[i].rh_pct)) rhMax = isnan(rhMax) ? samples[i].rh_pct : max(rhMax, samples[i].rh_pct);
    if (i % 5 == 0) screen("BLOW NOW", String((BLOW_SAMPLES - i) / 10.0f, 1) + " s", "Blow steadily", "into the port");
    while (millis() - t < SAMPLE_PERIOD_MS) delay(1);
  }
  uint32_t ended = millis();

  float rhRise = (isnan(pre.rh_pct) || isnan(rhMax)) ? NAN : rhMax - pre.rh_pct;
  bool humidOk = isnan(rhRise) || rhRise >= MIN_RH_RISE;  // SHT31 missing: rely on the mic
  bool measured = airSamples >= MIN_BLOW_SAMPLES && humidOk;
  float bac = 0;
  for (int i = 0; i < BLOW_SAMPLES; i++) bac = max(bac, samples[i].mq3_bac);
  bac = roundf(bac * 1000) / 1000;
  const char* decision = !measured ? "retry" : bac <= LIMIT_BAC ? "release" : "hold";

  Serial.printf("blow %s slot %d: air=%d samples, rh rise=%.1f, bac=%.3f -> %s\n", tag.c_str(), slot, airSamples,
                rhRise, bac, decision);
  cloudBlow({tag, slot, started, ended, samples, blowing, BLOW_SAMPLES, measured, bac, decision});

  char bacStr[16];
  snprintf(bacStr, sizeof(bacStr), "%.2f", bac);
  if (!measured) {
    cloudDiscord("Blow rejected: tag `" + tag + "` slot " + slot + ", no breath detected. Key stays locked.");
    screen("NO BREATH", "Try again", "Blow harder for 4 s", "Key stays locked");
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
  latch.write(SERVO_LOCK_DEG);
  if (state == ST_RELEASE) {
    String tag = slotTag[activeSlot];
    Serial.printf("collected %s from slot %d\n", tag.c_str(), activeSlot);
    cloudCollect(tag, activeSlot, millis());
    cloudDiscord("Key collected: tag `" + tag + "` from slot " + activeSlot);
    saveSlot(activeSlot, "");
  }
  state = ST_IDLE;
}

// ---------- Main ----------
void setup() {
  Serial.begin(115200);
  delay(300);
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  oledOk = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (oledOk) oled.setTextColor(SSD1306_WHITE);
  else Serial.println("OLED เซนเซอไม่ติด");

  SPI.begin(PIN_RFID_SCK, PIN_RFID_MISO, PIN_RFID_MOSI, PIN_RFID_SS);
  rfid.PCD_Init();
  if (!rfidAlive()) Serial.println("RFID RC522 เซนเซอไม่ติด");

  latch.setPeriodHertz(50);
  latch.attach(PIN_SERVO, 500, 2400);
  latch.write(SERVO_LOCK_DEG);

  sensorsBegin();
  if (!sensorsShtOk()) Serial.println("SHT31 เซนเซอไม่ติด");
  loadSlots();
  for (int s = 1; s <= SLOT_COUNT; s++)
    if (slotTag[s].length()) Serial.printf("slot %d holds %s (restored)\n", s, slotTag[s].c_str());

  cloudBegin();
  Serial.println("KheeMao Box ready");
}

void loop() {
  sensorsUpdate(state == ST_IDLE);
  cloudLoop(true);

  if ((state == ST_DEPOSIT || state == ST_RELEASE) && (int32_t)(millis() - stateUntil) >= 0) closeLatch();
  if (state == ST_RESULT && (int32_t)(millis() - stateUntil) >= 0) state = ST_IDLE;
  if (state != ST_IDLE) return;

  static uint32_t lastIdleDraw = 0;
  if (millis() - lastIdleDraw > 1000) {
    lastIdleDraw = millis();
    showIdle();
  }

  String tag = readCard();
  if (tag.isEmpty()) return;
  int slot = slotOf(tag);
  if (slot) blowTest(tag, slot);
  else deposit(tag);
}
