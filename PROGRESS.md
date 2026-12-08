# KheeMao Box: progress and handoff (2026-12-08, evening)

Full description: [README.md](README.md). Wiring: [WIRING.md](WIRING.md). Scoring checklist: `TODO.md` (local only).

## Demo setup now: one board

- **Main board** (OLED, `b8:bb:11:5a:b6:c4`) runs `pio run -e esp32dev` with every sensor:
  MQ-3 D34, MQ-135 D35, DHT11 D25, **KY-037 DO D32** (AO on D5, unused), KY-032 D33, RC522, OLED,
  servo D13 (off, `USE_SERVO 0`). Boots fine, DHT11 28.0 °C / 37 %, Firebase signed in.
- Board 2 (`b0:3f:d3:5b:bf:38`) is a 5 V source only (heaters, servo); GND shared.
- Why: on the node the KY-037 read 0 during every blow and the MQ-3 sat at 4.72 V (clipped),
  so every blow came out "try again". The ESP-NOW link itself was fine (100 %, 4–5 ms).
- Still to confirm: mic reacts when blowing (OLED "mic"), MQ-3 0.2–0.4 V when warm, a full
  tap → blow → CLEAR run, servo open/close, KY-032 `key in`.

## Two-board build (kept, not in use)

| Area | State |
|---|---|
| Two boards over ESP-NOW | ✅ node (MQ-3, KY-037) → gateway at 10 Hz; 500/500 packets, 4–5 ms |
| DHT11 | ✅ moved to the gateway D25 (stopped reading on the node); reads 24.1 °C, 37 % |
| Gateway firmware (`pio run -e gateway`) | ✅ boots, WiFi + Firebase sign-in, hears the node, OLED shows live values |
| Node firmware (`pio run -e node`) | ✅ on board 2 (MAC `b0:3f:d3:5b:bf:38`), no brownouts, finds the hotspot channel |
| On-device AI | ✅ decision tree decides "real breath or not" on every blow; C features match Python exactly |
| "All sensors working" gate | ✅ a card is refused, with the failing sensor named on the OLED, unless node, MQ-3, DHT11, MQ-135 and RC522 all answer and the MQ-3 is warm |
| Node stability | ⚠️ dropped off several times around 06:35–06:49 (power: MQ-135 read 0.21 V at the same time); steady since, 100 % delivered. Watch the power bank |
| MQ-135 | ✅ gateway D35; per sample in `blows`, every 5 s in `metrics/gateway` |
| KY-032 key check | ✅ code: `slots/<n>.key_present` when the latch closes; ⚠️ sensor still has to be aimed at the key and checked |
| Servo latch | ❌ removed for the demo (`USE_SERVO 0`); did not move on D26; now wired to D13. Requirement M2 (≥1 actuator) is not met without it |
| Dashboard (`kheemao-box`) | ✅ deployed 2026-12-08 to https://embeded-lost-pc.web.app: AI verdict + confidence, AI accuracy, MQ-135 |
| Single-board fallback | ✅ `pio run -e esp32dev` still builds (all sensors on one board) |
| Git | ❌ nothing since commit 082c955 is committed |

## Next steps

1. Run the whole flow on the split: tap (deposit) → tap → blow → CLEAR/OVER LIMIT/NOT A BREATH,
   check Firestore (`guests`, `slots`, `blows`, `nodes/node-01`, `metrics/gateway`) and Discord.
2. Aim KY-032 at the key in the slot; check `key_present` after a deposit and after a release.
3. Watch the servo open at 90° and close at 0° after 10 s.
4. Failure tests for the report: node power off (→ `NODE OFFLINE`), hotspot off, a sensor unplugged
   (→ `NOT READY` naming it).
5. Commit (each member their part; never `include/secrets.h`). The dashboard is already deployed.

## Gotchas

- Check the MAC in every upload log: `/dev/ttyUSB0`/`ttyUSB1` swap between the boards.
  Gateway `b8:bb:11:5a:b6:c4`, node `b0:3f:d3:5b:bf:38`.
- The hotspot must be on: the gateway's WiFi sets the radio channel the node has to find.
- The old ESP32 `28:56:2f:49:ce:2c` browns out when its radio starts. Don't use it as the node.
- MQ-3 warm-up is counted on the node: 2 min after the node powers up, cards get "PLEASE WAIT".
- Only one program may hold a serial port; a leftover logger makes uploads fail.
