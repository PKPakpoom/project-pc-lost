# KheeMao Box wiring (single board + power board)

Pins as of 2026-12-08 (night). **One ESP32 runs everything** (firmware `pio run -e esp32dev`).
The second ESP32 is only a 5 V source again.

Changes since 2026-12-07:
- The SHT31 is gone (it locked the I2C bus). A **DHT11** replaced it, on **D25**.
- KY-037 DO on **D32** (as wired). Its AO is on **D5**, unused by the firmware (see the KY-037 row).
- Servo: a new **MG90S (180°)** on **D13** (D26 tried too; the MG996R tried before is 360° continuous and could
  not hold the latch).
- **MQ-135** (room-air reference) added on **D35**. **KY-032** now watches the **key slot**.
- The two-board split (node over ESP-NOW) was tried and dropped for the demo: on the node the
  mic read 0 and the MQ-3 was clipped at 4.72 V. The code is kept (`pio run -e gateway` /
  `-e node`, see [The two-board build](#the-two-board-build-not-in-use)).

## The two boards

| Board | MAC | Firmware | Job | Powered by |
|---|---|---|---|---|
| **Main** (board 1, has the OLED) | `b8:bb:11:5a:b6:c4` | `esp32dev` | every sensor, RFID, OLED, servo, AI, WiFi → Firebase + Discord | laptop USB |
| **Power board** (board 2) | `b0:3f:d3:5b:bf:38` | doesn't matter | **power only**: its VIN feeds the MQ-3, MQ-135 and servo | power bank |

- **One GND wire joins the two boards.** Without it the servo won't move and the gas-sensor
  readings are wrong.
- Before every upload, check the MAC in the upload log: the USB ports swap numbers.
- An older ESP32 (`28:56:2f:49:ce:2c`) browns out when its radio starts; not used.

```
 POWER BOARD (board 2)                       MAIN BOARD (board 1, OLED)
 ┌──────────────────────┐                   ┌───────────────────────────────────────┐
 │ VIN ─► MQ-3 VCC      │                   │ D34 ◄─ divider ◄─ MQ-3 AO             │
 │ VIN ─► MQ-135 VCC    │                   │ D35 ◄─ divider ◄─ MQ-135 AO           │
 │                      │                   │ D25 ◄─ DHT11 OUT                      │
 │                      │                   │ D32 ◄─ KY-037 DO   (AO on D5, unused) │
 │                      │                   │ D33 ◄─ KY-032 OUT (aimed at the key)  │
 │                      │                   │ D13 ─► servo signal (orange)          │
 │                      │                   │ D21/D22 ◄─ OLED   D27,18,23,19,4 ◄─ RC522
 │                      │                   │ 3V3 ─► OLED, RC522, DHT11, KY-032, KY-037
 │ GND ─────────────────┼───── GND ─────────┤ GND                                   │
 └──────────────────────┘                   └───────────────────────────────────────┘
```

## Where each pin is on the main board

Board seen from the top with the USB port at the **bottom**. Labels as printed on a DOIT
ESP32 DevKit V1; check them against your board's silkscreen.

```
                   ┌─────────────────┐
              EN ──┤                 ├── D23  ◄ RC522 MOSI
              VP ──┤                 ├── D22  ◄ I2C SCL  (OLED)
              VN ──┤                 ├── TX0
  MQ-3 AO ►  D34 ──┤                 ├── RX0
MQ-135 AO ►  D35 ──┤                 ├── D21  ◄ I2C SDA  (OLED)
   KY-037 ►  D32 ──┤      ESP32      ├── D19  ◄ RC522 MISO
   KY-032 ►  D33 ──┤                 ├── D18  ◄ RC522 SCK
    DHT11 ►  D25 ──┤                 ├── D5   ◄ KY-037 AO (unused)
             D26 ──┤                 ├── TX2
RC522 SDA ►  D27 ──┤                 ├── RX2
             D14 ──┤                 ├── D4   ◄ RC522 RST
             D12 ──┤                 ├── D2
    Servo ►  D13 ──┤                 ├── D15
power brd ◄  GND ──┤                 ├── GND
             VIN ──┤                 ├── 3V3  ◄ OLED, RC522, DHT11, KY-032, KY-037
                   └──────[USB]──────┘
```
Free: D26, D14, D16 (RX2), D17 (TX2). **D34–D39 are input only**: they can read a sensor but
can never drive a servo.

## Connections

| Part | Part pin | Board | Pin | Notes |
|---|---|---|---|---|
| **OLED 0.96" SSD1306** | VCC / GND | main | 3V3 / GND | I2C 0x3C, the only device on the bus |
| | SDA / SCL | main | D21 / D22 | firmware frees the bus by itself if it gets stuck |
| **RC522 RFID** | 3.3V / GND | main | 3V3 / GND | **3.3 V only** |
| | SDA (SS) / SCK / MOSI / MISO / RST | main | D27 / D18 / D23 / D19 / D4 | IRQ not connected |
| **DHT11** (3-pin module) | + / − | main | 3V3 / GND | module has its own pull-up; check the printed pin order |
| | OUT | main | D25 | DHTesp library |
| **KY-037 sound** | + / G | main | 3V3 / GND | use the **DO** pin, not AO |
| | DO | main | **D32** | tune the knob: LED off when quiet, flashes when you blow |
| | AO | main | D5 | not read by the firmware. D5 is a strapping pin: better left unconnected |
| **KY-032 obstacle** | + / GND | main | 3V3 / GND | never 5 V (its OUT follows its supply) |
| | OUT | main | D33 | aimed at the key in its slot; internal pull-up on |
| **MQ-3 alcohol** | VCC / GND | power board | VIN / GND | 5 V heater (~150 mA) |
| | AO | main | **D34 through a divider** | |
| **MQ-135 air quality** | VCC / GND | power board | VIN / GND | 5 V heater (~150 mA) |
| | AO | main | **D35 through a divider** | |
| **MG90S servo** (180°) | red / brown | power board | VIN / GND | the latch (`USE_SERVO 1`) |
| | orange (signal) | main | **D13** | |
| *(boards)* | GND | both | GND ↔ GND | **required** |

## MQ-3 and MQ-135 voltage dividers (required, one each)

The modules run on 5 V, so AO can go above 3.3 V. An ESP32 pin takes at most 3.3 V.

```
MQ-3 AO ──[10 kΩ]──┬── D34          MQ-135 AO ──[10 kΩ]──┬── D35
                   │                                     │
                [10 kΩ]                               [10 kΩ]
                   │                                     │
                [10 kΩ]                               [10 kΩ]
                   │                                     │
                  GND                                   GND
```
The pin sees 2/3 of AO; the firmware multiplies by 1.5. Never wire AO straight to a pin.

**Expected readings** (OLED idle screen):
- MQ-3 clean air ≈ 0.2–0.4 V once warm (2 min). A sanitizer swab peaked at 3.72 V.
- **4.5 V or more means the reading is clipped**: the divider's GND leg is loose, or AO goes
  straight to the pin. The box then shows `NOT READY: MQ3` and refuses cards. Fix it fast: the
  pin may be seeing close to 5 V.

## Power notes

- The power board's VIN feeds both heaters (~300 mA) and the servo (MG90S up to ~0.7 A stalled).
  A DevKit's USB → VIN path has a small diode/fuse rated about 0.5–1 A. If the servo jerks or a
  board resets, feed the servo straight from the power bank (USB breakout), not via the board.
- Some power banks switch off at low current; if both gas sensors suddenly read low (MQ-135
  fell to 0.21 V once), check that the power bank is still on.
- **Nothing at 5 V may reach a GPIO.** Signal modules run on 3V3; gas-sensor outputs go through dividers.
- Keep motors and fans off the ESP32s' USB hub or power strip; a motor starting up reset a board.
- Strapping pins D0, D2, D5, D12, D15 stay free. With WiFi on, ADC2 pins (D0, D2, D4,
  D12–D15, D25–D27) cannot read analog; both gas sensors are on ADC1 (D34, D35). D25 and D26
  are fine for the DHT11 and KY-037 because those are digital.
- Uploads use 115200 baud (`upload_speed` in `platformio.ini`).

## Servo

- MG90S on **D13**, turned on in the firmware (`USE_SERVO 1`). 0° = lock, 90° = open
  (`SERVO_LOCK_DEG` / `SERVO_OPEN_DEG`, `PIN_SERVO 13` in `config.h`). Set `USE_SERVO 0` to run
  without it: the latch is then only timed in software and reported.
- About 500 µs = 0°, 1450 µs = 90°, 2400 µs = 180°. An earlier test on D26 did not move although
  the board sent the signal: if it stays still, check its 5 V, the shared GND, then the servo.
- Test program: `pio run -e servo -t upload`, then send `u500`, `u1450`, `u2400` over serial.

## The two-board build (not in use)

`pio run -e gateway` (main board) + `pio run -e node` (board 2) split the sensors: MQ-3 and
KY-037 on the node, sent over ESP-NOW (measured 100 % delivery, 4–5 ms). It worked as a link,
but on the node the KY-037 read 0 and the MQ-3 clipped at 4.72 V, so the demo uses one board.
`PIN_KY037` is 32 in both builds.
