# ESP32-S3 SuperMini Dual-CAN Wiring Guide
**Project:** Firefly 250k (MCP2515, listen-only) -> Espar Airtronic 500k (TWAI) Bridge
**Sketch:** `kilo-bridge/Kilo-Bridge.ino` (ESP32-S3)
**Level Shifter:** TXS0108E 8-Channel Bi-Directional (3.3V <-> 5V) — MCP2515 SPI ONLY
**Last updated:** 2026-12-26

> **Scope — applies repo-wide:** This wiring (GPIO pin map, TXS0108E MCP2515 level shifting, direct 3.3V SN65HVD230 TWAI) is the **standard/reusable CAN wiring for all ESP32-S3 dual-CAN projects and `.ino`/sketch files in this repository** that use the Firefly 250k (MCP2515) + Espar 500k (TWAI) architecture. Use this same wiring for any such sketch — e.g. `kilo-bridge/Kilo-Bridge.ino`, `fireflybridge_twai_web.ino` (TWAI variant), `firefly_bridge_test.ino`, and related bridge/sketch files — unless a specific file documents a different pin assignment. The filename retains the historical `ESP32C3` name; the content is the ESP32-S3 wiring.

---

## Level Shifter — TXS0108E (MCP2515 250k SPI Only)

| TXS0108E Pin | Connect To | Notes |
|---|---|---|
| `VCCA` | ESP32-S3 `3V3` | Low-side reference (3.3V) |
| `VCCB` | `5V` | High-side reference (5V) |
| `GND` | Common `GND` | Shared ground rail |
| `OE` | `3V3` (VCCA). Tie directly, or use ~1k pull-up if the breakout has an OE pull-down | Output Enable — HIGH enables, LOW or floating = all channels Hi-Z. OE is referenced to VCCA, never 5V. Measure OE: it must be ≥2.1V (0.65×VCCA) with the MCP2515 powered. |
| `A1`–`A8` | 3.3V side (ESP32-S3) | Tracks VCCA |
| `B1`–`B8` | 5V side (MCP2515) | Tracks VCCB |

> **TXS0108E notes:** Auto-direction sensing (no direction pin needed). `OE` high = enabled, low = Hi-Z. The internal pull-ups are ~4kΩ when driving high and ~40kΩ when driving low (not a fixed 4.7k). It supports both open-drain and push-pull; the TXB0108 is push-pull only. Start MCP SPI at 100kHz and let the bridge auto-probe 100k/500k/1M/10M — the TXS one-shot accelerators can make 10MHz marginal with long wires or extra capacitance. Verified on the bench: B5/A5 (INT) passes both rails (B5=0 -> GPIO1=0, B5=5V -> GPIO1=1).

---

## 1. 500k Airtronic Heater Bus — TI `SN65HVD230` (`VP230`) Module (ESP32 TWAI) — NO LEVEL SHIFTER
- **Mode:** Normal R/W (`TWAI_MODE_NORMAL`, `500 kbps`)
- **Logic / Power:** Native **3.3V** — connects directly to ESP32-S3, no level shifter needed

| `SN65HVD230` Header Pin | Connect To | Notes |
|---|---|---|
| `3V3` | ESP32-S3 `3V3` | **3.3V ONLY — do NOT connect to 5V** |
| `GND` | ESP32-S3 `GND` | Common ground with ESP32-S3 |
| `CTX` | ESP32-S3 `GPIO 7` | `FIREFLY_TWAI_TX_PIN` — straight-through (`TX -> CTX`, not crossed) |
| `CRX` | ESP32-S3 `GPIO 3` | `FIREFLY_TWAI_RX_PIN` — straight-through (`RX -> CRX`, not crossed) |
| `CANH` | Airtronic 500k `CAN_H` | — |
| `CANL` | Airtronic 500k `CAN_L` | — |

### `SN65HVD230` Board Notes (`B0HFRVGFV4` Blue 6-Pin PCB)
1. Check `R2` (`121` = `120 Ω`) against the heater bus: `R2` is permanently soldered across `CANH`–`CANL` on this PCB. If the 500k heater bus already has its own `120 Ω` terminators at both ends (`~60 Ω` total), leaving `R2` installed drops bus impedance to `~40 Ω` and can cause bus errors. **Remove `R2` (`121`) when the bus is already terminated**; keep it only for a bench 2-node cable with no other terminators. Verify with a meter before powering the bus.
2. Keep `R1` installed: `R1` configures the `SN65HVD230` `Rs` (slope-control/enable) pin internally so the chip stays active without needing an extra GPIO wire.

---

## 2. 250k Firefly Bus — `MCP2515` Module (SPI) — VIA TXS0108E LEVEL SHIFTER
- **Mode:** Listen-Only (`CAN_250KBPS`, `MCP_8MHZ`, `setListenOnlyMode()`); no TX
- **Transceiver Power:** `5V` (logic side level-shifted to 3.3V via TXS0108E)

| TXS0108E Channel | 3.3V Side (A) | 5V Side (B) | Connect To | Notes |
|---|---|---|---|---|
| `A1` / `B1` | ESP32-S3 `GPIO 4` (left pin6) | `MCP2515 SCK` | `CAN_SCK_PIN` | — |
| `A2` / `B2` | ESP32-S3 `GPIO 6` (left pin8) | `MCP2515 SI` (`MOSI`) | `CAN_MOSI_PIN` | — |
| `A3` / `B3` | ESP32-S3 `GPIO 5` (left pin7) | `MCP2515 SO` (`MISO`) | `CAN_MISO_PIN` | — |
| `A4` / `B4` | ESP32-S3 `GPIO 10` (right pin7) | `MCP2515 CS` | `HEATER_CAN_CS_PIN` / `CAN_CS_PIN` | — |
| `A5` / `B5` | ESP32-S3 `GPIO 1` (left pin3) | `MCP2515 INT` | `HEATER_CAN_INT_PIN` (`INPUT_PULLUP`) | — |

| `MCP2515` Pin | Connect To | Notes |
|---|---|---|
| `VCC` | `5V` | Module powered at 5V; logic shifted to 3.3V |
| `GND` | Common `GND` | — |
| `CANH` / `CANL` | Firefly 250k `CAN_H` / `CAN_L` | Listen-only; do not enable TX/loopback. Keep the Firefly bus's existing termination. |

**TXS0108E channel usage:** 5 of 8 channels used (`A1`–`A5`, `B1`–`B5`). `A6`–`A8` / `B6`–`B8` spare. The bridge defaults to 100kHz SPI and auto-probes 500k/1M/10M on failure; if only 100kHz works, that is the expected TXS0108E-safe speed. Remove any external MISO divider — the TXS already shifts 5V -> 3.3V.

## 2b. Current bring-up status (2026-12-20)

- Verified: B5/A5 (INT) passes both rails — B5=0 -> GPIO1=0, B5=5V -> GPIO1=1. TXS OE, the B5-A5 channel, and the GPIO1 input path are good.
- Not resolved: every MCP2515 SPI read returns `0xFF` and the standalone test 18 reads `CS=0`. Prime suspect: CS (GPIO10 / TXS A4-B4) not reaching the MCP, or the MCP not driving MISO (5V rail, RESET, crystal). Next: meter B4 while GPIO10 toggles; if B4 does not follow, fix A4-B4/wiring; if it follows, check MCP 5V/RESET/crystal and B3/A3.
- Standalone tests are in `mcp2515_txs0108e_test/` (20-check test + PinReadTest). Main `kilo-bridge/Kilo-Bridge.ino` is still C3-targeted and has not been flashed/hardware-tested.

---

## 2c. Notify LED (ESP32-S3 `GPIO 2`, `notify_pin`)

Optional status LED for `Buffy-bridge/Buffy-bridge.ino`. The pin constant is
`notify_pin = 2`. Active HIGH: pin HIGH = LED on, pin LOW = LED off.

| Part | Connect To | Notes |
|---|---|---|
| ESP32-S3 `GPIO 2` | `330 Ω` resistor -> LED anode (long leg) | `notify_pin` |
| LED cathode (short leg, flat side) | ESP32-S3 `GND` | Common ground with the board |

- Resistor: **330 Ω**, 1/4 W. 4-band colors: orange-orange-brown-gold (±5%). 5-band colors: orange-orange-black-black-brown (±1%).
- Use a red, yellow or green LED (forward voltage about 2.0 V). With a red LED at 3.3 V the current is about 4 mA. Safe for the GPIO and bright enough as a status light.
- Do not drive the LED from 5 V. Do not go below 150 Ω.
- This LED is for the **ESP32-S3** build. GPIO 2 is a plain GPIO on the S3 (not strapping, not USB, not UART0). On the ESP32-C3, GPIO 2 is a strapping pin.
- LED meanings (normal states and blink codes 1-17) are in `Buffy-bridge/USER_GUIDE.md` section "Notify LED" and `BRIDGE_RULES.md` Rule 22.

---

## 3. ESP32-S3 SuperMini Full GPIO Pin Audit

| ESP32-S3 GPIO | Assignment | TXS0108E Ch | Status |
|---|---|---|---|
| `GPIO 0` | BOOT strapping (must stay HIGH/floating at boot) | — | Avoided |
| `GPIO 1` | **MCP2515 `INT`** (left pin3) | `A5`/`B5` | In use (250k) |
| `GPIO 2` | **Notify LED** (`notify_pin`, Buffy-bridge) | — | In use (notify LED) |
| `GPIO 3` | **TWAI `CRX`** (if wired) | — | **In use (500k)** — direct, no shifter |
| `GPIO 4` | **MCP2515 `SCK`** (left pin6) | `A1`/`B1` | In use (250k) |
| `GPIO 5` | **MCP2515 `MISO`** (left pin7) | `A3`/`B3` | In use (250k) |
| `GPIO 6` | **MCP2515 `MOSI`** (left pin8) | `A2`/`B2` | In use (250k) |
| `GPIO 7` | **TWAI `CTX`** (if wired) | — | **In use (500k)** — direct, no shifter |
| `GPIO 8` | Free (test 20 loopback out) | — | Spare / test |
| `GPIO 9` | Free | — | Spare |
| `GPIO 10` | **MCP2515 `CS`** (right pin7) | `A4`/`B4` | In use (250k) |
| `GPIO 11` | Free (test 20 loopback in / spare MOSI) | — | Spare / test |
| `GPIO 12` | Free / spare MISO | — | Spare |
| `GPIO 13` | Free / spare SCK | — | Spare |
| `GPIO 19 / 20` | Native USB `D-` / `D+` (`Serial` console & flashing) | — | Reserved (USB) |
| `GPIO 43 / 44` | Hardware `UART0 RX / TX` | — | Avoided |
| `GPIO 45 / 46` | Strapping pins | — | Avoided |
| `GPIO 48` | RGB LED | — | Avoided |

Zero pin overlap: `MCP2515` (`1, 4, 5, 6, 10`), `SN65HVD230` (`7, 3`) and the notify LED (`2`) share **zero** pins.

---

## 4. Power & Bring-Up Checklist
1. Confirm TXS0108E `OE` is HIGH and measures ≥2.1V (0.65×VCCA) with the MCP2515 powered. If it is lower, fix an OE pull-down or tie OE directly to `3V3` before continuing.
2. Confirm TXS0108E `VCCA` -> `3V3`, `VCCB` -> `5V`, `GND` -> common ground, with 0.1µF decoupling at VCCA and VCCB.
3. Confirm the `SN65HVD230` on the 500k heater bus: remove `R2` (`121`) only if the heater bus already has its own 120Ω terminators; keep it only for a bench 2-node cable.
4. Confirm `SN65HVD230` `3V3` -> `3.3V` (not `5V`), `GND` -> `GND`, `CTX` -> `GPIO 7`, `CRX` -> `GPIO 3` — **direct, no level shifter**.
5. Confirm `MCP2515` `VCC` -> `5V`, `GND` -> `GND`, `SCK` -> TXS0108E `B1`, `SI` -> `B2`, `SO` -> `B3`, `CS` -> `B4`, `INT` -> `B5`. Remove any external MISO divider; the TXS handles 5V -> 3.3V.
6. Flash `kilo-bridge/Kilo-Bridge.ino`. The bridge defaults to 100kHz SPI and auto-probes 500k/1M/10M if 100k fails. Open `/test-250k` and expect `Comms: rw@100000` (or the first working speed). If the log shows `zero@...` / `CANSTAT=0x00`, check RESET/5V/CS/MOSI-MISO order/TXS channels; the log now prints the failing init step and the raw config readback (`CFG=0x..`). If only 100kHz works, leave it — that is the TXS0108E-safe setting.
7. Note: the bridge caps Wi-Fi TX power at `15 dBm` (`WIFI_POWER_15dBm`) for ESP32-S3 SuperMini 3.3V stability. Join **`EsparFireflyBridge`** (pass: **`abcdefgh`**) and open **`http://192.168.4.1/`**.

### Current bring-up notes (2026-12-20)
- B5/A5 (INT) verified both rails; the remaining `0xFF`/`CS=0` pattern points to CS (A4-B4) or MCP power/reset/crystal/MISO. Meter B4 while toggling GPIO10 before changing anything else.
- The main Kilo-Bridge build is still ESP32-C3-targeted and not flashed/hardware-tested; the standalone tests in `mcp2515_txs0108e_test/` are the current ESP32-S3 bring-up tool.