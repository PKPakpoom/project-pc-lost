# KheeMao Box wiring (ESP32 DevKit, 30 pins)

The pin numbers below were verified on the real board on 2026-12-07. The pin
numbers in Gemini's original list had KY-032 and KY-037 swapped.

## Where each pin is on the board

Board seen from the top with the USB port at the **bottom**. Labels are as printed on a
DOIT ESP32 DevKit V1. Check them against your board's silkscreen.

```
                   ┌─────────────────┐
              EN ──┤                 ├── D23  ◄ RC522 MOSI
              VP ──┤                 ├── D22  ◄ I2C SCL  (OLED, SHT31)
              VN ──┤                 ├── TX0
  MQ-3 AO ►  D34 ──┤                 ├── RX0
             D35 ──┤                 ├── D21  ◄ I2C SDA  (OLED, SHT31)
             D32 ──┤      ESP32      ├── D19  ◄ RC522 MISO
             D33 ──┤                 ├── D18  ◄ RC522 SCK
             D25 ──┤                 ├── D5   ◄ KY-037 DO (sound)
    Servo ►  D26 ──┤                 ├── TX2
RC522 SDA ►  D27 ──┤                 ├── RX2
             D14 ──┤                 ├── D4   ◄ RC522 RST
             D12 ──┤                 ├── D2     (free; MQ DO used to be here)
             D13 ──┤                 ├── D15  ◄ KY-032 OUT (obstacle)
             GND ──┤                 ├── GND
       5V ►  VIN ──┤                 ├── 3V3  ◄ 3.3 V supply
                   └──────[USB]──────┘
```

## Connections

| Part | Part pin | ESP32 pin | Notes |
|---|---|---|---|
| **OLED 0.96" SSD1306** | VCC / GND | 3V3 / GND | I2C address 0x3C |
| | SDA / SCL | D21 / D22 | shared I2C bus |
| **SHT31** | VCC / GND | 3V3 / GND | I2C address 0x44 |
| | SDA / SCL | D21 / D22 | shared I2C bus |
| **RC522 RFID** | 3.3V / GND | 3V3 / GND | **3.3 V only**, never 5 V |
| | SDA (SS) | D27 | |
| | SCK | D18 | |
| | MOSI | D23 | |
| | MISO | D19 | |
| | RST | D4 | |
| | IRQ | not connected | |
| **MG90S servo** | red / brown | VIN (5 V) / GND | the latch. **GND must be shared with the ESP32**, or the servo won't move |
| | orange (signal) | D26 | |
| **KY-032 obstacle** | + / GND | VIN (5 V) / GND | unstable on 3.3 V |
| | OUT | D15 | firmware enables the internal pull-up |
| | EN | not connected | the on-board jumper keeps it enabled |
| **KY-037 sound** | + / G | as wired (3V3 or 5 V) / GND | |
| | DO | D5 | AO unused |
| **MQ-3 alcohol** | VCC / GND | VIN (5 V) / GND | heater needs 5 V |
| | AO | D34 **through a divider** | see below |
| | DO | not connected | |

## MQ-3 voltage divider (required)

AO reaches about 3.7 V with strong alcohol (measured). An ESP32 pin takes at most 3.3 V.

```
MQ-3 AO ──[10 kΩ]──┬──── D34
                   │
                [10 kΩ]
                   │
                [10 kΩ]
                   │
                  GND
```
D34 sees 2/3 of AO, and the firmware multiplies by 1.5 to get AO back.
Measured on 2026-12-07: clean air is about 0.39 V on AO (raw ~145); a sanitizer swab peaks at 3.72 V (raw 2898).

## Power notes

- **VIN** carries 5 V from USB. The servo, MQ-3 heater (~150 mA) and KY-032 draw from it.
  If the board resets when the servo moves, give the servo its own 5 V supply and keep GND shared.
- D5, D15 and D2 are ESP32 *strapping pins*. If the board won't boot or flash,
  unplug the sensor wires on them, reset, then plug them back in.
- Uploads use 115200 baud (`upload_speed` in `platformio.ini`). The default speed failed through the USB hub.
