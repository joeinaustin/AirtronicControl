# Buffy-Bridge Serial Testing

**BLE/Wi-Fi/D35 changes and NimBLE fix (compiled only, not flashed):** serial commands `wifi on`, `wifi off`, `wifi status`, `paircode <6 digits>`, and `pairclear` work even when DEBUG is OFF. `wifi on` is refused while the `D35` wireless switch is OFF. Boot prints `[SWITCH] D35 wireless switch: ON|OFF`. `/settings` now saves both the AP password (8-63 characters, NVS `ap_pass`) and the BLE pair code (6 digits, NVS `ble_code`). BLE now uses NimBLE-Arduino 2.6.1 to save RAM. The default no-TX script sends `RESET_PASSIVE` and checks `live=0` after boot before any test, and checks `test_heat 40` (rejected, no TX) instead of a bare `test_heat`. See `BUILD_ESP32_32E.md` and `COMPUTER_TRANSFER_BUFFY.md`.

Updated: 2026-12-31. Applies to Buffy-bridge32E, a copy of Buffy-bridgeV2 for the ESP32-DevKit-32E V2.0 board. Firmware logic is the same as V2. Board pins are new: MCP2515 INT=18, SCK=19, MOSI=21, MISO=22, CS=23; TXS0108E channels INT `A8/B8`, SCK `A7/B7`, MOSI `A6/B6`, MISO `A5/B5`, CS `A4/B4` (3.3 V on A, 5 V on B); TWAI TX=26, RX=25 (confirmed 2026-12-30: D26 to CTX, D25 to CRX); notify LED GPIO 33. Use the CH340G COM port and board `ESP32 Dev Module` (no PSRAM). Flashed to the 32E board (COM9) on 2026-12-31 with the **core fix** (boot 34): `canCoreTask` runs on **core 1 at priority 10**, app loop on **core 0** via `build_opt.h`, SPI boots at **1,000,000 Hz**, MCP2515 250k RX drain is first, and TWAI TX is non-blocking. Compile PASS: flash 1,158,936 bytes (88%), RAM 68,720 bytes (20%). Verified with heat ON: `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`, `heaterState=0x09`, `txFailed=0`, `CANCORE core=1`; `rx250All=35398`, `tx500=8482`; CANable 250k room frames 14-16 per 15 s, max gap 2.015 s. Earlier 2026-12-30 builds (DS18B20 ambient heat test, `/api/temperature`, TWAI pins TX=26/RX=25, `PINLOOP`, `LISTEN500` 291 frames in 10 s) passed their checks; old logs show old 100000 Hz SPI and core 0 CAN because those builds came before the core fix. Web page tests are still pending. The copied notes below record the S3 project history and tests. See `WIRING_ESP32_32E.md`, `BUILD_ESP32_32E.md`, and `COMPUTER_TRANSFER_BUFFY.md`.


Why the runner works this way (2026-12-25): the old script lost serial lines while it waited, so now all RX is collected into one growing log and searches start after each command. It waits for passive/idle before the cleanup reset so it cannot reset the board in the middle of a stop sequence. The error-log reboot check runs before `-ClearErrLog`, so both options work together. With `-IncludeTx`, it checks `tx500`, `noAckSeq`, and `[NO ACK]` lines to prove the ACK rule works when no heater answers. `STATUS` adds `noAckSeq` for that check. The script syntax is checked only; it has not been run on the board yet.

## How to run

From the repo root in PowerShell:

```
powershell.exe -NoProfile -ExecutionPolicy Bypass -File Buffy-bridge32E\test_serial.ps1 -Port COM5
```

The script saves the raw serial log to `Buffy-bridge32E/SERIAL_TEST_LAST_RUN.log` and exits 1 if any check fails. The script and all 32E notes are in `Buffy-bridge32E/`. The copied notes below record the S3 project history and tests. The new dual-core, shared-file, battery, software filter, TX queue, and TX tests are under "Dual-core and battery serial tests" below. It collects serial output continuously while it waits; lines are not discarded.

When DEBUG is ON (default), results of tests and commands started from the web UI also print on serial with `[SERIAL] ok=...` and `[TEST ...]` lines. So one serial monitor shows the result of every button test (old tests, `burst500`, `listen500`, stops, and async results like `[MCP TEST]`/`[TEST LISTEN500]`). Every test also stores a plain result sentence (`lastTestMsg`) and the UI shows it in Last Test Result on both test pages. With DEBUG OFF, web-triggered output is not printed on serial.

Default run sends no CAN frame after the stop. It resets the board once, sets `DEBUG ON`, sends `RESET_PASSIVE` and checks `live=0` before any test, waits for passive/idle before the cleanup reset, and restores `DEBUG ON` and passive listen at the end. If the board boots from saved LIVE mode, the stop happens as soon as the script connects; do not treat the boot instant as TX-free.

Optional switches:
- `-SkipMcpTest`: skip the 15 s MCP2515 self-test.
- `-IncludeTx`: also run 500k TX probes (`hb500`, `wake500`, `send_off`, `test_off`) and check that `tx500` and `noAckSeq` rise and `[NO ACK]` lines appear. Use only when a no-heater / no-ACK test is safe.
- `-ClearErrLog`: clear the saved error log, then check it is empty.
- `-TestErrLogReboot`: wait for idle, reset the board and check the error log entry count survives. It runs before `-ClearErrLog`, so both options can be used together.

## Dual-core and battery serial tests (updated 2026-12-31)

These commands test the dual-core CAN split, the shared RAM CAN file, the
software 250k filter, the battery voltage decode, and the new TX paths. Start
with the simple read-only checks, then use the manual TX tests only when safe.
`TESTLIST` (alias `SERIALTEST`) prints the full ordered list, new tests first,
then all old tests.

Ordered checks:
1. `CANCORE` (aliases `CANFILE`, `SHARED`) - no TX, no state change. Shows CAN
task running/core/loops/age, shared file version, rings and counters, battery,
TX queue and MCP request counters, SW filter and hardware accept-all note.
Expect `core=1` (CAN task priority 10); the app loop runs on core 0. Boot should
show `[MCP MODE] NORMAL ... at 1000000 Hz SPI`.
2. `CANFILETEST [seconds]` (aliases `SHAREDTEST`, `CANCORETEST`; default 3 s,
clamp 1-10 s) - no TX. Drains the shared rings while it waits. PASS when the CAN
task loop advances and the shared file changes or frames enter it. Run
`LISTEN250KF` first for 250k traffic, or connect/power the 500k heater. If the
task loop moves but no frames enter, it prints a clear FAIL hint.
3. `BATTERY` (alias `BATT`) - no TX. Shows live shared battery voltage, raw,
source address, priority, age, updates, and API path `/api/battery`.
4. `BATTERYTEST` - no TX. Decodes the three capture frames: `0xAF` 12.60 V,
`0x9A` 12.55 V, `0x46` 53.80 V rejected; checks short frame reject and priority
preference. Also prints the live shared battery value if present.
5. `SOFTFILTERTEST` (aliases `FILTERTEST`, `CANFILTERTEST`) - no TX. Checks the
software filter keeps the 6 Firefly DGNs plus `1FFFD`, and rejects foreign/other
DGNs. Hardware filters are off; MCP2515 runs accept-all.
5c. `OEM_HEAT_DS [F]` (aliases `oem_ds`, `oem_heat_ts`) - TX. OEM start heat using the DS18B20 sensor on D27 as ambient instead of the Firefly; uses the given setpoint F (or the current Firefly setpoint) and checks the sensor at the end of the 2 s listen. Fails to start with no TX if no fresh DS18B20 reading. New `/test-500k` button uses the Setpoint box. No-TX check in `test_serial.ps1`: `oem_heat_ds 40` is rejected.
5d. `DS18B20` and `GET /api/temperature` - no TX. The `/api` page shows DS18B20, Firefly ambient, and Firefly setpoint.
5b. `DS18B20` (alias `TEMP_SENSOR`) - no TX, no state change. Probes the 1-Wire
bus on `D27` (GPIO 27), prints the ROM code and CRC, starts a conversion, and
prints each sensor's temperature in C and F. PASS when a sensor answers with a
good CRC. Tested PASS on 2026-12-30: one sensor `28FFEAEAB21605F7`, 25.06 C
(77.11 F). Serial only; no web page, not used by bridge logic.
6. `TXQUEUE` (alias `QUEUE`) - no TX. Shows TWAI queue free slots, queued/sent/
drop counters, and MCP TX request counters.
7. `TXQUEUETEST` - **TX, manual only.** Sends one `0x60D` heartbeat through the
new app-to-CAN-core TWAI queue and verifies `twaiTxQueued` and `twaiTxSent` rise.
Blocked while LIVE or another test runs.
8. `MCPTX` (aliases `MCPTX_TEST`, `FFOFF_TEST`) - **TX, manual only.** Sends the
Firefly panel heat OFF frame (`1FEF9`) through the CAN core MCP transmit path.
Inits accept-all MCP if needed and restores idle after. Blocked while LIVE or
another test runs.

`CANCORE`, `CANFILETEST`, `BATTERY*`, `SOFTFILTERTEST`, `DS18B20`, and `TXQUEUE`
do not send CAN frames. `TXQUEUETEST` and `MCPTX` send frames; use them only with the OEM
controller disconnected from the 500k bus and the heater area safe.

## Default checks (no TX)

1. Version: `KILOVER v6`.
2. Debug gate: `DEBUG OFF` blocks `STATUS` and `SELFTEST` with `ok=0`; `KILOVER` and `HELP` still work; `DEBUG ON` restores.
3. `HELP` lists every serial command and ends with `ok=1`.
4. `SELFTEST` runs built-in checks and reports `fail=0`; pass line count matches summary. It now also checks battery capture decode/priority, software filter keeps/rejects DGNs, shared ring sizes 128/64, and dual-core task/queue handles. Also run `CANCORE`, `CANFILETEST 3` (with `LISTEN250KF` or 500k bus active), `BATTERY`, `BATTERYTEST`, `SOFTFILTERTEST`, and `TESTLIST`.
5. `STATUS` has fields `twaiMiss`, `twaiErr`, `noAckSeq`, `ffSpF`, `ffSpReq`, `ffSpOor`, `livePending`, `liveSleep`, `testWarnSeq`, `mcpListening`, `mcpFiltered`, and shows idle state.
6. `ERRLOG` reads and ends with `ok=1`; optional `ERRLOG_CLEAR` and reset survival checks.
7. `FRAMES 250K`, `FRAMES 500` and `FRAMES 500 TX` run; bad arg gives usage and `ok=0`; `CLEAR_FRAMES` clears frame buffers.
8. `SIM_COOLING ON/OFF` changes `coolSim` in `STATUS`.
9. `STEP_NEXT` moves phase to `Wake Verify`; `STEP_PREV` and `RESET_PASSIVE` work; `RESET_PASSIVE` returns to passive listen.
   `RESET_PASSIVE` is a manual-only hard reset. It cancels a run or stop at once and sends no OFF frames. The old names `RESET`, `CLEAR`, `NEXT`, `PREV`, `ERRCLEAR` and `TEST COOL` still work.
10. Unknown command returns `ok=0`.
11. `TEST HEAT` safety in the no-TX script: after boot the script sends `RESET_PASSIVE` and checks `live=0` before any test. The script does not send a bare `test_heat`, because it could start heat when Firefly ambient is fresh; it sends `test_heat 40`, which is rejected with `ok=0` and sends no frame. A manual `test_heat` needs no fresh heater status or plain idle; when it starts it uses the same proven OEM path as `oem_heat` (2 s listen, wake burst, OEM rhythm).
12. `TEMP-ONLY-BRIDGE` is blocked with no fresh Firefly ambient (`ok=0`).
13. `MCP LOOPBACK` passes.
14. `LISTEN250KF` sets filtered listen; `LISTEN250K` sets accept-all; `STOP_ALL` stops listening and sends no frame; `STOP_ALL` with nothing running says so.
15. `MCP TEST` (unless skipped): starts, blocks `MCP LOOPBACK` and a second start while running, then finishes `PASS`.
16. New `burst500` command: sends the 87 ms 0x60D cold-start wake burst (10 78 when the heater is silent), listens for the wake response, and reports PASS/FAIL (TX; use only when that bus test is safe). Not in the default script run. `wake500` sends one cold-start wake frame (`0D 10 78 AC 0A 20 70 00`).
17. New `listen500` command: listens to the 500k bus with no TX and no time limit until Stop all; it then reports frames heard by type. Not in the default script run.

## Built-in SELFTEST checks

The firmware `SELFTEST` command sends no CAN frame and changes no state. It checks:
- Setpoint clamp removed (2026-12-25): bridge sends valid setpoints unchanged. OEM controller range is 41-100 F; Firefly UI range is 50-90 F.
- All setpoints checked (2026-12-25): `setpointInRange()` accepts 41-100 F. Firefly out-of-range is rejected, logs `Firefly <X>F out of range 41-100F; keeping <Y>F` (or `...; ignored` if none), and is not sent. Test commands reject explicit setpoints outside 41-100 F with `Test setpoint <X> F is outside the OEM controller range 41-100 F.` and `[SERIAL] ok=0` (no TX, no clamp). Web setpoint box is min 41 / max 100 F.
- Raw conversion (no clamp): 40 F -> 45, 41 F -> 50, 65 F -> 184, 70 F -> 212, 75 F -> 239, 100 F -> 378, 110 F -> 434.
- SELFTEST setpoint lines: `test setpoint limit 41-100F`, `setpoint reject 40F`, `setpoint allow 41F`, `setpoint allow 100F`, `setpoint reject 101F`.
- Test page step buttons (2026-12-25): ▲/▼ beside Setpoint °F step within 41-100 F; ▲/▼ beside Fake ambient °F step within 41-100 F (same OEM range). They are disabled with other test buttons while LIVE or a test runs. If the user types a value outside the range, it is reset to min or max and a `Temperature adjusted` popup gives a plain note. Serial test values (setpoint and fake ambient) reject OOR with a plain message and no TX, and keep the old fake ambient value.
- Firefly Celsius clamp: -20 C -> 45 F, 50 C -> 99 F.
- Rule timers: room stale 20 s, room timeout 60 s, thermostat stale 120 s, test room lost 15 s (<= room stale), OFF gap 12 s, min change gap 15 s, setpoint settle 30 s.
- 250k waits: start 60 s, loss 30 s, accept-all 12 s, any-frames 60 s, retest 60 s, and their order rules.
- Sleep/wake/init timing: idle sleep 10 s, init delay 2 s, wake burst 87 ms.
- Error log cap 100, rate limit 60 s, and names for ids 1-23 (ids 14-15 from Rule 21; ids 16-23 for MCP2515, TWAI, Wi-Fi AP, low heap, abnormal reset).
- Notify LED: `notify_pin` is GPIO 33 (`D33`), the blink codes are set (1-17; `ERR_FF_HEAT_OFF` does not blink), and the flash rate default is 0.5 s (0.1-5.0 s, saved in NVS `bridge`/`led_rate`). Multiple current errors use 3x the normal gap (6x rate instead of 2x rate). Serial `STATUS` shows `notifyBlinks=`.
- Rule 21 timers: LIVE HEATING wait 4 minutes, heater fault grace 15 s, lost heater 4 minutes, Firefly heat OFF retry delay 30 s.
- Dual-core / battery (updated 2026-12-31): battery capture frames `0xAF` raw 252, `0x9A` raw 251, `0x46` rejected by the 12 V decoder; priority 120 wins over 20; software filter keeps the 6 Firefly DGNs plus `1FFFD` and rejects foreign IDs; shared rings 128 (250k) and 64 (500k); CAN task handle/queue exists and is pinned to core 1 at priority 10; app loop uses core 0; TWAI queue, MCP request/done semaphores, and hardware mutex handles exist.

## Guided bus test plan

For tests with the real heater and Firefly buses, use `SERIAL_BUS_TEST_PLAN.md`. It covers 500k passive watch, wake/keep-alive response, manual `TEST_HEAT`, 250k checks with a Firefly heat prompt, LIVE bridge checks, and advanced live loss/timeout tests. It has stop rules for every stage.

## Still needs real hardware or a bus

Serial tests cannot verify CAN bus frame exchange, heater response, Firefly decode, live 250k loss behavior, heat test room loss, wake burst timing, the new red setpoint display, or Rule 21 (the Firefly heat OFF frame and the 4 minute / 15 s / 30 s LIVE failure timing need the real Firefly and heater). Those need the board on the buses and the hardware test plan in `BRIDGE_RULES.md`.
