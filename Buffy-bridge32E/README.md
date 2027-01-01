# Buffy-Bridge 32E

ESP32-DevKit-32E V2.0 (ESP32-WROOM-32E, dual-core 240 MHz) + MCP2515 (250k
Firefly, normal mode accept-all with software filter; one Firefly heat OFF frame only
after a LIVE heater failure, Rule 21) + TWAI (500k heater, normal mode via
SN65HVD230) bridge controller.

This folder is a copy of `Buffy-bridgeV2/` for the new 30-pin ESP32-32E board.
Firmware logic is the same as V2. The board pin map is different; see
`WIRING_ESP32_32E.md` for the full wiring guide and `BUILD_ESP32_32E.md` for
the Arduino IDE settings. The old S3 pin map does not fit this board.

User guide: `USER_GUIDE.md` (plain-language guide for people using the bridge).

Reference images in this folder: `esp32-s32e.png` (board pin labels),
`TXS0108E.png` (level shifter pin labels), `MCP2515.png` (module pin labels).

**Van note (2026-12-29):** the van has two batteries plus solar. The 12 V
battery is the chassis battery. The 53 V battery is the house battery. The
current battery decode reads only the 12 V chassis battery and rejects the
53.8 V house source on purpose. Tracking both batteries and solar is deferred to
later work. See `DUAL_CORE_AND_BATTERY_VOLTAGE.md` section 9.

**Wireless switch (2026-12-31, added to firmware):** a switch on `D35`
(`GPIO 35`) with an external 10 kΩ pull-up to `3V3` and the switch to `GND`.
`D35` HIGH (switch open) = BLE and Wi-Fi ON. `D35` LOW (switch closed) = both
OFF. Logic reversed 2027-01-01. The firmware reads `D35` at boot and every 5 seconds. OFF stops BLE and
Wi-Fi; ON restarts BLE and the saved Wi-Fi state. See `WIRING_ESP32_32E.md`
section 2e. Compiled only on 2026-12-31, not flashed yet.

History: `Buffy-bridge/` is the frozen 2nd tier success baseline and a copy of
`Kilo-bridge-2ndtry/`. `Buffy-bridgeV2/` is the active S3 project. The notes
below include the S3 test history that this project was copied from.

## Sketch layout

- Arduino IDE needs the sketch folder and `.ino` to share one name:
  `Buffy-bridge32E/Buffy-bridge32E.ino`.
- HTML pages are embedded in the `.ino`; `mockups/` holds static previews
  (ignored by Arduino IDE).
- Do not nest one sketch folder inside another (see `SKETCH_CONVENTIONS.md`).

## Build

- Board: **ESP32 Dev Module** (`esp32:esp32:esp32`, classic ESP32, no PSRAM).
  Flash 4MB, CPU 240 MHz, PSRAM Disabled. The board uses a CH340G USB-UART
  chip on UART0; select its COM port.
- Libraries: `autowp/autowp-mcp2515@1.3.1` and `h2zero/NimBLE-Arduino@2.6.1` (BLE GATT; install with Library Manager or `arduino-cli lib install "NimBLE-Arduino@2.6.1"`).
- Upload speed 115200; close every serial monitor before flashing.
- Build marker (boot banner, serial `KILOVER`, web `/api/action?cmd=kilover`):
  `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`

Flashed build 2026-12-26 (notify LED on `notify_pin = 2` + error ids 16-23 + multi-error sequencing + flash rate setting): S3 flash 1107907 bytes (84%), RAM 63828 bytes (19%); C3 flash 1211541 bytes (92%), RAM 55160 bytes (16%). Both compile PASS. **The S3 on COM5 was flashed on 2026-12-26 after user said "flash it": upload PASS, hash verify PASS, hard reset, boot log OK (`KILOVER v6 ...`, AP URL, TWAI ready, ERRLOG boot 29, heap 247272).** Settings UI and LED behavior are not tested or viewed on hardware. C3 is compiled only, not flashed.

Latest flashed build on 2026-12-25 (after Rule 21, the 500k heat-test fix, setpoint
clamp removal, all-setpoint range check 41-100 F, test page step buttons,
OOR test input reset popup, and unlimited `listen500` with manual stop):
ESP32-S3 flash 1097907 bytes (83%), RAM 63724 bytes (19%); ESP32-C3 flash
1200667 bytes (91%), RAM 55040 bytes (16%). Both compile PASS. **The S3 build at commit `1b719dc` was flashed to COM5 on
2026-12-25: upload PASS, hash verify PASS, hard reset, boot log OK (`KILOVER
v6 ...`/AP URL/TWAI ready).** The listen500 unlimited change, all-setpoint
check and new UI behavior are not heat-tested on hardware yet, and the new UI
was not viewed. The C3 is not flashed. The previous Buffy-bridge S3 build
(OEM start heat test) was 1089799 bytes (83%), RAM 63700 bytes (19%) and was
flashed on 2026-12-25. On 2026-12-25 `OEM_HEAT 75 65` listened 2 s on a
silent bus, sent the wake burst, and the heater reported HEATING 0x09 (fault
0x00); the test was left running. **This test is the proven standard for
starting heat (user, 2026-12-25).** Also added `OEM heat with FF ambient`
(`oem_heat_ff [F]`, flashed to S3 COM5 at `5946a0b`, not tested on the heater yet): same OEM start sequence, but it
uses the Setpoint °F box only and reads live Firefly ambient from the 250k bus.
It listens 2 s and fails to start with a UI popup if no Firefly ambient is
available. The old Fake ambient box is shared by Test Live HEAT and OEM start
heat. Use its frames, order and timing as the
reference for the bridge and all heat tests; do not change it without a new
real-heater test. Known deviation: the wake burst sent 6
frames in 90 ms, not the OEM 327 flat-out frames (TWAI TX queue fed once per
loop). STOP_ALL marker path not tested yet. Error frames: `twaiErr=339`
(bus error count) was flat at 339 during the heat run; `twaiMiss=0`,
`txFailed=0`, `rxOverflows=0`, `noAckSeq=0`, `errTotal=0`, fault 0. The 339
likely came from the wake burst on the still-silent heater; not isolated yet.
The ESP32-C3 bench was serial-tested earlier at commit `c6199f8` (filter PASS,
NORMAL mode, loopback PASS, no-ACK print); see
`COMPUTER_TRANSFER_BUFFY.md` for the test plan. Next: real-heater tests on
the 500k bus and the heat test button (S3 holds `1b719dc`), plus the remaining
Firefly tests (`T-6 Furnace OFF`, panel-style ON/setpoint).

### Why the 2026-12-25 review changes

- **Safety first at stop:** `STOP_BRIDGE` sends OFF when the heater may be
  running, and the popup makes the silent option explicit. `STOP_BRIDGE_SILENT`
  is manual-only because the heater may keep running. `RESET_PASSIVE` cancels
  at once with no OFF, so the docs warn to stop the heater first.
- **Fresh data only:** GO LIVE clears old Firefly values; `test_heat` needs a
  fresh HEAT report; setpoint age 120 s only blocks starting heat, not steady
  heating. This avoids stale data causing an unwanted start or stop.
- **No fighting tests:** one guard blocks a new test while another run/stop or
  MCP test/listen/Force OFF is active, and shows a modal that says what is
  running.
- **Clean chip state:** every stop resets the MCP2515 to Configuration mode
  (no RX/ACK/TX), so old bus frames cannot leak into the next test.
- **No needless work:** a setpoint that returns to the active value cancels
  the 30 s hold; idle sleep wake restarts the OFF gap so wake starts with OFF.
- **Never store clear-text passwords:** settings JSON returns only `ssid` and
  `msg`; NVS stores only `ap_ssid`; passphrase is compile-time in RAM only.
- **Correct records:** error log keeps per-boot entries and saves only on a
  change; `CLEAR_FRAMES` clears all three frame lists; `HELLO`/`HEAT` report the
  real result; `STATUS` adds `noAckSeq`; the test runner collects serial output
  continuously and waits for idle before reset. Dead external cooling code was
  removed because it was unused. Full item list and reasons: section 1 of
  `COMPUTER_TRANSFER_BUFFY.md`.

## Architecture

TWAI pin fix + 500k listen confirmed (2026-12-30): the working wiring is `D26 -> CTX` (TX = GPIO 26) and `D25 <- CRX` (RX = GPIO 25). A listen-only test heard heater frames (about 270 in 5 s; `LISTEN500` later heard 291 in 10 s with `heaterState=0x21`, `twaiErr=0`, `tx500=0`). The `PINLOOP` D25-D26 jumper test passed. The 2026-12-31 core fix was verified with heat ON (see `CORE_FIX_2026-12-31_RX_OVERFLOW.md`). Web page tests are still pending.

Dual-core split (updated 2026-12-31): `canCoreTask` runs on **core 1 at priority 10** and owns both CAN buses at runtime. The Arduino `loop()` runs on **core 0** via `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`): web, Wi-Fi, serial, UI, bridge rules, heating logic, notify LED, and error log. The CAN core drains MCP2515 250k RX first, applies the software filter, updates the shared RAM data file (`SharedCanFile`), and sends queued TWAI frames without blocking (`xQueuePeek` + `twai_transmit(&m, 0)`, max 8 per loop). MCP2515 SPI probes **1,000,000 Hz first** (boot confirms 1 MHz), then 500 kHz, 100 kHz, and 10 MHz fallback. `vTaskDelay(1)` is replaced by `taskYIELD()`. The old split (CAN on core 0, app on core 1) and 100 kHz-first probe caused rare RX overflow and room-timeout errors during heat; see `CORE_FIX_2026-12-31_RX_OVERFLOW.md`. Full method and API details: `DUAL_CORE_AND_BATTERY_VOLTAGE.md`.

| Bus | Controller | Mode | Pins | Purpose |
|-----|-----------|------|------|---------|
| 250k | MCP2515 (SPI) | Normal accept-all (no hardware filters; CAN core software filter; sends one Firefly panel-style heat OFF frame on LIVE heater failure, Rule 21) | INT=18, SCK=19, MOSI=21, MISO=22, CS=23 | Firefly extended frames (ambient, mode, setpoint, cooling) and battery voltage DGN `1FFFD` |
| 500k | TWAI (internal) | Normal | TX=26, RX=25 via SN65HVD230 (confirmed 2026-12-30: D26 to CTX, D25 to CRX) | Heater standard frames (0x2C4 status, 0x625 alive, 0x54/0x60D TX) |

## Web Pages

- `/` — Home: status grid + nav to all sub-pages
- `/bridge` — Bridge UI: heater status, firefly status, telemetry, commissioning steps, recent frames; GO LIVE / STOP LIVE only
- `/test-250k` — 250k Firefly test: common top bar with **Stop all tests** and the Bridge ON/OFF button, then Run MCP Test, loopback, Listen filtered/listen all. Results show in the command box, MCP result box, and Last Test Result (`testResult250k`).
- `/test-500k` — 500k heater test: common top bar with **Stop all tests** and the Bridge ON/OFF button, then Listen 500k only (no TX, runs until Stop all tests), Test Live HEAT, **OEM start heat**, Heat OFF (send OFF frame), Send heartbeat wakeup, Send wake burst (87 ms 0x60D burst), **temp-only-bridge** (a test too). Every test shows a plain-sentence PASS/FAIL in Last Test Result (`lastTestMsg`). **All heat tests now use the proven OEM start path (2026-12-25 fix):** `Test Live HEAT`, serial `HEAT`, **OEM start heat** (`oem_heat [F] [AMB]`) and **OEM heat with FF ambient** (`oem_heat_ff [F]`) share `beginOemHeatRun()` / `serviceOemHeat()`. Each listens 2 s on 500k with no TX; if the bus is silent it sends the OEM 87 ms 0x60D cold-start wake burst, then the OEM microsecond rhythm (100 ms heartbeat, 200 ms HEAT command group 09 05, 0x65 status burst, 4 config groups 150 ms apart from about 2 s). If the bus is active it skips the wake burst. Only the setpoint and ambient source differ (fake ambient box or live Firefly ambient). The old queued path with 3 ms/4 ms timing and no cold-start wake is no longer used for any heat test. A manual heat test is a test, not LIVE, so bridge rules (fresh heater status, plain IDLE, settle, holds) do not block it; fake ambient or fresh Firefly ambient is needed. `burst500` sends the cold-start 10 78 burst when the heater is silent and listens 1.5 s for the wake response (`0x2C4`/`0x625`). `wake500` sends one cold-start wake frame (`0D 10 78 AC 0A 20 70 00`). The Test setpoint box is limited to the OEM controller range 41-100 F; serial test commands reject a setpoint or fake ambient outside 41-100 F with a plain message and no TX. ▲/▼ buttons beside the Setpoint °F and Fake ambient °F boxes step each value by 1 °F inside its limits (Setpoint 41-100 F, Fake ambient 41-100 F). If the user types an out-of-range value, it is reset to the min or max and a popup note says the old value and the reset value; serial test values still reject OOR with no TX. Every Firefly setpoint is also checked against 41-100 F; an out-of-range Firefly value is rejected and logged, not clamped.
- Test gating: while a test or stop sequence runs (`mcpTestActive`, `mcpListening`, `listen500`, `heatTestRunning`, `stopping`), only Stop all tests stays enabled (plus Heat OFF while live heat runs on the 500k page). While the bridge is LIVE, all test buttons and Stop all tests are disabled and greyed out. When the bridge is stopped, they are enabled and back to normal color.
- Bridge ON/OFF: Home, Bridge and both test pages use the same button labels and states: **GO LIVE** (green) when stopped, **STOP LIVE BRIDGE** (red) when LIVE, with the same STOP LIVE popup. Stop all tests is common on both test pages and sends no frame for non-heat tests.
- **FORCE HEATER OFF** is an emergency button on the Bridge page, not a test. It is excluded from all test rules: it stays enabled while LIVE and during tests, and test gating never blocks it.
- Two stop versions: **Stop all tests** stops any test, and **STOP LIVE** stops the LIVE bridge. Other stop-like choices (silent choice in the STOP LIVE popup, FORCE HEATER OFF, GO LIVE's stop-heat-test choice, Heat OFF command, old serial names) are explained in Rule 15 of `BRIDGE_RULES.md`.
- Stop behavior: Stop all works on every test (old, new, and later ones). For a heat test it sends OFF + heartbeat until the heater reports plain IDLE (7 min limit); other tests stop with no frame, including `listen500`. If an OFF shutdown or FORCE OFF is already running, Stop all keeps that safety shutdown running and says so; `STOP_BRIDGE_SILENT` stops at once with no frame. The old Yes/No popup is removed. The four pages' STOP LIVE buttons open a 3-choice popup (Cancel / Stop silently (NO OFF) / Stop + send OFF) when the heater may be running; `STOP_BRIDGE` is the command and `STOP_BRIDGE_SILENT` is manual-only.
- "No frame ACK": every 500k test frame sent outside LIVE is ACK-checked in `pumpTx()` (4 ms wait). A missing ACK shows the common popup titled "No frame ACK" on `/test-500k` and prints `[NO ACK] ...` on serial, but the frame is still sent. Status JSON field `noAckSeq`. LIVE traffic is not checked; `mcp_loopback` is internal loopback (no ACK). The `burst500` test sends 0x60D flat out for 87 ms with no OFF/config/heat, then checks the TWAI counters for the whole burst; no ACK raises `noAckSeq` and shows FAIL.
- Status JSON flag fields (`liveMode`, `debugMode`, `roomFresh`, `stopping`, `heatTestRunning`, `mcpTestActive`, `mcpListening`, `mcpTestOk`, `lastTestOk`, `cool`, `coolSim`, `bussesOk`) are sent as `"true"`/`"false"` strings, because the pages compare `=== 'true'`.
- `/mcp-safety` — MCP2515 bus safety page: Normal vs Listen-Only mode, ACK
  behavior, error frames, counters, and what to check if errors rise
- `/api` — read-only API page: shows 12 V battery voltage, DS18B20 temperature (D27), Firefly ambient, Firefly setpoint, and five Lithionics DC values (house battery, SOC, BMS charger, charger output, inverter input), with links to `/api/battery`, `/api/temperature`, and `/api/dc` (Home has an **Open API Page** button)
- `/api/battery` — read-only JSON battery voltage from 250k RV-C DGN `1FFFD` (DC_SOURCE_STATUS_1, bytes 2-3, x 0.05 V). Not used by bridge logic. Example: `http://192.168.4.1/api/battery`
- `/api/temperature` — read-only JSON with DS18B20 temperature (C/F, fresh flag, age, ROM), Firefly ambient, and Firefly setpoint. Added 2026-12-30; included in the current 2026-12-31 build.
- `/api/dc` — read-only JSON with five detailed DC values: `1FFFD` house battery, `1FFFC` SOC/temperature, `0FF83` BMS-reported charger, `1FEA3` charger measured output, and `1FEE8` inverter DC input. Each includes source address, CAN ID, raw payload, age, updates, decode formula, meaning, confidence, and caveats. Added 2026-12-31; compiled only, not flashed yet.
- `/settings` — AP SSID (saved to NVS), AP Password (8-63 printable ASCII characters, saved in NVS `bridge`/`ap_pass`, leave empty to keep the current one, never shown or returned by an API), Notify LED flash rate (0.1-5.0 s, default 0.5 s, saved in NVS `bridge`/`led_rate`), BLE Pair Code (6 digits, saved in NVS `bridge`/`ble_code`, default `222333`), Debug ON/OFF. Changing the AP name or AP password restarts the AP and disconnects clients. Changing the BLE pair code clears the last paired phone. Reset restores the default AP name, AP password `abcdefgh`, and BLE pair code `222333`.
- BLE GATT server (NimBLE-Arduino 2.6.1 on esp32 core 3.3.12; replaces the heavy Bluedroid stack to save RAM): device name `Buffy-Bridge-32E`, service `6f1a0001-7d3b-4c2e-9b41-425546465900`; four open READ+NOTIFY JSON characteristics (status, battery, temperature, DC) refreshed every 1 s, and one secure READ+WRITE control characteristic `6f1a0006-...` that accepts only `wifi on` / `wifi off` and needs a paired phone. BLE cannot send CAN frames or change bridge/heater state. D35 switch stops BLE when OFF. See `BUILD_ESP32_32E.md` and `COMPUTER_TRANSFER_BUFFY.md`.
  vertically, saved to NVS, default ON, `Cache-Control: no-store`
- `/debug` — Serial debug placeholder

## Serial Commands

`HELLO`, `HEAT`, `OFF`, `STOP_BRIDGE`, `STOP_BRIDGE_SILENT`, `STATUS`, `FRAMES 250K`, `GO LIVE`,
`DEBUG ON/OFF`, `hb500`, `wake500`, `burst500`, `listen500`, `test_off`, `test_heat`, `oem_heat` (alias `oem_start_heat`), `temp-only-bridge`,
`listen250k`, `listen250kf`, `mcp_test`, `mcp_loopback`, `stop_all`,
`stop_all_and_off`, `step_next`, `step_prev`, `clear_frames`, `reset_passive`,
`errlog_clear`, `sim_cooling on/off`, `help`, `KILOVER`

New dual-core / shared-file / battery test commands (2026-12-29; start simple,
then old tests; `TESTLIST` prints the ordered list):
`CANCORE` (aliases `CANFILE`, `SHARED`), `CANFILETEST [seconds]` (aliases
`SHAREDTEST`, `CANCORETEST`), `BATTERY` (alias `BATT`), `BATTERYTEST`,
`SOFTFILTERTEST` (aliases `FILTERTEST`, `CANFILTERTEST`), `TXQUEUE` (alias
`QUEUE`), `TXQUEUETEST` (TX), `MCPTX` (aliases `MCPTX_TEST`, `FFOFF_TEST`; TX),
`TESTLIST` (alias `SERIALTEST`).

Manual-only commands (no web button): `step_next`, `step_prev`, `clear_frames`,
`reset_passive`, `errlog_clear`, `sim_cooling`, `hb500`, `test_off`,
`stop_all_and_off`, `hello`, `heat`, `off`, `txqueuetest`, `mcptx`.

`RESET_PASSIVE` is a hard reset to passive listen. It cancels a run or stop at
once and sends **no OFF frames**. Use `STOP_BRIDGE` or `FORCE_OFF` when the heater may
be running and OFF is needed. Old command names (`RESET`, `CLEAR`, `NEXT`,
`PREV`, `ERRCLEAR`, `TEST COOL`) still work.

Debug mode defaults **ON** and is saved in NVS (`PREFS_KEY_DEBUG`). When DEBUG is ON, results of tests and commands started from the web UI also print on serial (`[SERIAL] ok=...`, `[TEST ...]`, `[STOP ALL]`, `[STOP BRIDGE]`, `[WEB LOOPBACK]`), so one serial monitor sees every test result. When DEBUG is OFF, web-triggered commands do not print to serial; serial test/status commands stay blocked.

## temp-only-bridge

Forwards 250k Firefly ambient temp (from MCP2515) to 500k heater room bytes in
a 0x54 frame via TWAI. Does **not** start heat. Blocked if ambient is stale.
It is a test: disabled and greyed while LIVE, enabled when stopped, and
**Stop all tests** cancels a queued frame too.

## LIVE heater failure rule (Rule 21)

When LIVE and the Firefly asks for HEAT, the bridge watches the start attempt.
It waits up to 4 minutes for the heater to report HEATING (`0x09`), so the
heater can try several starts. A heater fault must last 15 seconds to count.
After HEATING was seen, normal setpoint idle is not a failure; a 15 second
fault or a 4 minute heater status loss ends the request.

On give-up it stops HEAT, sends the proven Firefly panel-style OFF frame on
250k (`0x19FEF99B`, SA `0x9B`, data `81 FF FF FF FF FF FF 01`), logs
`ERR_HEATER_FAULT`/`ERR_HEATER_START_FAIL` and `ERR_FF_HEAT_OFF`, stays LIVE
(no bridge stop or test fault lockout), and blocks new HEAT for 30 seconds.
After 30 seconds a new Firefly HEAT is a brand-new attempt with a full new
4 minute start window. Manual heat tests keep the 90 second rule and the
test fault lockout. Code: `sendFireflyHeatOff()`, `failLiveHeatRequest()`,
`serviceLiveHeatFailure()`. Full text: `BRIDGE_RULES.md` Rule 21.

## Notify LED (Rule 22)

ESP32-DevKit-32E `GPIO 33` (`D33`) is `notify_pin`. Wire: D33 -> 330 Ω
resistor -> red LED anode (long leg); LED cathode (short leg) -> GND. Active
HIGH, about 4 mA. GPIO 2 was used on the old S3 board; GPIO 2 is a strapping
pin on this ESP32 board, so the LED moved to D33.

- No error blink: solid ON when LIVE is healthy; one 200 ms flash every 10 s
  when idle, passive, waiting, or in fault lockout.
- Error blink: flash rate is set on the Settings page (seconds per blink,
  default 0.5 s, range 0.1-5.0 s, saved in NVS `bridge`/`led_rate`). One
  blink is half the rate ON and half OFF (250 ms each at default). One current
  error: gap of 2x the rate (1 s at default) then repeat. More than one
  current error (logged this boot): codes flash in the order first logged,
  oldest first, with a gap of 6x the rate (3 s at default = 3x normal) between
  codes; the full sequence repeats until `ERRLOG_CLEAR` or reboot. Exception:
  the RX overflow blink (code 12) stops after 5 minutes with no new RX
  overflow; the error log entry stays. A new overflow starts it again.
  Codes 1-9 are the old table (1 range, 2 other, 3 heater fault or
  start fail, 4 250k loss, 5 500k issue, 6 test room lost, 7 250k no frames,
  8 room timeout, 9 thermostat timeout). New codes: 10 MCP2515 init failed,
  11 MCP2515 bus error, 12 MCP2515 RX overflow, 13 TWAI 500k init failed,
  14 TWAI 500k reset failed, 15 Wi-Fi AP failed, 16 ESP32 low heap, 17 ESP32
  abnormal reset.
- New error ids 16-23 and hooks are listed in `BRIDGE_RULES.md` Rule 20/22.
  Serial `STATUS` field is `notifyBlinks=` (was `faultLedBlinks=`).
- Wiring: `WIRING_ESP32_32E.md` section 2c. LED meanings in plain words:
  `USER_GUIDE.md` section "Notify LED".

## 250k Listen Buttons (test-250k page + serial)

| UI button | Serial command | Behavior |
|-----------|----------------|----------|
| Listen 250k Filtered (Firefly IDs Only) | `listen250kf` | Full MCP2515 re-init in NORMAL mode with accept-all (hardware filters are off), prints `[MCP FILTER] ACCEPT-ALL masks=0 PASS` and `[MCP MODE] NORMAL`, then listens. The CAN core software-filters 250k frames to the 6 Firefly DGNs (`1FFE2/1FF9C/1FEF9/1FFE0/1FFE3/1FFF9`) plus battery `1FFFD` before placing them in the shared ring. Foreign frames are dropped in software. With `DEBUG ON` each kept frame prints `[LISTEN250KF] id=... dgn=... sa=... dlc=...`. |
| Listen 250k (MCP2515 - RX Only) | `listen250k` | Full re-init in NORMAL mode with accept-all masks=0 and RXF1 extended, prints `[MCP FILTER] ACCEPT-ALL masks=0 PASS`, then listens. Every frame prints `[LISTEN250K] id=... dgn=... sa=... dlc=...` with `DEBUG ON`. |

The bridge stays silent at boot (no MCP2515 polling, no TX) unless the saved NVS
state was `LIVE`, or the operator sends `listen250k`, `listen250kf`, or
`GO LIVE`. `STOP_BRIDGE` (old names `PAUSE`/`STOP`) clears listening state. If the heater may be running (not fresh plain idle), it sends OFF until idle. `STOP_BRIDGE_SILENT` stops at once with no OFF and is manual only. The web STOP LIVE buttons open a popup with the same choices when the heater may be running.

When the bridge is LIVE, tests are blocked until the bridge is stopped.

## Why the filters never worked (v6 root cause)

The MCP2515 datasheet (DS20001801K, section 10.3): **in Listen-Only mode the
chip receives all valid and invalid messages regardless of filters and masks.**
Every earlier sketch configured the filters and then called
`setListenOnlyMode()`. The filters were in the registers but had no effect.

Fix in v6: the 250k MCP2515 runs in **NORMAL mode**. In the 32E dual-core
firmware the hardware filters are removed: the MCP2515 runs accept-all and the
CAN core applies the software filter (`canDgnIsInteresting()`) before storing
frames in the shared RAM ring. The chip only ACKs Firefly frames and sends no
data frames there, except the one proven panel-style Firefly heat OFF frame
after a LIVE heater failure (Rule 21); TX also happens in the explicit loopback
test. `mcpInitAny()`/`mcpInitOn()` configure accept-all and verify CANSTAT
opmode 0x00. Use `SOFTFILTERTEST` and `CANFILETEST` to check this path.

### What v6 fixed (on top of v5)

1. **Listen-Only bypass:** replaced with Normal mode for every RX path (`setup`,
   `GO LIVE`, `listen250kf`, `listen250k`, `mcp_test`, recovery, probe).
2. **Real DGN set:** capture has `1FFE2` status, `1FF9C` ambient, `1FEF9`
   command. Filter list: `1FFE2, 1FF9C, 1FEF9, 1FFE0, 1FFE3, 1FFF9`, mask
   `0x03FFFF00`. Legacy `1FFE0` ambient decode kept as fallback.
3. **Correct decode:** `1FFE2` `data[1]&0x0F` = mode (2=HEAT), `data[3..4]` =
   heat setpoint; `1FF9C` `data[1..2]` = ambient (invalid sensor rejected);
   `1FEF9` diagnostic only. Sets `g_fireflyDesiredMode`.
4. **Heater setpoint scaling:** `0x54` HEAT setpoint = Celsius x10
   (80 F -> 267), via `fahrenheitToHeaterSetpointRaw()`.
5. **Room bytes:** `0x54` HEAT and `0x65` burst carry Firefly ambient
   (`0x65` = `roomLo, roomHi, burst`).
6. **LIVE follows Firefly:** HEAT only when thermostat fresh, opMode=HEAT, no
   cooling, ambient fresh, setpoint present and settled 30 s. OFF dwell 12 s
   before HEAT, rate limits from `canMakeControlChange()`. Manual HEAT tests
   (`test_heat`, serial `HEAT`, `oem_heat`, `oem_heat_ff`) share the proven
   OEM start sequence (2026-12-25 fix).
7. **Safety:** 90 s "no HEATING" stop applies to manual HEAT tests only, not
   LIVE. LIVE uses Rule 21: wait 4 minutes for HEATING (fault grace 15 s, lost
   heater 4 minutes), then stop HEAT, send Firefly panel-style OFF
   (`0x19FEF99B`, data `81 FF FF FF FF FF FF 01`), log
   `ERR_HEATER_FAULT`/`ERR_HEATER_START_FAIL` plus `ERR_FF_HEAT_OFF`, stay LIVE,
   and allow a brand-new Firefly HEAT attempt after 30 seconds. LIVE fault no
   longer closes the bridge; manual test fault still sets the fault lockout.
   `listen250k`/`listen250kf` are blocked while LIVE.
8. **Loopback test:** uses extended ID `0x19FFE098` (passes the DGN filter) and
   restores Normal mode.

## Filter history (Kilo v4/v5)

- v4 fixed `mcpProbeComms()` clobbering register 0x00 and filter re-apply after
  init/recovery, but still used wrong IDs (`0x1FFE0000`... instead of
  `0x01FFE000`...) and still ended in Listen-Only mode.
- v5 fixed the listen polling condition (`g_liveMode || g_mcpListening`),
  accept-all reset, and capped the RX drain at 32 frames per pass.
- v6 fixes the mode (Normal), the real DGN list, the decode, and the heater
  payload scaling.

Register math check (real capture IDs): `0x19FFE29A`, `0x19FF9C9A`,
`0x19FEF99F`, `0x19FFE098` match; foreign `0x18FF968E` is rejected.
Expected readback: mask `1F E3 FF 00` (mask SIDL compared with `& 0xE3`),
filter `1FFE2` = `0F EB E2 00`, filter `1FF9C` = `0F EB 9C 00`.
The firmware prints `[MCP FILTER] ... PASS` or `FAIL` after reading every byte.

## MCP2515 bus errors (error frames)

Normal mode can send an ACK for each good frame and an error frame if it sees a
bad frame. The ACK does not make the real target miss a frame. An error frame
destroys the frame on the bus and the sender retries. Listen-Only mode sends no
ACK and no error frames, but it ignores the filters.

The sketch counts each new non-overflow MCP2515 error-flag episode in
`g_mcpErrEvents` (`MCP Bus Errors (EFLG)`), shown on `/test-250k` and `/bridge`
with a small clickable `!` flag that opens `/mcp-safety`. Hover the counter to
see the last raw EFLG byte. RX overflows are counted separately.

## RX overflow handling

- `pollFireflyMcp2515()` drains the MCP2515 RX buffers in a loop (capped at 32
  frames per pass).
- `checkErrorFlags()` runs every loop and clears the overflow flags.
- `receiveFireflyFrames()` is called again after `server.handleClient()`.
- Notify LED blink code 12 (RX overflow) auto-clears after 5 minutes with no
  new RX overflow (`NOTIFY_OVR_AUTO_CLEAR_MS`). The error log entry is kept.
  A new overflow logs and restarts the blink.

## TXS0108E bring-up (250k MCP2515)

- MCP2515 is on the 250k Firefly bus, normal mode accept-all (ACK + software
  filter in the CAN core; one Firefly heat OFF frame only on LIVE heater
  failure, Rule 21); TWAI/SN65HVD230 is on the 500k heater bus, normal mode.
- Channel order (2026-12-29): INT `D18-A8/B8`, SCK `D19-A7/B7`, MOSI
  `D21-A6/B6`, MISO `D22-A5/B5`, CS `D23-A4/B4`. `A1`-`A3`/`B1`-`B3` are
  spare. See `WIRING_ESP32_32E.md`.
- Keep 3.3 V on side A (VCCA) and 5 V on side B (VCCB). The chip needs
  VCCA ≤ VCCB and VCCA is 1.4-3.6 V, so 3.3 V cannot go on B with 5 V on A.
- Tie TXS0108E OE high to VCCA/3.3V and measure >=2.1V with the MCP2515
  powered. OE low/floating = all channels Hi-Z. OE is referenced to VCCA, never
  5V.
- The bridge probes MCP SPI at **1,000,000 Hz first**, then 500 kHz, 100 kHz,
  and 10 MHz fallback. Boot confirms `[MCP MODE] NORMAL ... at 1000000 Hz SPI`.
  Open `/test-250k`; expect `Comms: rw@1000000` or the first working speed.
- Remove any external MISO divider; the TXS already shifts 5V -> 3.3V. Keep
  wires short.
- If `/test-250k` shows `zero@...` or `CANSTAT=0x00`, the MCP2515 is in
  normal/reset or writes are not accepted. Check RESET/5V/CS/MOSI-MISO
  order/TXS channels.
- If the test PASSes but `250kRX` stays 0 while the Firefly is transmitting,
  verify the Firefly bus/frames and the MCP2515 crystal (the firmware assumes
  `MCP_8MHZ`); a 16MHz crystal would make the 250k setting actually 500k.
- If `/test-250k` shows `none` at all speeds, check 5V at MCP2515 VCC and TXS
  VCCB, 3.3V at VCCA, common GND, OE, CS idle high, RESET, and the SPI pins.

## Dual-core / battery voltage status (updated 2026-12-31)

The 32E sketch uses both cores: **CAN task on core 1 at priority 10**, and
**app loop on core 0** via `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`). The
shared RAM data file, software 250k filter (no hardware filters), TX queues,
and read-only `/api/battery` are in use. RX drain is first in the CAN loop,
TWAI TX is non-blocking, and MCP SPI boots at **1,000,000 Hz**. Battery voltage
comes from DGN `1FFFD` (capture sources: 0xAF = 12.60 V, 0x9A = 12.55 V;
0x46 = 53.8 V rejected by the current 12 V decoder).

**Latest build and flash (2026-12-31, COM9 boot 34):** compile PASS; flash
1,158,936 bytes (88%), RAM 68,720 bytes (20%). Upload, hash verify, and hard
reset passed. Verified with heat ON: `rxOverflows=0`, `CANCORE ovrEvents=0`,
`dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`, `heaterState=0x09`, `txFailed=0`,
`CANCORE core=1`; stable heat run `rx250All=35398`, `tx500=8482`; CANable 250k
room frames 14-16 per 15 s, max gap 2.015 s. Boot burst: 912 TX frames, 0
overflows. Earlier 2026-12-30 tests (DS18B20 probe, `/api/temperature`, TWAI
pins TX=26/RX=25, `LISTEN500` 291 frames) remain valid. Full core-fix notes:
`CORE_FIX_2026-12-31_RX_OVERFLOW.md`. 250k capture catalog:
`250K_RVC_FRAME_CATALOG.csv`.

## Current verification status (2026-12-25)

- Earlier bring-up (2026-12-20, old S3 board and old channel map): B5/A5
  (INT) verified; MCP2515 SPI reads returned `0xFF`. That test is in the repo
  root `mcp2515_txs0108e_test/`, not in this folder, and does not match the new
  32E `A8/B8` channel order.
- Kilo v4/v5 filter fixes were never confirmed on the device.
- On ESP32-C3 (COM3, bench) the sketch was flashed and serial-tested at commit
  `c6199f8`: `KILOVER v6 ...` marker, `listen250kf` printed
  `[MCP FILTER] DGNS ... PASS` and `[MCP MODE] NORMAL`, `listen250k` printed
  `ACCEPT-ALL masks=0 PASS`, `mcp_loopback` PASS, `stop_all` OK, and `wake500`
  printed `[NO ACK] Frame 0x60D ... NOT acknowledged on the 500k bus.` once.
  The "No frame ACK" popup was confirmed in the browser by the user.
- Rule 21 and the fixed 500k heat tests are in the S3 build flashed to COM5 on
  2026-12-25 at commit `36f2701` (user said "flash it"; upload and hash verify
  passed, boot log OK). C3 is compiled only and not flashed. Rule 21 and the
  fixed heat tests are not tested on the real heater or Firefly yet. The
  Firefly test tool is not on COM5 now; it is not on C3. Live CAN traffic,
  real DGN decode, LIVE follow behavior, the 500k ACK-present case and the
  90 s safety stop are not tested yet. Next step: real-heater tests
  (`SERIAL_BUS_TEST_PLAN.md`, `BRIDGE_RULES.md` TODO 1-2) and the remaining
  Firefly tests. The working tree also has unflashed review fixes 2-5 (see
  `COMPUTER_TRANSFER_BUFFY.md`).

## Git

Repository: `https://github.com/joeinaustin/AirtronicControl`. Buffy-Bridge
v6 is on `main` (merged from `buffy-v6` on 2026-12-24); branches `buffy-v6`
and `freebuff/31b9e05d17e70916e3848f19` point to the same commits.
The build notes in `BUILD_ESP32_32E.md` name the 32E board. Transfer between
computers with Git only; see `COMPUTER_TRANSFER_BUFFY.md`.

## Transfer to another computer / S3 live tests

1. `git fetch origin`, switch to `buffy-v6` (same commits as
   `freebuff/31b9e05d17e70916e3848f19`), `git pull --ff-only origin buffy-v6`.
2. Open `Buffy-bridge32E/Buffy-bridge32E.ino` in Arduino IDE with board
   package `esp32` and libraries `autowp/autowp-mcp2515@1.3.1` and `h2zero/NimBLE-Arduino@2.6.1`.
3. Select ESP32 Dev Module (Flash 4MB, CPU 240 MHz, PSRAM Disabled, upload
   speed 115200). Pick the CH340 COM port. Compile.
4. Ask the user before flashing. Flash, open serial at 115200, confirm
   `KILOVER v6 ...`.
5. Follow the S3 live bus test plan in `COMPUTER_TRANSFER_BUFFY.md` section 5.
   Keep the TX rule: only labelled TX tests send frames; Stop all never sends a
   frame. Status may restore LIVE from NVS after reset; press STOP LIVE before
   tests if it did.
