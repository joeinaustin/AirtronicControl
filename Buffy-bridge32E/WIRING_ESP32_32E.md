# ESP32-DevKit-32E V2.0 Dual-CAN Wiring Guide

**Project:** Buffy-Bridge 32E — Firefly 250k (MCP2515) to Espar Airtronic 500k (TWAI) bridge
**Sketch:** `Buffy-bridge32E/Buffy-bridge32E.ino`
**Board:** ESP32-DevKit-32E V2.0, 30-pin board, ESP32-WROOM-32E module
**Level Shifter:** TXS0108E 8-channel bidirectional (3.3V <-> 5V) — MCP2515 SPI only
**Last updated:** 2026-12-31

This guide applies to `Buffy-bridge32E/` only. The older S3 SuperMini guide is
`WIRING_ESP32C3_TWAI_MCP2515.md` (the filename keeps the old `C3` name).

Reference images in this folder: `esp32-s32e.png` (board pin labels),
`TXS0108E.png` (level shifter pin labels), `MCP2515.png` (module pin labels).

**Van note (2026-12-29):** the van has two batteries plus solar. The 12 V
battery is the chassis battery. The 53 V battery is the house battery. Battery
tracking for both batteries and solar is deferred to later work.

**Core fix (2026-12-31):** the CAN task runs on **core 1 at priority 10** and
the app loop runs on **core 0** via `build_opt.h`. MCP SPI probes **1 MHz
first** (boot confirms 1,000,000 Hz), then 500 kHz, 100 kHz, and 10 MHz fallback.
MCP2515 250k RX drain is first in the CAN loop, and TWAI TX is non-blocking.
See `CORE_FIX_2026-12-31_RX_OVERFLOW.md`.

---

## Board facts

| Item | Value |
|---|---|
| Module | ESP32-WROOM-32E |
| CPU | Dual-core Xtensa LX6, up to 240 MHz |
| Flash | 4 MB (SPI flash inside the module) |
| PSRAM | None |
| USB / serial | CH340G USB-UART on UART0 (GPIO1 TX, GPIO3 RX) |
| Logic level | 3.3 V |
| Header | 30 pins (2 rows of 15) |
| Board labels in photo | Top: `5V GND D13 D12 D14 D27 D26 D25 D33 D32 D35 D34 VN VP EN`; Bottom: `3V3 GND D15 D2 D4 RX2 TX2 D5 D18 D19 D21 RX0 TX0 D22 D23` |

**Important:** The old S3 pin map does not fit this board. GPIO6, GPIO7 and
GPIO10 are not on the 30-pin header, and GPIO1 is the UART0 TX/flash pin. This
project uses the new pin map below.

---

## Mandatory pin connections (only pins that must be connected)

This section lists only pins that must be connected or tied. Optional parts
(notify LED, DS18B20 sensor, spare TXS0108E channels) are in the sections
below and are left out here.

### ESP32-DevKit-32E V2.0 board pins that must be connected

| Board pin | Connect to | Why |
|---|---|---|
| `3V3` | TXS0108E `VCCA`, TXS0108E `OE`, SN65HVD230 `3V3` | 3.3 V power for logic chips and for the `OE` HIGH tie. |
| `5V` | TXS0108E `VCCB` | 5 V power for the MCP2515 side of the shifter. Do not put 5 V on any GPIO. |
| `GND` | TXS0108E `GND`, SN65HVD230 `GND`, MCP2515 `GND` | Common ground for all parts. |
| `D19` | TXS0108E `A7` | MCP2515 `SCK`. |
| `D21` | TXS0108E `A6` | MCP2515 `MOSI` (`SI`). |
| `D22` | TXS0108E `A5` | MCP2515 `MISO` (`SO`). |
| `D23` | TXS0108E `A4` | MCP2515 `CS`. |
| `D18` | TXS0108E `A8` | MCP2515 `INT`. |
| `D26` | SN65HVD230 `CTX` | TWAI `TX` pin on the 500k heater bus. Direct, no shifter. Confirmed 2026-12-30: `D26` goes to `CTX`. |
| `D25` | SN65HVD230 `CRX` | TWAI `RX` pin on the 500k heater bus. Direct, no shifter. Confirmed 2026-12-30: `D25` goes to `CRX`. |

### Pin that must be tied HIGH or LOW

| Pin | Tie to | Notes |
|---|---|---|
| TXS0108E `OE` | HIGH, to `3V3` | Must be HIGH to turn on the 5 signal channels. LOW or open = all channels are off (high impedance, no signal passes). Never tie `OE` to 5 V. |

### ESP32 pins that need no external HIGH or LOW tie

- `EN` (reset): has a pull-up and reset circuit on the board. Leave it open. It is not a logic enable that you must wire.
- `BOOT` (`GPIO 0`): not on the 30-pin header. It is the on-board BOOT button. Leave it alone.
- `D12` (`GPIO 12`): must be LOW at boot (it selects the flash voltage). The internal pull-down already does this. Do not add a pull-up. Do not tie it HIGH.
- Other strapping pins `D2`, `D4`, `D5`, `D15`: each has an internal pull-up or pull-down that sets a safe boot value. Do not tie any of them HIGH or LOW.
- `TX0` (`GPIO 1`) and `RX0` (`GPIO 3`): USB serial pins. Leave them wired to the CH340G on the board only.
- `D27`, `D33`: reserved for the optional DS18B20 and notify LED. Leave them for now if you do not fit those parts.

---

## Pin map (new board)

| Function | Sketch macro | ESP32 GPIO | Board label | Path |
|---|---|---|---|---|
| MCP2515 `SCK` | `CAN_SCK_PIN` | 19 | `D19` | via TXS0108E `A7`/`B7` |
| MCP2515 `SI` (MOSI) | `CAN_MOSI_PIN` | 21 | `D21` | via TXS0108E `A6`/`B6` |
| MCP2515 `SO` (MISO) | `CAN_MISO_PIN` | 22 | `D22` | via TXS0108E `A5`/`B5` |
| MCP2515 `CS` | `CAN_CS_PIN` | 23 | `D23` | via TXS0108E `A4`/`B4` |
| MCP2515 `INT` | `CAN_INT_PIN` | 18 | `D18` | via TXS0108E `A8`/`B8` |
| SN65HVD230 `CTX` | `FIREFLY_TWAI_TX_PIN` | 26 | `D26` | direct, no shifter (confirmed 2026-12-30) |
| SN65HVD230 `CRX` | `FIREFLY_TWAI_RX_PIN` | 25 | `D25` | direct, no shifter (confirmed 2026-12-30) |
| DS18B20 `DQ` | reserved (no macro yet) | 27 | `D27` | 4.7 kΩ pull-up to `3V3` |
| Notify LED | `notify_pin` | 33 | `D33` | 330 Ω resistor to LED |

These pins share no GPIO. All five MCP2515 pins (18, 19, 21, 22, 23) are
plain output-capable pins in the bottom-right header group. None of them is a
strapping pin or an input-only pin. The firmware passes these pins to
`SPI.begin()`, so the ESP32 routes SPI through its GPIO matrix. They do not
need to be the default VSPI pins. GPIO25 and 26 are plain output-capable pins
on this board. GPIO27 is reserved for the DS18B20 data line. GPIO33 drives the
notify LED and is not a strapping pin.

### Old S3 pin to new 32E pin (for rewiring)

| Signal | Old S3 GPIO | New 32E GPIO |
|---|---|---|
| MCP2515 `SCK` | 4 | **19** (`D19`) |
| MCP2515 `MOSI` | 6 | **21** (`D21`) |
| MCP2515 `MISO` | 5 | **22** (`D22`) |
| MCP2515 `CS` | 10 | **23** (`D23`) |
| MCP2515 `INT` | 1 | **18** (`D18`) |
| TWAI `TX` | 7 | **26** (`D26`) |
| TWAI `RX` | 3 | **25** (`D25`) |
| Notify LED | 2 | **33** (`D33`) |

Do not move a wire one-for-one from the old board. The GPIO numbers changed.

---

## Level shifter — TXS0108E (MCP2515 250k SPI only)

| TXS0108E pin | Connect to | Notes |
|---|---|---|
| `VCCA` | ESP32 `3V3` | Low-side reference (3.3 V) |
| `VCCB` | ESP32 `5V` | High-side reference (5 V) |
| `GND` | Common `GND` | Shared ground |
| `OE` | `3V3` (`VCCA`) | HIGH enables. LOW or floating = all channels Hi-Z. Never tie OE to 5 V. Measure OE: must be at least 2.1 V with the MCP2515 powered. |
| `A1`–`A8` | 3.3 V side (ESP32) | Tracks `VCCA` |
| `B1`–`B8` | 5 V side (MCP2515) | Tracks `VCCB` |

- **Voltage rule: 3.3 V must stay on A, and 5 V must stay on B.** VCCA takes
  1.4 V to 3.6 V. VCCB takes 1.65 V to 5.5 V. The chip needs VCCA ≤ VCCB.
  If you put 3.3 V on B and 5 V on A, then VCCA is 5 V. That is above the
  3.6 V A-side limit and breaks VCCA ≤ VCCB. Do not swap the supplies.
- A and B are voltage sides, not input and output. Both sides work in both
  directions. The A/B pair on one channel number must stay together.
- Auto-direction sensing: no direction pin is needed.
- Internal pull-ups are about 4 kΩ when driving high and about 40 kΩ when
  driving low. They are not fixed 4.7 kΩ resistors.
- MCP SPI starts at **1 MHz** (1,000,000 Hz). The firmware probes 1 MHz first,
  then 500 kHz, 100 kHz, and 10 MHz fallback. Boot confirms
  `[MCP MODE] NORMAL ... at 1000000 Hz SPI`. Keep wires short.
- Remove any external MISO divider. The TXS0108E already shifts 5 V to 3.3 V.
- Channels used: 5 of 8 (`A4`–`A8` / `B4`–`B8`). `A1`–`A3` / `B1`–`B3` are
  spare.
- Channel order (2026-12-29): `A8`/`B8` = INT, `A7`/`B7` = SCK, `A6`/`B6` =
  MOSI, `A5`/`B5` = MISO, `A4`/`B4` = CS. Each `An` must pair with `Bn` on
  the same channel number.

---

## 1. 500k Airtronic heater bus — SN65HVD230 (`VP230`) module (ESP32 TWAI)

- **Mode:** Normal (`TWAI_MODE_NORMAL`, 500 kbps)
- **Power and logic:** 3.3 V only. Connect direct to the ESP32. No level shifter.

| SN65HVD230 pin | Connect to | Notes |
|---|---|---|
| `3V3` | ESP32 `3V3` | **3.3 V only. Do not connect to 5 V.** |
| `GND` | ESP32 `GND` | Common ground |
| `CTX` | ESP32 `GPIO 26` (`D26`) | `FIREFLY_TWAI_TX_PIN`. Confirmed 2026-12-30: `D26` to `CTX`. |
| `CRX` | ESP32 `GPIO 25` (`D25`) | `FIREFLY_TWAI_RX_PIN`. Confirmed 2026-12-30: `D25` to `CRX`. |

**Wiring confirmed (2026-12-30, listen-only test):** the bridge uses
`TX` = GPIO 26 (`D26`) to SN65HVD230 `CTX`, and `RX` = GPIO 25 (`D25`) from
SN65HVD230 `CRX`. Earlier notes had TX/RX on GPIO 25/26 reversed. A simple
TWAI listen-only test on the running bus received about 270 frames in 5 s on
this mapping and 0 frames on the old mapping. A direct `D25`-`D26` jumper test
(`PINLOOP` serial command) also passed with 0 mismatches. Follow this section.
| `CANH` | Heater 500k `CAN_H` | — |
| `CANL` | Heater 500k `CAN_L` | — |

### SN65HVD230 board notes

1. Check `R2` (`121` = 120 Ω) on the blue 6-pin PCB. It is soldered across
   `CANH` and `CANL`. If the heater bus already has 120 Ω terminators at both
   ends (about 60 Ω total), remove `R2`. Keep `R2` only for a bench 2-node
   cable with no other terminators. Measure with a meter before powering.
2. Keep `R1` installed. It sets the slope-control/enable pin so the chip stays
   active without an extra GPIO wire.

---

## 2. 250k Firefly bus — MCP2515 module (SPI) via TXS0108E

- **Mode:** Normal accept-all (no hardware filters; software filter runs in
  the core 1 CAN task). The bridge ACKs Firefly frames and sends one panel-style
  heat OFF frame only after a LIVE heater failure, Rule 21.
- **Power:** MCP2515 `VCC` to `5V`. Its logic side is shifted to 3.3 V through
  the TXS0108E.

| TXS0108E channel | 3.3 V side (A) | 5 V side (B) | Connect to | Notes |
|---|---|---|---|---|
| `A8` / `B8` | ESP32 `GPIO 18` (`D18`) | `MCP2515 INT` | `CAN_INT_PIN` (`INPUT_PULLUP`) | — |
| `A7` / `B7` | ESP32 `GPIO 19` (`D19`) | `MCP2515 SCK` | `CAN_SCK_PIN` | — |
| `A6` / `B6` | ESP32 `GPIO 21` (`D21`) | `MCP2515 SI` (`MOSI`) | `CAN_MOSI_PIN` | — |
| `A5` / `B5` | ESP32 `GPIO 22` (`D22`) | `MCP2515 SO` (`MISO`) | `CAN_MISO_PIN` | — |
| `A4` / `B4` | ESP32 `GPIO 23` (`D23`) | `MCP2515 CS` | `CAN_CS_PIN` | — |
| `A1`–`A3` / `B1`–`B3` | Spare | Spare | — | Leave unconnected |

| MCP2515 pin | Connect to | Notes |
|---|---|---|
| `VCC` | `5V` | Module powered at 5 V. Logic shifted to 3.3 V. |
| `GND` | Common `GND` | — |
| `CANH` / `CANL` | Firefly 250k `CAN_H` / `CAN_L` | Keep the Firefly bus's existing termination. |

- The firmware assumes an 8 MHz crystal (`MCP_8MHZ`) and 250 kbps.
- Keep the Firefly bus termination as it is. Do not add extra terminators.

---

## 2c. Notify LED (ESP32 `GPIO 33`, `notify_pin`)

Optional status LED for `Buffy-bridge32E`. The pin constant is `notify_pin = 33`.
It is active HIGH: pin HIGH turns the LED on, pin LOW turns it off.

| Part | Connect to | Notes |
|---|---|---|
| ESP32 `GPIO 33` (`D33`) | `330 Ω` resistor -> LED anode (long leg) | `notify_pin` |
| LED cathode (short leg, flat side) | ESP32 `GND` | Common ground |

- Resistor: **330 Ω**, 1/4 W. 4-band colors: orange-orange-brown-gold (±5%).
  5-band colors: orange-orange-black-black-brown (±1%).
- Use a red, yellow or green LED (forward voltage about 2.0 V). At 3.3 V the
  current is about 4 mA.
- Do not drive the LED from 5 V. Do not go below 150 Ω.
- On the old S3 board the LED was on GPIO 2. On this ESP32 board GPIO 2 is a
  strapping pin, so the LED moved to GPIO 33.
- LED meanings (normal states and blink codes 1-17) are in
  `Buffy-bridge32E/USER_GUIDE.md` section "Notify LED" and `BRIDGE_RULES.md`
  Rule 22.

---

## 2d. DS18B20 temperature sensor (optional, `GPIO 27`, `D27`)

A DS18B20 1-Wire temperature sensor is assigned to the free plain GPIO `D27`.
This pin is reserved for the sensor. The firmware has a serial probe command
`DS18B20` (serial only, no web page, no CAN TX). It reads the ROM code, checks
the CRC, and prints the temperature in C and F. Tested PASS on 2026-12-30:
ROM `28FFEAEAB21605F7`, 25.06 C (77.11 F). The reading is not used by bridge
logic yet.

| DS18B20 pin | Connect to | Notes |
|---|---|---|
| `VDD` (red wire on many waterproof probes) | ESP32 `3V3` | **3.3 V only.** Do not use 5 V. |
| `GND` (black wire) | ESP32 `GND` | Common ground |
| `DQ` (yellow or white wire) | ESP32 `GPIO 27` (`D27`) | 1-Wire data line |
| Pull-up resistor | `4.7 kΩ` between `DQ` (`D27`) and `3V3` | Required. The ESP32 has no pull-up that is strong enough for 1-Wire. |

- For a TO-92 package (flat face toward you, pins down): pin 1 = `GND`,
  pin 2 = `DQ`, pin 3 = `VDD`. Check the datasheet for your part.
- Waterproof probe wire colors can differ by seller. Check the probe datasheet
  or test the wires before you connect power.
- Use normal 3-wire power (`VDD`, `GND`, `DQ`). Do not use parasite power.
- Optional: add a `0.1 µF` ceramic capacitor between `VDD` and `GND` near the
  sensor if the cable is long.
- Keep the data wire short. If the cable is longer than about 2–3 m, a
  `2.2 kΩ` pull-up may work better. Test with a short cable first.
- **Do not use `D34`, `D35`, `VN` or `VP` for the DS18B20.** Those pins are
  input-only. A 1-Wire data line must also drive low, and input-only pins
  cannot do that.
- Several DS18B20 sensors can share the same `DQ` line (`D27`). Each sensor has
  its own address.
- `D27` is not a strapping pin. Keep the 4.7 kΩ pull-up on `D27`; it is safe at
  boot.

---

## 2e. Wireless switch (`GPIO 35`, `D35`)

**Status: added to firmware 2026-12-31 (compiled only, not flashed yet).**
The firmware reads `D35` at boot and every 5 seconds.

A switch on `D35` controls BLE and Wi-Fi together. When `D35` is HIGH, BLE and
Wi-Fi are ON. When `D35` is LOW, BLE and Wi-Fi are OFF. Logic reversed
2027-01-01.

| Part | Connect to | Notes |
|---|---|---|
| Switch side 1 | ESP32 `GPIO 35` (`D35`) | Input only. `D35` has no internal pull-up or pull-down. |
| Switch side 2 | ESP32 `GND` | Closing the switch pulls `D35` LOW (wireless OFF). |
| Pull-up resistor | `10 kΩ` between `D35` and `3V3` | Required. Holds `D35` HIGH (wireless ON) when the switch is open. |

- Use `3V3` for the pull-up, not `5V`. ESP32 pins accept only 3.3 V.
- `D35` is not a strapping pin. The pull-up is safe at boot.
- `D35` can only read. It cannot drive an output. Do not use it for 1-Wire.
- Firmware: when `D35` goes OFF, BLE stops and the Wi-Fi AP and web server stop. When `D35` goes ON, BLE starts again and Wi-Fi returns to its saved ON/OFF state (`wifi_on` in NVS). While the switch is OFF, serial/BLE `wifi on` is refused. The switch does not change the saved Wi-Fi state.

---

## 3. ESP32-DevKit-32E V2.0 full GPIO pin audit

| ESP32 GPIO | Board label | Assignment | Notes |
|---|---|---|---|
| `GPIO 1` | `TX0` | UART0 TX — USB serial and flashing | Reserved. Do not use for CAN or expansion. |
| `GPIO 2` | `D2` | Free | Strapping pin. Avoid external pull-up at boot. On some boards this drives the onboard LED. |
| `GPIO 3` | `RX0` | UART0 RX — USB serial and flashing | Reserved. Do not use for CAN or expansion. |
| `GPIO 4` | `D4` | Free for expansion | Strapping pin. Avoid a strong external pull at boot. |
| `GPIO 5` | `D5` | Free for expansion | Strapping pin. Standard ESP32 VSPI CS. Avoid a pull-down at boot. |
| `GPIO 12` | `D12` | Avoid | Strapping pin for flash voltage (MTDI). Do not add external pull-up; keep for rare use only. |
| `GPIO 13` | `D13` | Free for expansion | Plain GPIO, ADC2, touch. |
| `GPIO 14` | `D14` | Free for expansion | Plain GPIO, ADC2, touch. |
| `GPIO 15` | `D15` | Avoid at boot | Strapping pin (MTDO, boot log). Use only after boot, with care. |
| `GPIO 16` | `RX2` | Free for expansion | UART2 RX / plain GPIO. |
| `GPIO 17` | `TX2` | Free for expansion | UART2 TX / plain GPIO. |
| `GPIO 18` | `D18` | **MCP2515 `INT`** | Via TXS0108E A8/B8. Plain GPIO, `INPUT_PULLUP`. |
| `GPIO 19` | `D19` | **MCP2515 `SCK`** | Via TXS0108E A7/B7. Plain GPIO. |
| `GPIO 21` | `D21` | **MCP2515 `MOSI`** | Via TXS0108E A6/B6. Plain GPIO. |
| `GPIO 22` | `D22` | **MCP2515 `MISO`** | Via TXS0108E A5/B5. Plain GPIO. |
| `GPIO 23` | `D23` | **MCP2515 `CS`** | Via TXS0108E A4/B4. Plain GPIO. |
| `GPIO 25` | `D25` | **TWAI `RX`** | Direct from SN65HVD230 `CRX` (confirmed 2026-12-30). |
| `GPIO 26` | `D26` | **TWAI `TX`** | Direct to SN65HVD230 `CTX` (confirmed 2026-12-30). |
| `GPIO 27` | `D27` | **DS18B20 `DQ`** | 1-Wire data, 4.7 kΩ pull-up to `3V3`. Serial `DS18B20` probe command (tested 2026-12-30). |
| `GPIO 32` | `D32` | Free for expansion | Plain GPIO, ADC1, touch. |
| `GPIO 33` | `D33` | **Notify LED** | Active HIGH, 330 Ω to LED anode. |
| `GPIO 34` | `D34` | Free input only | ADC1. No output, no internal pull-up or pull-down. |
| `GPIO 35` | `D35` | **Wireless switch (BLE + Wi-Fi)** | Input only. External 10 kΩ pull-up to `3V3`; switch to `GND`. HIGH = ON, LOW = OFF (reversed 2027-01-01). No output, no internal pull-up or pull-down. Read at boot and every 5 s by firmware. |
| `GPIO 36` | `VN` | Free input only | ADC1. No output, no internal pull-up or pull-down. |
| `GPIO 39` | `VP` | Free input only | ADC1. No output, no internal pull-up or pull-down. |

GPIO6–GPIO11 are connected to the module's internal SPI flash and are not on
the header. Do not use them.

### Pins left for your other functions

- Plain output-capable free pins: `D4` (strapping caution), `D5` (strapping
  caution), `D13`, `D14`, `RX2`/GPIO16, `TX2`/GPIO17, `D32`.
- Input-only pins for sensors or switches: `D34`, `VN`, `VP`. (`D35` is the wireless switch; see section 2e.)
- The default I2C pins `D21` (SDA) and `D22` (SCL) are now used for the
  MCP2515. I2C can be moved to any free output-capable pins in your own code
  (for example `D13`/`D14` or `RX2`/`TX2`).
- UART2 pins `RX2` and `TX2` are free.
- Avoid using `D12` and `D15` for anything that holds them high or low at boot.
- Avoid `D2` for a load that pulls it high at boot.
- Loads on all free pins must use 3.3 V logic. Do not put 5 V on any GPIO.

---

## 4. Power and bring-up checklist

1. Confirm TXS0108E `OE` is HIGH and measures at least 2.1 V with the MCP2515
   powered. If it is lower, fix the OE pull-down or tie OE to `3V3`.
2. Confirm TXS0108E `VCCA` to `3V3`, `VCCB` to `5V`, `GND` to common ground.
   Add 0.1 µF decoupling at VCCA and VCCB if the breakout does not have it.
3. Confirm the SN65HVD230 on the 500k heater bus: remove `R2` (`121`) only if
   the bus already has its own 120 Ω terminators. Keep it only for a bench
   2-node cable.
4. Confirm SN65HVD230 `3V3` to `3.3V` (not `5V`), `GND` to `GND`, `CTX` to
   `GPIO 26` (`D26`), `CRX` to `GPIO 25` (`D25`). Direct, no level shifter.
   This mapping was confirmed 2026-12-30 by a listen-only test.
5. Confirm MCP2515 `VCC` to `5V`, `GND` to `GND`, `SCK` to TXS0108E `B7`,
   `SI` to `B6`, `SO` to `B5`, `CS` to `B4`, `INT` to `B8`. On the ESP32 side,
   `D18` to `A8`, `D19` to `A7`, `D21` to `A6`, `D22` to `A5`, `D23` to `A4`.
   Remove any external MISO divider.
6. Confirm the notify LED: `D33` -> 330 Ω -> LED anode; cathode -> `GND`.
7. Confirm the DS18B20: `VDD` to `3V3`, `GND` to `GND`, `DQ` to `D27`, and a
   `4.7 kΩ` resistor from `D27` to `3V3`. After boot, send serial `DS18B20`;
   expect the ROM line, a temperature, and `[DS18B20] PASS`.
8. Connect the board to the PC with a USB cable. The CH340G makes a serial COM
   port. In Arduino IDE select board **ESP32 Dev Module** (`esp32:esp32:esp32`),
   upload speed **115200**, flash size **4MB**, PSRAM **Disabled**. Close any
   serial monitor before upload. If upload does not start, hold **BOOT**, tap
   **EN**, then release **BOOT**.
9. After boot, open the serial monitor at 115200 baud. Expect
   `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`, the AP address
   `http://192.168.4.1/`, and `TWAI ready on 500k heater bus (normal mode).`
10. Join Wi-Fi **`EsparFireflyBridge`** (default passphrase **`abcdefgh`**) and
    open **`http://192.168.4.1/`**.
11. On `/test-250k`, run the MCP test. Expect `Comms: rw@1000000` (1 MHz) or
    the first working speed in the probe order 1 MHz, 500 kHz, 100 kHz, 10 MHz.
    Boot also prints `[MCP MODE] NORMAL ... at 1000000 Hz SPI`. If it shows
    `zero@...` or `CANSTAT=0x00`, check RESET, 5V, CS, MOSI/MISO order, and
    TXS0108E channels. If 1 MHz fails, the 500 kHz or 100 kHz fallback is safe
    on the TXS0108E.

### Bring-up notes

- The board has a **Power** LED. The sketch drives the notify LED on `D33`.
- The board has no native USB. `Serial` uses UART0 through the CH340G. Keep
  GPIO1 and GPIO3 free for USB serial and flashing.
- No PSRAM is present. Do not enable PSRAM in the build.
- The firmware and pin map were compiled for `esp32:esp32:esp32`; see
  `Buffy-bridge32E/BUILD_ESP32_32E.md` for the build result. The 32E board was
  flashed on **2026-12-31 (boot 34)** with the core fix and verified with heat
  ON: CAN task on core 1 (priority 10), app loop on core 0, MCP SPI at
  1,000,000 Hz, `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`,
  `txFailed=0`. Earlier checks passed: no-TX serial tests, `DS18B20` probe,
  `MCP LOOPBACK`, `PINLOOP` D25-D26 jumper test, and `LISTEN500` heater frames
  (291 in 10 s, `twaiErr=0`). Full notes: `CORE_FIX_2026-12-31_RX_OVERFLOW.md`.
  Web page checks are still pending.
