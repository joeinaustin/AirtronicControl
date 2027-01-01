# Dual-core CAN split and battery voltage API

Date: 2026-12-29. Last core update: 2026-12-31. Project: `Buffy-bridge32E/Buffy-bridge32E.ino`.
Status: flashed to the ESP32-DevKit-32E V2.0 on 2026-12-31 (boot 34) with the core fix. **Current core split: `canCoreTask` runs on core 1 at priority 10, and the Arduino `loop()` runs on core 0 via `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`).** SPI now probes 1 MHz first and boot confirms 1,000,000 Hz. TWAI TX is non-blocking and MCP2515 250k RX drain is first in the CAN loop. Verified with heat ON: `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`, CANable 250k room frames 14-16 per 15 s with max gap 2.015 s. Full fix notes: `CORE_FIX_2026-12-31_RX_OVERFLOW.md`. Sections 2 and 4 below were updated for the new split; older log entries keep their historical core numbers.
All active 32E notes and images are in `Buffy-bridge32E/`. The wiring channel
map changed on 2026-12-29 (see section 8 and `WIRING_ESP32_32E.md`).

This file tracks progress, changes, the core-to-core method, the battery voltage
source, the web path, and suggestions for later work.

## 1. Goal

- Use both cores of the ESP32-WROOM-32E (240 MHz dual core).
- One core reads and writes the two CAN buses.
- The other core handles web, Wi-Fi, serial, UI, and all other functions.
- Pass CAN data between the cores through a shared data file.
- Keep some CAN variables in that file for external users (HTTP now,
  Bluetooth later). Queries are intermittent.
- Most data comes from the 250k RV-C bus. No more MCP2515 hardware filters.
- The CAN core filtering all 250k frames into shared data is the first new
  data point: battery voltage.
- The battery voltage is read-only. The bridge logic does not use it.

## 2. Core split

| Core | Task | What it does |
|---|---|---|
| Core 0 | Arduino `loop()` via `build_opt.h` `-DARDUINO_RUNNING_CORE=0` | Web server, Wi-Fi AP, serial commands, UI state, bridge rules, heating logic, notify LED, error log. Reads the shared data file each loop and queues TX requests. |
| Core 1 | `canCoreTask` (priority 10, stack 6144) | Owns the MCP2515 (250k) and TWAI (500k) at runtime. Drains MCP2515 250k RX first, applies the software filter, updates the shared data file, drains TWAI RX, and sends queued TX frames without blocking. |

Start of the CAN task: `canCoreStart()` in `setup()`, after MCP2515 and TWAI
init. Log lines: `[CORE] app loop running on core 0` and `[CORE] CAN task started on core 1 only (priority 10).`

Note: the ESP-IDF Wi-Fi driver still has its own system tasks on core 0. The
Arduino app loop shares core 0 with Wi-Fi/web work; the CAN task is alone on
core 1. This was changed on 2026-12-31 because the old split (CAN on core 0 at
priority 5, app on core 1) let Wi-Fi/system work delay the CAN loop and caused
rare MCP2515 RX overflows during heat bursts. See
`CORE_FIX_2026-12-31_RX_OVERFLOW.md` for details.

## 3. Shared data file (RAM table)

`SharedCanFile g_sharedCan` is a fixed RAM table. It is not a flash file:
writing flash for each CAN frame would wear the flash and add delay. The table
is protected by one spinlock (`g_sharedCanMux`). Copies are short.

What it holds:

- `version`: increases when the table changes. The app core drains the rings
  each loop; `version` is there for future polling/change checks.
- `rx250` ring (128 entries): 250k frames after the CAN core software filter.
  Each entry has time, raw ID, DLC, and 8 data bytes.
- `rx500` ring (64 entries): all 500k heater frames from TWAI.
- `rx250Dropped` / `rx500Dropped`: ring overrun counts.
- `rx250AllCount`, `any250LastMs`, `last250Id`, `last250Dgn`,
  `rx500AllCount`: counters and health from the CAN core (all 250k frames,
  even filtered ones).
- `mcpErrFlags`, `mcpOvrEventCount`: MCP2515 error flags and RX overflow
  events. The app core logs them. The CAN core clears overflow flags on chip.
- Battery voltage fields: `batteryValid`, `batteryRaw`, `batterySa`,
  `batteryPriority`, `batteryMs`, `batteryUpdates`.
- TWAI status snapshot: `twaiStatusValid`, `twaiMsgsToTx`,
  `twaiTxFailedCount`, `twaiTxErrorCounter`, `twaiRxMissedCount`,
  `twaiBusErrorCount`.

### Software filter

The MCP2515 now always runs in NORMAL mode with accept-all (masks 0). There
are no hardware acceptance filters. The CAN core reads all 250k frames in
software and keeps only:

- Firefly/RV-C DGNs used by the bridge:
  `1FFE2`, `1FF9C`, `1FEF9`, `1FFE0`, `1FFE3`, `1FFF9`.
- Battery/DC voltage DGN: `1FFFD`.

During `listen250k` (accept-all listen), the CAN core stores all frames so the
serial/web debug view can show foreign IDs. During `listen250kf`, it stores
only the DGNs of interest (software-filtered view). The filter list is
`FIREFLY_FILTER_DGNS[]` plus `0x1FFFD` in `canDgnIsInteresting()`.

The app core still runs the existing decode/state update path on the frames it
pops from `rx250`, so bridge behavior and logging stay the same. The 500k path
is the same: the CAN core pushes frames into `rx500`, and `receiveFireflyFrames()`
on the app core pops them and runs the existing heater decode.

## 4. TX path (app core -> CAN core)

- 500k TWAI: the app core no longer calls `twai_transmit()` directly. It calls
  `canCoreTwaiTransmit()`, which puts the frame into a FreeRTOS queue
  (`g_twaiTxQueue`, depth 32). The CAN core peeks the front frame and sends it
  with non-blocking `twai_transmit(&m, 0)`. It pops the frame only on success,
  keeps the front frame on failure, and sends at most 8 frames per loop after
  the MCP2515 250k RX drain. `twai_get_status_info()`
  is replaced by `canCoreTwaiGetStatus()` (shared snapshot), and
  `twai_clear_transmit_queue()` by `canCoreTwaiClearTx()` (request to CAN core).
- 250k MCP2515: normal TX (the one Firefly panel-style heat OFF frame on LIVE
  heater failure) goes through `canCoreMcpSendFrame()`. The app core sends a
  request through a semaphore; the CAN core calls `can->sendMessage()` and
  returns the result.
- Hardware config/diagnostic functions on the app core (MCP init, filter
  config, reset, loopback, MCP test, register reads/writes, TWAI reset) take
  the recursive hardware mutex `g_canHwMutex` through `CanHwGuard`. The CAN
  core takes the same mutex around its MCP/TWAI access. This keeps normal
  operation on the CAN core while keeping existing test pages safe.

## 5. Battery voltage from the captures

Capture used: `EsparWebController/captures/firefly250kheat70heat75offheat.asc`
(250k Firefly RV-C bus).

RV-C DGN `0x1FFFD` is `DC_SOURCE_STATUS_1`. Bytes 2-3 are DC voltage, uint16
little-endian, scale 0.05 V per step. Bytes 0-1 are instance and device
priority (120 = battery SOC/BMS device, 20 = voltmeter). The capture has three
sources:

| Source address | Device priority | Bytes 2-3 (hex) | Raw (LE) | Voltage |
|---|---|---|---|---|
| `0x9A` (Firefly panel) | 20 (voltmeter) | `FB 00` | 251 | 12.55 V |
| `0xAF` (battery device) | 120 (battery/SOC) | `FC 00` | 252 | 12.60 V |
| `0x46` (other DC source) | 120 | `34 04` | 1076 | 53.80 V |

The firmware accepts only 12 V-system readings (6.00 to 18.00 V, raw 120 to
360), so the `0x46` 53.8 V source is rejected. It prefers priority 120
(`0xAF`, 12.60 V) and uses a 12 V-range priority-20 source (`0x9A`, 12.55 V)
only as a fallback. This value is read-only and is not used by the bridge.

**Van battery note (user, 2026-12-29):** this van has two different batteries
plus solar. The 12 V battery is the chassis battery. The 53 V battery is the
house battery. Tracking both batteries and solar is deferred to later work.
For that later work, the `0x46` 53.8 V source is the house battery and must not
stay rejected; the firmware will need separate 12 V chassis and 53 V house
fields and solar data. The `/api/battery` decoder still accepts only the 12 V chassis
range (6-18 V) and rejects the 53.8 V house source. The new `/api/dc` path
(added 2026-12-31) decodes the 53.7-53.8 V house source separately.

Capture reference examples:
- `0x19FFFD9A` data `B1 14 FB 00 FF FF FF FF` -> `FB 00` -> 251 x 0.05 = 12.55 V.
- `0x19FFFDAF` data `A1 78 FC 00 AF 94 35 77` -> `FC 00` -> 252 x 0.05 = 12.60 V.

## 6. Web API path (read-only)

Base address on the bridge access point: `http://192.168.4.1/`

- `GET /api/battery` — read-only JSON with the 12 V battery voltage.
- `GET /api/temperature` — read-only JSON with DS18B20, Firefly ambient, and
  Firefly setpoint.
- `GET /api/dc` — read-only JSON with five detailed DC values: `1FFFD` house
  battery voltage/current, `1FFFC` SOC/temperature, `0FF83` BMS-reported
  charger, `1FEA3` charger measured output, and `1FEE8` inverter DC input.
  Each includes source address, CAN ID, raw payload, age, updates, decode
  formula, meaning, confidence, and caveats.
- `GET /api` — HTML API page that shows the 12 V battery, DS18B20, Firefly
  ambient, Firefly setpoint, and the five DC values, with links to the JSON
  paths. The Home page has an **Open API Page** button.
- Existing read-only paths: `/api/status`, `/api/errlog`, `/api/settings`.

Example: `http://192.168.4.1/api/battery`

```json
{
  "ok": true,
  "batteryVoltage": 12.60,
  "unit": "V",
  "raw": 252,
  "scale": 0.05,
  "dgn": "1FFFD",
  "sourceAddress": "AF",
  "sourcePriority": 120,
  "ageMs": 340,
  "updates": 12,
  "readOnly": true
}
```

Before any frame arrives, the response is
`{"ok":false,"batteryVoltage":null,"unit":"V","dgn":"1FFFD","readOnly":true,"msg":"No battery voltage frame received yet"}`.

## 7. Suggestions for this configuration

1. Keep the shared table in RAM. If persistence is needed across reboots,
   save a small snapshot (not every frame) to NVS or LittleFS at a low rate
   (for example on change or every 60 s).
2. Grow the shared table into a named variable list (battery voltage first,
   then tank levels, temperatures, etc.) with a version/sequence number.
   External readers can ask for one value or the whole list.
3. For Bluetooth, use BLE GATT or a serial-over-BT module on the app core.
   It can read the same shared table or call the same read-only JSON path.
   Intermittent queries fit a small key/value table well.
4. Keep a bounded ring size and report drop counts in `/api/status` or a new
   `/api/candata` page. The current rings are 128 (250k) and 64 (500k).
5. Add a CAN core heartbeat/watchdog counter in the shared table. The app
   core can show an error if the CAN task stops updating.
6. Check TX timing on real hardware (wake burst 0x60D and OEM command group
   spacing). The app core now queues TX frames and the CAN core drains them.
7. Consider moving the timing-critical OEM scheduler to the CAN core later if
   measurements show cross-core queue delay is too high.
8. Add more 250k DGNs to `canDgnIsInteresting()` as needed. Each new data point
   can have a small decoder in the CAN core and read-only API path.
8a. Later (noted 2026-12-29): track the 12 V chassis battery, the 53 V house
   battery, and solar together in the shared table and API. The current 12 V
   decoder rejects the 53.8 V house source on purpose for now; add a separate
   house-battery/solar decode path when this work starts.
9. Keep the EasyStart Pro disconnected from the 500k bus for real tests, as
   before.
10. Done (added 2026-12-31): the wireless switch on `D35` (`GPIO 35`,
    input-only, external 10 kΩ pull-up to `3V3`, switch to `GND`) is in the
    firmware. `D35` HIGH = BLE and Wi-Fi ON; LOW = both OFF (logic reversed 2027-01-01). Read at boot and
    every 5 s; OFF stops BLE and Wi-Fi, ON restarts BLE and the saved Wi-Fi
    state. Compiled only, not flashed yet. See `WIRING_ESP32_32E.md` section 2e.

## 8. Progress and change log

- 2026-12-31 (compiled only, not flashed): added the `D35` wireless master
  switch (BLE + Wi-Fi on/off together, 5 s poll), saved AP password in NVS
  with a Settings page field (8-63 chars) separate from the saved BLE pair
  code, and ported the BLE layer from the core 4.0.0 `<BLE.h>` API to the
  classic `BLEDevice` API so it builds on this PC with esp32 core 3.3.12.
  `wifiOn`/`wirelessSwitchOn` added to `/api/status` and BLE status JSON.
- 2026-12-31 (compiled only, not flashed): added `GET /api/dc` and the five
  DC cards on `/api` for `1FFFD` house battery, `1FFFC` SOC/temperature,
  `0FF83` BMS-reported charger, `1FEA3` charger measured output, and `1FEE8`
  inverter DC input. The CAN task stores snapshots in `SharedCanFile`
  (`ApiDcSnapshot`). Compile PASS: flash 1,171,976 bytes (89%), RAM 68,816
  bytes (21%). Not flashed and not viewed in a browser.
- 2026-12-31: core fix flashed to COM9 (boot 34) and verified with heat ON. `build_opt.h` sets `ARDUINO_RUNNING_CORE=0`; CAN task moved to core 1 priority 10; `vTaskDelay(1)` replaced by `taskYIELD()`; SPI probe now tries 1 MHz first and boot confirms 1,000,000 Hz; MCP2515 250k RX drain is first; TWAI TX is non-blocking (`xQueuePeek` + `twai_transmit(&m, 0)`, max 8 per loop). Compile PASS: flash 1,158,936 bytes (88%), RAM 68,720 bytes (20%). Verified: `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`, `heaterState=0x09`, `txFailed=0`, `CANCORE core=1`; stable heat run `rx250All=35398`, `tx500=8482`; CANable 250k room frames 14-16 per 15 s, max gap 2.015 s. Full notes in `CORE_FIX_2026-12-31_RX_OVERFLOW.md`. 250k capture catalog saved in `250K_RVC_FRAME_CATALOG.csv`.
- 2026-12-29: added `SharedCanFile` RAM data file with 250k/500k rings,
  counters, battery fields, TWAI status snapshot, spinlock, and helper
  push/pop functions.
- 2026-12-29: added `canCoreTask` pinned to core 0. It handles TWAI TX queue,
  TWAI RX, MCP2515 accept-all RX with software DGN filter, MCP2515 error flag
  snapshot, and MCP2515 TX requests. Started with `canCoreStart()` in setup.
- 2026-12-29: app core `pollFireflyMcp2515()` now drains the shared 250k ring;
  `receiveFireflyFrames()` drains the shared 500k ring. Existing decode,
  bridge rules, UI, and logging are kept.
- 2026-12-29: replaced direct TWAI TX/status/clear calls on the app core with
  `canCoreTwaiTransmit()`, `canCoreTwaiGetStatus()`, `canCoreTwaiClearTx()`.
  Firefly heat OFF TX now uses `canCoreMcpSendFrame()`.
- 2026-12-29: MCP2515 hardware filters removed. `mcpInitAny()`/`mcpInitOn()`
  always configure accept-all; the CAN core filters in software. UI labels
  updated to say "software filter active; hardware accept-all".
- 2026-12-29: added recursive hardware mutex and `CanHwGuard` for MCP/TWAI
  config, tests, loopback, and resets so the CAN core and test commands do not
  hit the hardware at the same time.
- 2026-12-29: added battery voltage decode from DGN `0x1FFFD` (bytes 2-3,
  little-endian, x 0.05 V, 12 V range only, prefer priority 120). Not used by
  bridge logic.
- 2026-12-29: added `/api/battery` (read-only JSON), `/api` HTML API page, and
  Home page button. Documented the path above.
- 2026-12-29: compile PASS for ESP32-DevKit-32E: flash 1135628 bytes (86%) of
  1310720; RAM 68624 bytes (20%) of 327680. **Not flashed. Not hardware tested.**
- 2026-12-29: added serial test commands for all new changes and kept all old
  tests. New commands: `CANCORE` (`CANFILE`, `SHARED`), `CANFILETEST [seconds]`
  (`SHAREDTEST`, `CANCORETEST`), `BATTERY` (`BATT`), `BATTERYTEST`,
  `SOFTFILTERTEST` (`FILTERTEST`, `CANFILTERTEST`), `TXQUEUE` (`QUEUE`),
  `TXQUEUETEST` (TX), `MCPTX` (`MCPTX_TEST`, `FFOFF_TEST`; TX), and `TESTLIST`
  (`SERIALTEST`) which prints the ordered list: simple shared-file checks first,
  then all old tests. Added shared counters in `SharedCanFile` (`CanCoreStats`,
  `sharedCanGetStats`) for loops/core, ring queued/popped/dropped, TWAI TX
  queued/sent/drops, and MCP TX request/ok/fail. `SELFTEST` extended with
  battery decode/priority, software filter, ring size, and dual-core handle
  checks. Docs updated: `SERIAL_TESTING.md`, `SERIAL_BUS_TEST_PLAN.md` (new
  Stage 0b), `README.md`. Compile PASS for `esp32:esp32:esp32`: flash 1146376
  bytes (87%) of 1310720; RAM 68672 bytes (20%) of 327680. **Not flashed. Not
  hardware tested.**
- 2026-12-29: van battery note added (user): 12 V = chassis battery, 53 V =
  house battery, two batteries plus solar to be tracked later. No code change.
  See section 9.
- 2026-12-29: TXS0108E channel order changed (user request): INT `D18-A8/B8`,
  SCK `D19-A7/B7`, MOSI `D21-A6/B6`, MISO `D22-A5/B5`, CS `D23-A4/B4`;
  `A1`-`A3`/`B1`-`B3` spare. GPIO pins unchanged. Comment-only sketch change;
  not built again. Wiring guide rule added: 3.3 V stays on A, 5 V stays on B
  (VCCA ≤ VCCB, VCCA max 3.6 V).
- 2026-12-30: added serial-only DS18B20 probe command `DS18B20` (alias `TEMP_SENSOR`) on `D27` (GPIO 27), using `#include <OneWire.h>` and the installed OneWire library. It scans the 1-Wire bus, checks the ROM CRC, starts a conversion, and prints each sensor's temperature in C and F. Compile PASS: flash 1149640 bytes (87%), RAM 68672 bytes (20%). Reflashed COM9 PASS. Result: one sensor ROM `28FFEAEAB21605F7`, family `0x28`, raw 401, **25.06 C (77.11 F)**, PASS. `MCP LOOPBACK` PASS again (id `0x19FFE098`, data `DEADBEEF`). No web page and no CAN TX; not used by bridge logic.
- 2026-12-30 (flashed COM9): `serviceDs18b20()` samples D27 in `loop()` and caches C/F plus the heater room word. New `OEM_HEAT_DS [F]` test (aliases `oem_ds`, `oem_heat_ts`) uses the DS18B20 as heat-test ambient instead of the Firefly, with a new `/test-500k` button that uses the existing Setpoint box. New `GET /api/temperature` JSON and `/api` page show DS18B20, Firefly ambient, and Firefly setpoint. Compile PASS: flash 1157616 bytes (88%), RAM 68720 bytes (20%). Flashed COM9 PASS. No-TX serial test 49/49 pass; `DS18B20` probe PASS (27.75 C). Heat run, UI button, and API page not checked yet.
- 2026-12-30: flashed to the 32E board on COM9 after user said "Flash it and run a test" (compile PASS, flash 1146392 bytes 87%, RAM 68672 bytes 20%, upload and hash verify PASS). No-TX serial test script: 47 passed, 0 failed (`SELFTEST` 48/0, `MCP LOOPBACK` PASS, `MCP TEST` PASS at 100000 Hz SPI, attempts=59 recoveries=0). `CANCORE`: CAN task running on core 0, loops advancing, software filter 6 DGNs + 1FFFD, MCP accept-all. `BATTERYTEST`, `SOFTFILTERTEST`, `TXQUEUE`, `TESTLIST` PASS. `CANFILETEST 3` FAIL because no CAN frames came in (the 250k bus was silent, `LISTEN250KF` saw 0 frames). No TX test run. Boot log not captured through DTR reset. Fixed old message patterns in `test_serial.ps1` (TEST HEAT block text, MCP TEST block text, and STOP_ALL before LISTEN250K).
- 2026-12-30: TWAI TX/RX GPIO fix confirmed on the bus. A standalone TWAI
  listen-only sketch received about 270 heater frames in 5 s with `TX=26, RX=25`
  and 0 frames with `TX=25, RX=26`. `Buffy-bridge32E.ino` now uses
  `FIREFLY_TWAI_TX_PIN 26` (D26 -> SN65HVD230 CTX) and `FIREFLY_TWAI_RX_PIN 25`
  (D25 <- SN65HVD230 CRX). Added serial command `PINLOOP` (aliases `pin_loop`,
  `twai_loop`, `d25d26`) to drive D25 and read D26 through a jumper, then restore
  TWAI. Direct D25-D26 jumper test passed with 0 mismatches. Compile PASS: flash
  1158612 bytes (88%), RAM 68720 bytes (20%). Reflashed COM9 PASS. `LISTEN500`
  read-only test heard heater frames: 291 frames in 10 s, heater status age
  63 ms, heartbeat age 24 ms, `heaterState=0x21`, `twaiErr=0`, `tx500=0`. Docs
  updated: `WIRING_ESP32_32E.md`, `README.md`, `BUILD_ESP32_32E.md`,
  `SERIAL_TESTING.md`, `SERIAL_BUS_TEST_PLAN.md`, `USER_GUIDE.md`,
  `COMPUTER_TRANSFER_BUFFY.md`, and this file. TX and heat tests are still
  pending.
- 2026-12-30: wireless switch note added (user): switch on `D35` with an
  external 10 kΩ pull-up to `3V3` and switch to `GND`; `D35` HIGH = wireless ON (logic reversed 2027-01-01).
  Saved as todo only. No code change. See section 7 item 10 and
  `WIRING_ESP32_32E.md` section 2e.
- 2026-12-29: reference pictures added in `Buffy-bridge32E/`:
  `esp32-s32e.png`, `TXS0108E.png`, `MCP2515.png` (committed). All 32E notes
  updated (README, BUILD, WIRING, SERIAL_TESTING, SERIAL_BUS_TEST_PLAN,
  USER_GUIDE, this file, `COMPUTER_TRANSFER_BUFFY.md`).

## 9. Deferred: chassis battery, house battery, and solar (noted 2026-12-29)

The user noted that this van has two different batteries and solar. The 12 V
battery is the chassis battery. The 53 V battery is the house battery. The `/api/battery` decoder decodes only the 12 V chassis battery (6-18 V) and
rejects the 53.8 V house battery source (`0x46`). The new `/api/dc` path
(2026-12-31) adds a separate read-only house battery decode. Later work will
track both batteries and solar together.

## 10. Not verified yet

- New serial tests on the real 32E board (`CANCORE`, `CANFILETEST`,
  `BATTERY`, `BATTERYTEST`, `SOFTFILTERTEST`, `TXQUEUE`, `TXQUEUETEST`,
  `MCPTX`, `TESTLIST`). Compile only so far.
- Dual-core operation on the real 32E board.
- Boot log and task start message.
- MCP2515 accept-all RX and software filter behavior on real 250k traffic.
- TWAI TX queue timing on real 500k traffic (heartbeat, command group, wake burst).
- `/api` page, `/api/battery`, and new `/api/dc` JSON on a browser/curl.
- Battery voltage and new DC values on the real bus (capture decode only so far).
- MCP loopback/test and reset paths with the new hardware mutex.
- 250k listen pages with software filtering.
