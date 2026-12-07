# KheeMao Box firmware: progress and handoff (2026-12-07)

One ESP32 is both the **gateway** and the **breath port**. It writes straight to the
team's Firestore (project `embedded-285da`), so the dashboard at
https://embedded-285da.web.app shows real data. The bridge (`npm run mqtt`) is not
needed. The document shapes copy `bridge/bridge.js` and `dashboard/src/data/contract.md`
in the kheemao-box repo.

Wiring: see [WIRING.md](WIRING.md).

## Status at a glance

| Area | State |
|---|---|
| All sensors individually | ✅ tested on hardware (see below) |
| Locker firmware (`src/main.cpp`) | ✅ builds and boots; ⚠️ deposit/blow flow **not tested on hardware yet** (RFID issue below) |
| Firestore writes (`src/cloud.cpp`) | ✅ builds; ❌ **not tested**: needs device account, rules, WiFi |
| Discord webhook | ✅ builds; ❌ **not tested**: needs webhook URL |
| AI blow classifier | ⏸ skipped on purpose (no data/direction yet) |

## Hardware test results (2026-12-07)

| Part | Result |
|---|---|
| OLED 0.96" SSD1306 (0x3C) | works. The display is an OLED, not the 16x2 LCD in the original plan |
| SHT31 (0x44) | works, ~24–26 °C, 49–57 % |
| RC522 RFID | worked earlier (read card `6B:C5:FF:D7`, wrote/read block 4). ⚠️ **after the last rewire the new firmware reports "RC522 not found"**. Check the 7 wires first |
| MG90S servo | works (needed GND shared with the ESP32) |
| KY-032 (D15) | works after knob tuning. Only *pulses* when it sees something. False triggers inside the box from IR reflections |
| KY-037 (D5) | works after knob tuning (multi-turn knob) |
| MQ-3 (AO → divider → D34) | works. Clean air ≈ **0.39 V on AO (raw ~145)**; sanitizer swab peaked at **3.72 V (raw 2898)**. Takes 2–3 min to warm up and several minutes to recover after strong alcohol |

## What the firmware does

```
IDLE ("Tap card")
├─ unknown card, free slot  → DEPOSIT: slot 1–4 saved in NVS, latch open 10 s
│                              Firestore guests/<tag>, slots/<n>; Discord message
├─ unknown card, no slot    → "Locker full"
└─ known card               → BLOW TEST
     wait ≤15 s for KY-032 (someone at the port)
     6 s at 10 Hz: MQ-3, SHT31, KY-037
     real blow = ≥1 s of KY-037 activity AND ≥2 %RH humidity rise
     no blow → "retry";  bac ≤ 0.2 ‰ → "release";  else "hold" + ETA
     Firestore blows/<id> (+ samples[]), guests/<tag>.bac; Discord message
     release → latch open 10 s → guests.collected_at, slot cleared
Background: nodes/node-01 heartbeat every 5 s, metrics/gateway at boot
```
- The board refuses blows for the first 2 min after power-on (MQ-3 warm-up).
- Events are queued with their time and sent when WiFi + NTP + Firebase login are ready, so the locker works offline.
- BAC is an **estimate**: Rs/R0 from the AO voltage against a clean-air baseline that tracks itself while idle, then the MQ-3 datasheet curve, then ×2.1 (breath to blood). It is not calibrated against a reference breathalyzer.
- Blows are sent with `verdict: "unclassified"` and empty `class_probs`, because there is no AI. `metrics/gateway.ai_accuracy` is cleared.
- All tunable numbers are in `include/config.h`: pins, limit 0.2 ‰, 0.15 ‰/h, latch 10 s, blow thresholds, MQ-3 constants.

## To do next (in order)

1. **Fix the RC522 not answering.** Check SDA→D27, SCK→D18, MOSI→D23, MISO→D19, RST→D4, 3.3 V, GND. If the wiring is fine, flash a plain RFID test to rule out the firmware.
2. **Firebase setup** (console, project embedded-285da):
   - Authentication → enable Email/Password, then add a device user (e.g. `gateway@kheemao.local`).
   - Firestore rules: allow writes from that email only, to `nodes, guests, blows, slots, metrics`. Also update `firestore.rules` in the kheemao-box repo, or the next deploy undoes it.
3. **Fill `include/secrets.h`** (copy from `include/secrets.example.h`, never commit): WiFi (2.4 GHz), Firebase email and password, Discord webhook URL. The API key and project id are already in the local copy.
4. **Dashboard fix (kheemao-box repo):** add `{ id: 'unclassified', label: 'Breath (AI not active)', valid: true }` to `CLASSES` in `dashboard/src/data/model.js`. `BlowPanel.jsx` crashes on an unknown verdict.
5. **Test on hardware:** deposit → blow (clean) → release → collected, then an over-limit blow with a sanitizer swab, checking the OLED, Firestore and the dashboard each time.
6. **Tune** the blow thresholds in `config.h` (`MIC_BLOW_LEVEL`, `MIN_BLOW_SAMPLES`, `MIN_RH_RISE`) with real blows. They haven't been tried yet.
7. Later: AI classifier (`verdict`/`class_probs`), and calibrating the MQ-3 against a reference.

## Build and run

PlatformIO is at `~/.platformio/penv/bin/pio` (not on PATH).

| Command | What |
|---|---|
| `pio run -t upload` | main KheeMao firmware |
| `pio run -e mq3 -t upload` | MQ-3 live value test (OLED + serial) |
| `pio run -e ky032 -t upload` | KY-032 detection test |
| `pio run -e ky037 -t upload` | KY-037 sound test |
| `pio device monitor` | serial at 115200 |

## Known issues

- **USB link is flaky through the hub:** disconnects, garbled serial bursts, and an occasional failed upload. Plug straight into the laptop. `upload_speed = 115200` is set because the default speed failed.
- **KY-032 false triggers in the box:** clear acrylic or a recessed sensor reflects IR. Use an open hole, mount the sensor flush, and put black tape around the emitter.
- GPIO 2/5/15 are strapping pins. If the board won't boot or flash, unplug the sensors on them and reset.
