# Buffy-Bridge 32E Build Notes — ESP32-DevKit-32E V2.0

## Arduino IDE Board Settings

| Setting | Value |
|---|---|
| Tools -> Board | esp32 -> ESP32 Dev Module (`esp32:esp32:esp32`) |
| Upload Speed | 115200 |
| CPU Frequency | 240 MHz (WiFi/BT) |
| Flash Mode | QIO |
| Flash Size | 4MB (32Mb) |
| Partition Scheme | Default 4MB with spiffs |
| PSRAM | Disabled |

- The board uses a CH340G USB-UART chip. Pick the CH340 COM port. It has no
  native USB.
- Serial monitor baud rate: 115200.
- If upload does not start, hold **BOOT**, tap **EN**, then release **BOOT**.
- Close every serial monitor before flashing.

## Library

- `autowp/autowp-mcp2515@1.3.1` (MCP2515 SPI CAN controller)

## Board-Specific Notes

- Target board: ESP32-DevKit-32E V2.0, 30-pin header, ESP32-WROOM-32E,
  dual-core 240 MHz, 4 MB flash, no PSRAM.
- Board pin map (also in `WIRING_ESP32_32E.md`):
  - MCP2515 (via TXS0108E): INT=18, SCK=19, MOSI=21, MISO=22, CS=23
  - TXS0108E channels (2026-12-29): INT `D18-A8/B8`, SCK `D19-A7/B7`,
    MOSI `D21-A6/B6`, MISO `D22-A5/B5`, CS `D23-A4/B4`. `A1`-`A3`/`B1`-`B3` are
    spare. Keep 3.3 V on side A (VCCA) and 5 V on side B (VCCB).
  - TWAI heater (via SN65HVD230, direct 3.3 V): TX=26, RX=25. Confirmed 2026-12-30: GPIO 26 (D26) -> CTX, GPIO 25 (D25) <- CRX.
  - DS18B20 1-Wire data: DQ=27 (`D27`), 4.7 kohm pull-up to 3V3 (used by `serviceDs18b20()` and serial `DS18B20`)
  - Notify LED: GPIO 33, active HIGH, 330 ohm resistor to LED anode
- The old S3 pin map does not work on this board: GPIO6, 7 and 10 are not on
  the 30-pin header, and GPIO1 is the UART0 TX/flash pin.
- Base firmware logic came from `Buffy-bridgeV2`. The 32E sketch uses both
  cores: **CAN task on core 1 at priority 10** and **app loop on core 0** via
  `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`). It has a shared RAM CAN data file,
  software 250k filtering (no hardware filters), non-blocking TWAI TX, RX drain
  first, and the read-only `/api/battery` endpoint. MCP2515 SPI probes **1 MHz
  first** (boot confirms 1,000,000 Hz), then 500 kHz, 100 kHz, and 10 MHz
  fallback. See `DUAL_CORE_AND_BATTERY_VOLTAGE.md` and
  `CORE_FIX_2026-12-31_RX_OVERFLOW.md`. The current battery decoder reads only
  the 12 V chassis battery (6-18 V); the 53 V house battery source and solar
  are noted for later work.
- MCP pins 18, 19, 21, 22, 23 are grouped on the bottom-right header.
  They are plain GPIO pins; `SPI.begin()` routes SPI through the GPIO matrix.
- The ESP32 classic uses the same `driver/twai.h` driver, `mcp2515` library,
  NVS, and `WebServer` as the S3 build.
- GPIO1 and GPIO3 are UART0 (USB serial/flash). GPIO34, 35, 36 and 39 are
  input-only. GPIO12 and GPIO15 are strapping pins; avoid them. See
  `WIRING_ESP32_32E.md` for all 25 header GPIOs and free expansion pins.

## Reference images

In this folder: `esp32-s32e.png`, `TXS0108E.png`, `MCP2515.png`. See
`WIRING_ESP32_32E.md` for the pin labels and channel map.

## Compile Status

New project created 2026-12-29 from `Buffy-bridgeV2`. Built 2026-12-29 with
Arduino CLI and ESP32 core 3.3.12, FQBN `esp32:esp32:esp32` (ESP32 Dev Module,
4MB flash, 240 MHz, PSRAM disabled): **compile PASS**. Latest build after the
serial test command change: Flash 1146376 bytes (87%) of 1310720; RAM 68672
bytes (20%) of 327680. The TXS0108E channel reorder after that changed only a
comment, so it was not built again.

**Earlier flash 2026-12-30 (before the 2026-12-31 core fix):** compile PASS,
flash 1146392 bytes (87%), RAM 68672 bytes (20%). Upload to COM9 PASS
(ESP32-D0WD-V3 rev 3.1, 240 MHz, hash verified, hard reset). No-TX serial test
script: **47 passed, 0 failed**. `SELFTEST` 48 pass, 0 fail. `MCP LOOPBACK`
PASS and `MCP TEST` PASS at the old 100000 Hz SPI. `CANCORE` then showed the
CAN task on core 0. `BATTERYTEST`, `SOFTFILTERTEST`, `TXQUEUE`, `TESTLIST`
PASS. `CANFILETEST 3` failed only because no CAN frames came in (the 250k bus
was silent; `LISTEN250KF` saw 0 frames). No TX test was run. The boot log was
not captured through the DTR reset. Superseded by the 2026-12-31 core-fix build
below.

**DS18B20 serial probe added + reflashed 2026-12-30:** added `#include <OneWire.h>`
and serial command `DS18B20` (alias `TEMP_SENSOR`) on `D27` (GPIO 27). Compile
PASS: flash 1149640 bytes (87%), RAM 68672 bytes (20%). Upload to COM9 PASS
(hash verified, hard reset). Serial `DS18B20`: ROM `28FFEAEAB21605F7`, family
0x28, CRC OK, raw 401, **25.06 C (77.11 F)**, `PASS sensors=1 pin=D27`.
`MCP LOOPBACK`: PASS (id `0x19FFE098`, data `DEADBEEF`). No web page and no CAN
TX added; the temperature is not used by bridge logic.

**DS18B20 ambient heat test + API page added (2026-12-30, compiled, NOT FLASHED):**
`serviceDs18b20()` samples the sensor on D27 in `loop()` (no 750 ms block) and
keeps a fresh reading in C/F. Serial `OEM_HEAT_DS [F]` (aliases `oem_ds`,
`oem_heat_ts`) runs the OEM start heat path with DS18B20 ambient instead of the
Firefly. New `/test-500k` button "OEM heat with DS18B20 ambient" uses the
existing Setpoint box. New `GET /api/temperature` JSON and the `/api` page show
DS18B20 temperature, Firefly ambient, and Firefly setpoint. Compile PASS:
flash 1157616 bytes (88%), RAM 68720 bytes (20%). Flashed COM9 PASS (hash
verified, hard reset). Fixed `OEM_HEAT_DS` bad-setpoint message buffer
(24 -> 192 bytes), rebuilt and reflashed COM9 PASS. No-TX serial test script:
**49 passed, 0 failed** (`DS18B20 probe PASS` 27.75 C / 81.95 F,
`OEM HEAT DS bad setpoint rejected`, `MCP LOOPBACK` PASS, `MCP TEST` PASS).
No TX test, heat run, UI button view, or API page check was done.

**TWAI GPIO fix + pin loopback (2026-12-30):** a simple standalone TWAI
listen-only sketch received about 270 heater frames in 5 s with `TX=26, RX=25`
and 0 frames with `TX=25, RX=26`. The bridge now uses `FIREFLY_TWAI_TX_PIN 26`
and `FIREFLY_TWAI_RX_PIN 25`. Added serial command `PINLOOP` (aliases
`pin_loop`, `twai_loop`, `d25d26`): it removes TWAI, drives GPIO25, reads
GPIO26, checks LOW/HIGH and 20 toggles, then restores TWAI. Direct D25-D26
jumper test passed (0 mismatches, TWAI restore OK). Compile PASS: flash
1158612 bytes (88%), RAM 68720 bytes (20%). Reflashed COM9 PASS. `LISTEN500`
read-only test then heard heater frames: 291 frames in 10 s, heater status age
63 ms, heartbeat age 24 ms, `heaterState=0x21`, `twaiErr=0`, `tx500=0`.
TX, heat, and web tests were still pending at that point.

**Core fix: RX overflow + room temperature timeout (2026-12-31, FLASHED, verified with heat ON):**
moved `canCoreTask` to **core 1 at priority 10**, moved the Arduino app loop to
**core 0** via new `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`), replaced
`vTaskDelay(1)` with `taskYIELD()`, moved MCP2515 250k RX drain first, made TWAI
500k TX non-blocking (`xQueuePeek` + `twai_transmit(&m, 0)`, max 8 per loop),
and changed the SPI probe order to **1,000,000 Hz first** (`{1000000, 500000,
100000, 10000000}`). Boot logs: `[CORE] app loop running on core 0`,
`[CORE] CAN task started on core 1 only (priority 10)...`, and `[MCP MODE]
NORMAL ... at 1000000 Hz SPI`. Compile PASS: flash **1,158,936 bytes (88%)**,
RAM **68,720 bytes (20%)**. Flashed COM9 PASS, hash verified, boot 34. Verified
with heat ON: `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`,
`heaterState=0x09`, `txFailed=0`, `CANCORE core=1`; stable run `rx250All=35398`,
`tx500=8482`; boot burst 912 TX frames with 0 overflows; CANable 250k room
frames 14-16 per 15 s, max gap 2.015 s. Full notes:
`CORE_FIX_2026-12-31_RX_OVERFLOW.md`.
