# Firefly 250k Control Test Notes

Date: 2026-12-25
Status: Flashed to ESP32-S3 on COM5 on 2026-12-25 (upload PASS, hash verify PASS, hard reset done). Tests were run on 2026-12-25; results are in sections 6 and 7. T-1b `paneloff` is confirmed and is now used by Buffy-bridge Rule 21 to turn Firefly heat OFF after a LIVE heater failure. Other Firefly commands (standard `on`/`off`/`temp`, `furnace off`) are not used by the bridge.
2026-12-26 status: Buffy-bridge was flashed to the S3 on COM5 at commit `1b719dc` on 2026-12-25. A good real-heater heat test result is still pending. This test tool was flashed and run on 2026-12-25 (listen passed; panel-style OFF T-1b passed; standard ON/OFF/setpoint and `inst 129 + on` failed or changed mode; T-6 Furnace OFF pending). Buffy-bridge is back on the S3 now. Evaluate results together; do not change bridge safety logic until real tests are confirmed.

Why this order and design: this test sketch replaces Buffy-bridge on the ESP32-S3 and transmits on the Firefly bus, so the bridge 500k side and heat test are checked first on the latest firmware. Here, MCP2515 NORMAL mode is required to transmit and for filters to work; source address `0x9B` keeps test frames apart from the Firefly panel's `0x9F`; the six-DGN filter stops RX buffer overflow; each command prints TX/RX and a 15 s mode/setpoint check so the user can compare the Firefly screen with the serial lines. The first `listen` check proves the 250k bus and MCP2515 work before any test frame is sent.

## 1. Goal

Find out whether Buffy-Bridge can send commands to the Firefly panel on the
250k Firefly bus. If the Firefly accepts commands, the bridge can use them for
some safety actions later. Tests confirmed one working frame: the panel-style
OFF (`81 FF FF FF FF FF FF 01`, T-1b). Buffy-bridge Rule 21 now uses only that
frame, and only to turn Firefly heat OFF after a LIVE heater failure. Do not use
the other tested commands in bridge logic; they failed or did not set heat.

First tests:
1. Listen test. Make sure the MCP2515 is connected to a working 250k bus and
   sees Firefly status frames.
2. Heat ON and Heat OFF. See whether a command from the bridge can set the
   Firefly heat status both ways.
3. Setpoint command. See whether the bridge can set the Firefly heat setpoint.
   Also test resetting an out-of-range setpoint back to a heater-allowed value.
4. Other heat commands. Furnace command OFF, and the captured panel-style OFF
   frame as a fallback.

## 2. Test hardware and firmware

- Test sketch: `FireflyControlTest/FireflyControlTest.ino`
- Board: ESP32-S3 SuperMini, same pins as Buffy-bridge.
- MCP2515 pins: CS 10, SCK 4, MISO 5, MOSI 6, crystal 8 MHz.
- Bus: 250 kbit/s, MCP2515 in NORMAL mode. NORMAL mode is needed to transmit
  and to use filters. Frames are ACKed in NORMAL mode.
- Serial: USB CDC, 115200 baud, line commands ending in newline.
- Test source address: `0x9B`. Firefly status uses SA `0x9A`; the Firefly panel
  uses SA `0x9F` for button commands.
- Test priority: 6.
- Thermostat instance byte: default `0`. Change with `inst <value>` if needed.
- Filters: only six climate DGNs are accepted:
  `1FFE2`, `1FEF9`, `1FF9C`, `1FFE3`, `1FFE4`, `1FFE0`.
  This keeps the two MCP2515 receive buffers from overflowing.
- Build result (S3): flash 321796 bytes (24%), RAM 22704 bytes (6%).

Important: the test sketch replaces Buffy-bridge on the ESP32-S3 while loaded.
It transmits on the 250k Firefly bus. Use it on a bench or with the bus
isolated first. Flash Buffy-bridge back after the tests.

## 3. Background from RV-C and local captures

### RV-C THERMOSTAT_COMMAND_1 (DGN 1FEF9)

From the RV-C specification section 6.16.4:

- A second display or service tool can use `1FEF9` to send user intentions to a
  thermostat that has its own user interface.
- Default priority 6. Sent as needed.
- ACK/NAK: NAK or `THERMOSTAT_STATUS_1` (`1FFE2`).
- Layout is the same family as `THERMOSTAT_STATUS_1`:
  - Byte 0: instance.
  - Byte 1 bits 0-3: operating mode.
    - 0 = Off
    - 1 = Cool
    - 2 = Heat
    - 3 = Auto
    - 4 = Fan only
    - 5 = Aux heat
  - Byte 1 bits 4-5: fan mode. `11b` = no change.
  - Byte 1 bits 6-7: unused, filled with 1s.
  - Byte 2: fan speed.
  - Bytes 3-4: heat setpoint, RV-C 16-bit temperature, little-endian.
  - Bytes 5-6: cool setpoint.
  - `0xFF` in a field or byte means "no change / not available".
- RV-C temperature format: `degC = raw * 0.03125 - 273.15`.
- Example: `raw = 9416` (`0x24C8`) is 21.11 degC, 70.0 degF, bytes `C8 24`.

### Captured Firefly panel frame

The local capture `fireflybridge/capturesandanalysis/Claudeheatframesummary.txt`
shows the Firefly panel sending `0x19FEF99F` (SA `0x9F`) when a button is
pressed on the 250k bus:

- Heat ON: `81 FF FF FF FF FF FF 81`
- Heat OFF: `81 FF FF FF FF FF FF 01`
- Setpoint up: `81 FF FF FF FF FA FF FF` (about +0.5 degC per press)
- Fan setting: `81 CF 00 FF FF FF FF FF`

This is a vendor layout. Byte 1 is `0xFF`, not a standard operating mode.
Our bridge currently treats `1FEF9` as diagnostic only.

Firefly status in the same capture (`0x19FFE29A`, SA `0x9A`):

- Pairs every 2 s, plus a pair on change.
- Frame with byte 0 = `0x91`: byte 1 is `0x00` when off, `0x02` when heating.
- Frame with byte 0 = `0x81`: byte 7 is `0x40` when off, `0x01` when on.
- Setpoint in bytes 3-4 little-endian, repeated in bytes 5-6.
- Ambient in `0x19FF9C9A` (SA `0x9A`), byte 0 = `0x01` is the valid sensor.

### Other candidate heat-related DGNs

- `1FFE3 FURNACE_COMMAND`: external control of furnace, same layout as
  `FURNACE_STATUS`. Instance 0 applies to all furnace instances. Values `255`
  mean "do not change". Default priority 6. ACK: NAK or `FURNACE_STATUS`
  (`1FFE4`). Off payload used by the test tool is a best effort:
  `00 FC FF FF FF FF FF FF` (mode bits 0-1 = 0 OFF, other fields no change).
  Unverified.
- `1FEF8 THERMOSTAT_COMMAND_2`: manual setpoint adjustment methods (for
  example relative steps). Could be an alternative setpoint path. Not tested.
- `1FFE0 AIR_CONDITIONER_COMMAND`: cooling control, not heat. Only useful if
  cooling must be turned off to let heat run. Not tested.
- `1FFE2` and `1FF9C` are status frames from Firefly, not commands.

### Web references

- RV-C specification 6.16.2 / 6.16.4 / 6.15.3:
  https://www.rvia.org/system/files/media/file/RV-C%20Specification%20Full%20Layer%202-20-26_Final_v2.pdf
- RV-C DGN table: http://www.rvia.org/rv-c/rv-c-dgn-table
- Victron community 1FEF9 example (mode OFF/COOL, byte 1 upper bits 0xF0,
  other bytes 0xFF): https://community.victronenergy.com/t/feature-request-rv-c/46225
- RV-C thermostat command amendment (6 = Window Defrost/Dehumidify):
  https://www.rvia.org/rv-c/1631/amendment-thermostatcommand1/thermostatstatus1

## 4. Serial commands in FireflyControlTest

All commands end with newline. Tags:

- `[CMD]` your command echoed.
- `[TX]` frame sent by the test sketch, with DGN, 29-bit ID, and 8 data bytes.
- `[RX]` frame received from the bus.
- `[CHANGE]` Firefly mode or setpoint changed from the last `1FFE2`.
- `[MATCH]` Firefly reported the requested mode or setpoint in time.
- `[NO MATCH]` Firefly did not report the requested value within 15 s.
- `[LISTEN]`, `[STATUS]`, `[ERR]`, `[CFG]`, `[CLEAR]`, `[INIT]`, `[CAN]`.

Commands:

| Command | Action |
| --- | --- |
| `listen` | Listen 10 s, no TX. Prints counts and PASS/FAIL. |
| `status` | Last Firefly `1FFE2` status and all counters. |
| `on` | Send standard `1FEF9` mode HEAT. |
| `off` | Send standard `1FEF9` mode OFF. |
| `paneloff` | Send captured panel-style OFF `81 FF FF FF FF FF FF 01`. |
| `temp 70` | Send `1FEF9` set heat setpoint only (70 degF). |
| `tempraw 9416` | Same, direct RV-C raw value. |
| `furnace off` | Send `1FFE3 FURNACE_COMMAND` OFF request. |
| `inst 1` | Change thermostat instance byte for `1FEF9` (default 0). |
| `clear` | Clear counters and pending checks. |
| `help` | Show commands. |

### Exact frames sent by the test tool

Source address is `0x9B`, priority 6.

- Standard HEAT OFF:
  - DGN `1FEF9`, ID `0x19FEF99B`, data `00 F0 FF FF FF FF FF FF`.
  - Byte 0 instance 0, byte 1 `0xF0` = mode 0 (OFF), fan mode 11b (no change).
- Standard HEAT ON:
  - DGN `1FEF9`, ID `0x19FEF99B`, data `00 F2 FF FF FF FF FF FF`.
  - Byte 1 `0xF2` = mode 2 (HEAT), fan mode 11b (no change).
- Set heat setpoint only:
  - DGN `1FEF9`, ID `0x19FEF99B`, data `II FF FF <lo> <hi> FF FF FF`.
  - `II` = instance byte, default `00`.
  - Byte 1 `0xFF` = mode/fan no change.
  - Bytes 3-4 = heat setpoint raw, little-endian.
  - 70 degF -> raw 9416 = `0x24C8` -> bytes `C8 24`.
  - 57 degF -> raw 9185 = `0x23E1` -> bytes `E1 23`.
  - 97 degF -> raw 9896 = `0x26A8` -> bytes `A8 26`.
  - 100 degF -> raw 9950 = `0x26DE` -> bytes `DE 26`.
  - 40 degF -> raw 8883 = `0x22B3` -> bytes `B3 22`.
- Panel-style HEAT OFF:
  - DGN `1FEF9`, ID `0x19FEF99B`, data `81 FF FF FF FF FF FF 01`.
- FURNACE_COMMAND OFF:
  - DGN `1FFE3`, ID `0x19FFE39B`, data `00 FC FF FF FF FF FF FF`.

## 5. Test procedure

Run tests in order. After each command, record what Firefly UI shows and what
the serial output shows. Update the result table below.

### LT-1: Listen test (no TX)

1. Flash `FireflyControlTest` to the ESP32-S3. Open serial at 115200.
2. Wait for `[INIT] OK`.
3. Send `listen`.
4. Wait 10 s for `[LISTEN] PASS` or `[LISTEN] FAIL`.
5. Check counts: `status1FFE2` should be about 10 frames in 10 s, from SA 9A.
   `ambient1FF9C` should also be non-zero.
6. If PASS: bus and MCP2515 are good; continue.
   If FAIL: stop. Check power, 250k wiring, termination, CS/SPI pins, and that
   the Firefly bus is active.

### T-1: HEAT OFF via standard 1FEF9

1. Make sure Firefly UI shows heat ON. Serial should show `1FFE2` mode=HEAT(2).
2. If Firefly is already OFF, ask user to turn heat ON in the Firefly UI.
   Note: turning heat on in Firefly UI may send `1FEF9` panel frame; serial
   prints `[RX] 1FEF9 from=0x9F` when a button is pressed.
3. Send `off`.
4. Look for `[TX] standard HEAT OFF` then `[TX] OK`.
5. Watch Firefly UI. Expected if accepted: heat status changes to OFF, and
   serial prints `[CHANGE] ... -> OFF` and `[MATCH] ... mode=OFF`.
6. If no change within 15 s: serial prints `[NO MATCH]`. Go to T-1b.

### T-1b: Panel-style HEAT OFF fallback (only if T-1 fails) — CONFIRMED

1. Put Firefly heat ON again.
2. Send `paneloff`.
3. Watch UI and serial for mode OFF within 15 s. Record result.

Result: PASS. The Firefly UI went heat OFF and status changed in 2 ms to
`81 ... 40` / `91 00`. Buffy-bridge uses this exact frame in Rule 21:
ID `0x19FEF99B`, SA `0x9B`, data `81 FF FF FF FF FF FF 01`. The bridge sends
it only after a LIVE heater failure, then allows a new Firefly HEAT after 30 s.

### T-2: HEAT ON via standard 1FEF9

1. Make sure Firefly UI shows heat OFF (or use `off` if T-1 works).
2. Send `on`.
3. Watch Firefly UI. Expected if accepted: heat status changes to ON, and
   serial prints `[CHANGE] ... -> HEAT` and `[MATCH] ... mode=HEAT`.
4. Also watch whether the heater starts or only the Firefly status changes.
   The heater is on the separate 500k bus, so this test only checks Firefly.

### T-3: Set heat setpoint in range via standard 1FEF9

1. Note the current Firefly setpoint in UI and serial.
2. Send `temp 70`.
3. Expected if accepted: Firefly UI shows about 70 degF and serial shows
   `[MATCH] ... heat setpoint raw=... (70.0 F)`.
4. Check that heat mode stays the same (byte 1 was `0xFF`, "no change").
   If mode changes to OFF, record that.
5. Try `temp 57` and `temp 97` to test the allowed heater range edges
   (57-97 degF, raw heater range 140-360 = 14.0-36.0 degC).

### T-4: Out-of-range setpoint and reset to allowed value

1. Use the Firefly UI to raise/lower the heat setpoint as far as it will go.
   Record the lowest and highest value Firefly UI allows.
2. If Firefly UI allows a value outside 57-97 degF (for example 55 or 99),
   send `temp 57` or `temp 97` to try to reset it to a heater-allowed value.
3. Also test `temp 100` and `temp 40` from serial to see whether Firefly
   accepts an out-of-range setpoint from the bridge or clamps/rejects it.
4. Record: does Firefly display change? Does `1FFE2` report the new value?
   Does mode stay the same?

### T-5: Instance byte check (only if T-1/T-2 fail)

1. Try another instance byte: send `inst 1`, then `off` or `on`.
2. Also check the status frame byte 0 (`0x81` or `0x91`). Try values equal to
   those bytes if needed: `inst 129` (`0x81`), `inst 145` (`0x91`).
3. Record which instance value works, if any. Reset to `inst 0` when done.

### T-6: FURNACE_COMMAND OFF

1. Put Firefly heat ON.
2. Send `furnace off`.
3. Watch Firefly UI, serial `1FFE4` furnace status frames, and the heater.
4. Record any change. This may do nothing if Firefly does not control a
   furnace device on this bus.

### T-7: THERMOSTAT_COMMAND_2 (not in sketch yet)

Not included in the current test tool. Add only if needed after the tests
above. It is the manual setpoint adjustment command.

### Setpoint ranges observed (2026-12-25)

- **OEM controller:** min 41 °F, max 100 °F on the controller (user report).
- **Firefly UI:** min 50 °F, max 90 °F (user report and serial status changes).
- **Buffy-bridge setpoint clamp removed (2026-12-25, user request).** The bridge now passes the Firefly/test setpoint unchanged. The Firefly UI range (50-90 °F) is inside the OEM controller range (41-100 °F), so the Firefly cannot request an out-of-range value for this heater. The old 57-97 °F clamp is gone.

## 6. Results table

Fill one row per test during the session. Record exact serial lines and what
the Firefly UI showed.

| Test | Command(s) | Frame (DGN / ID / data) | Firefly UI before | Firefly UI after | Serial evidence | Result |
| --- | --- | --- | --- | --- | --- | --- |
| LT-1 Listen | `listen` | none (RX only) | n/a | n/a | `[LISTEN] PASS`; 10 s window total=20 status1FFE2=10 from SA 9A=10 command1FEF9=0 ambient1FF9C=10; mode=OFF(0) setpoint raw=9440 (71.3 F) | PASS |
| T-1 HEAT OFF | `off` | 1FEF9 / 19FEF99B / 00 F0 FF FF FF FF FF FF | Firefly heat ON (UI confirmed) | Still heat ON (UI confirmed) | `[TX] OK`; status still HEAT `91 02` / `81 ... 01`. Tool printed false `[MATCH]` after 955 ms because it calls the `81` frame OFF even when byte 7=`01` (ON). | FAIL (did not turn heat off) |
| T-1b Panel OFF | `paneloff` | 1FEF9 / 19FEF99B / 81 FF FF FF FF FF FF 01 | Firefly heat ON | Firefly heat OFF (UI confirmed) | `[TX] OK`; status changed at once to `81 ... 40` and `91 00` (OFF); `[MATCH] mode=OFF` after 2 ms. | PASS |
| T-2 HEAT ON | `on` | 1FEF9 / 19FEF99B / 00 F2 FF FF FF FF FF FF | Firefly heat OFF | Pending UI confirm | `[TX] OK`; `[NO MATCH]` after 15000 ms; status stayed `81 ... 40` / `91 00` (OFF). | FAIL (did not turn heat on) |
| T-3 Setpoint 70F | `temp 70` | 1FEF9 / 19FEF99B / 00 FF FF C8 24 FF FF FF | UI set 72 F, interior 64 F | UI set stayed 72 F | `[TX] OK`; `[NO MATCH]` after 15000 ms; status stayed raw 9440 (71.3 F), mode OFF. | FAIL (did not set setpoint) |
| T-3 Setpoint 57F/97F | `temp 57`, `temp 97` | 1FEF9 / 19FEF99B / 00 FF FF E1 23 FF FF FF, then A8 26 | UI set 72 F | UI stayed 72 F after `temp 57` (user confirmed) | `temp 57`: `[TX] OK`; `[NO MATCH]` after 15000 ms; status stayed raw 9440 (71.3 F), mode OFF. `temp 97`: `[TX] OK` (`00 FF FF A8 26 FF FF FF`); `[NO MATCH]` after 15000 ms; status stayed raw 9440. | FAIL (both) |
| T-4 OOR setpoint | UI then `temp 57`/`temp 97`/`temp 100`/`temp 40` | 1FEF9 / 19FEF99B / 00 FF FF <raw LE> FF FF FF | Firefly UI allows 50-90 F (user report); OEM controller allows min 41 F, max 100 F (user report); lower limit 50 F is below the code clamp 57 F | UI stayed at 74.0 F (after UI adjustments); no change from standard temp commands | `temp 57` at UI 74 F: `[TX] OK`, `[NO MATCH]` after 15000 ms, stayed raw 9488 (74.0 F). `temp 100`: `[TX] OK` (`00 FF FF DE 26 FF FF FF`), `[NO MATCH]`, stayed 74.0 F. `temp 40`: `[TX] OK` (`00 FF FF B3 22 FF FF FF`), `[NO MATCH]`, stayed 74.0 F. | FAIL (standard temp ignored). Observed panel 1FEF9 from SA 9F uses bytes 5-6 for setpoint and byte0=0x81; standard tool puts setpoint in bytes 3-4 with byte0=0x00. |
| T-5 Instance check | `inst 1`, `inst 129`, etc. | 1FEF9 / 19FEF99B with different byte 0 | Firefly UI OFF, set 74 F | Firefly UI shows AUTO FAN, not heat/cool (user report) | `inst 1` + `on` (`01 F2 FF FF FF FF FF FF`): `[TX] OK`, `[NO MATCH]` after 15000 ms, stayed OFF. `inst 129` (0x81) + `on` (`81 F2 FF FF FF FF FF FF`): `[TX] OK`; status changed to `81 02 00 10 25 10 25 40` and `91 00 ... FF`; `[MATCH] mode=HEAT(2)` from tool, but user says UI shows AUTO FAN, not heat. | `inst 1`: FAIL; `inst 129`: did not set heat; UI went to AUTO FAN (tool false MATCH); byte `0x81` not proven as heat ON |
| T-6 Furnace OFF | `furnace off` | 1FFE3 / 19FFE39B / 00 FC FF FF FF FF FF FF | Pending | Pending | Pending | Pending |

## 7. Session log

Append one short entry per command and observation during the live session.

- 2026-12-25 LT-1 `listen`: PASS. 20 frames in 10 s; 10 `1FFE2` status from SA 9A, 10 ambient `1FF9C`; Firefly UI mode OFF, setpoint 71.3 F.
- 2026-12-25 T-1 `off`: FAIL. TX accepted, but Firefly UI stayed heat ON. Status alternated `91 02` (HEAT) and `81 ... 01` (bit 01 = ON); tool falsely reported OFF/MATCH on the `81` frame. Decoder issue noted: byte 0 `81` needs byte 7 check (`01` ON, `40` OFF).
- 2026-12-25 T-1b `paneloff`: PASS. User confirmed Firefly UI shows heat OFF. TX accepted; status changed in 2 ms to `81 ... 40` and `91 00` (OFF).
- 2026-12-25 T-2 `on`: FAIL. User confirmed UI stayed OFF. TX accepted, `[NO MATCH]` after 15 s; status stayed OFF (`81 ... 40`, `91 00`).
- 2026-12-25 T-3 `temp 70`: FAIL. UI showed set 72 F, interior 64 F (unchanged). TX accepted (`00 FF FF C8 24 FF FF FF`), `[NO MATCH]` after 15 s; status stayed raw 9440 (71.3 F), mode OFF.
- 2026-12-25 T-3 `temp 57`: FAIL. User confirmed UI set stayed 72 F. TX accepted (`00 FF FF E1 23 FF FF FF`), `[NO MATCH]` after 15 s; status stayed raw 9440 (71.3 F), mode OFF.
- 2026-12-25 T-3 `temp 97`: FAIL. TX accepted (`00 FF FF A8 26 FF FF FF`), `[NO MATCH]` after 15 s; status stayed raw 9440 (71.3 F), mode OFF.
- 2026-12-25 T-5 `inst 1` + `on`: FAIL (`[TX] OK`, `[NO MATCH]`, stayed OFF). `inst 129` (0x81) + `on`: TX accepted; status changed in 2 ms to `81 02 00 10 25 10 25 40` and `91 00 ...`; tool printed `[MATCH] mode=HEAT(2)`, but user reports Firefly UI shows AUTO FAN, not heat/cool. So `inst 129` + `on` did not turn heat on; it changed fan/auto state. Byte `0x81` matches the working panel-style OFF frame (`81 FF...`), but ON still not proven.
- 2026-12-25 user asked to put setpoint back to 75 F; sent `temp 75` with instance byte 129 (`81 FF FF 21 25 FF FF FF`): `[TX] OK`, `[NO MATCH]` after 15 s; status stayed raw 9488 (74.0 F). Standard setpoint command still ignored. User noted Firefly UI shows AUTO FAN, not auto heat/cool.
- 2026-12-25 user reports Firefly UI now shows mode set to AUTO ("You did that"). Cause: `inst 129` + `on` frame `81 F2 FF FF FF FF FF FF`; it changed the mode to Auto/Auto Fan, not HEAT. Do not use `inst 129` + `on` as a heat command. Need to restore Firefly mode with UI or known-good panel-style OFF (`81 FF FF FF FF FF FF 01`); test tool setpoint command cannot set 75 F.
- 2026-12-25 T-4 UI range 50-90 F. Serial saw panel `1FEF9` from SA 9F setpoint frames: `81 FF FF FF FF FA FF FF` stepped up; `81 FF FF FF FF 20 26 FF` -> 89.3 F; `81 FF FF FF FF 60 23 FF` -> 49.7 F; `81 FF FF FF FF 10 25 FF` -> 74.0 F. Panel puts setpoint in bytes 5-6 and byte0 0x81. Standard `temp 57` at UI 74 F, `temp 100`, and `temp 40` all sent OK and all got `[NO MATCH]`; UI stayed 74 F.
- 2026-12-25 bridge code change (Rule 21 + fixed 500k heat tests; S3 build `36f2701` flashed to COM5 2026-12-25, C3 not flashed, not hardware-tested): Buffy-bridge now sends the confirmed T-1b panel-style OFF (`ID 0x19FEF99B`, data `81 FF FF FF FF FF FF 01`) after a LIVE heater start failure. It waits 4 minutes for HEATING (fault grace 15 s, lost heater 4 minutes), stops HEAT, logs errors, stays LIVE, and allows a new Firefly HEAT after 30 s as a brand-new attempt. See `BRIDGE_RULES.md` Rule 21. The bridge still does not use the standard Firefly command frames.

## 8. After the tests

- Record confirmed findings in this file and update `BRIDGE_RULES.md` /
  `OEM_DIFFERENCES.md` only after confirming with the user.
- Confirmed use: only the panel-style OFF frame (`paneloff`, T-1b) is used by
  Buffy-bridge Rule 21 for LIVE heater failure. Standard `on`/`off`/`temp` and
  `inst 129 + on` failed or changed Firefly to AUTO FAN; do not use them.
- T-6 `furnace off` is still not run. Panel-style ON and panel-style setpoint
  commands are still not available in the test tool.
- Flash Buffy-bridge back to the ESP32-S3 (ask the user first). The Rule 21
  S3 holds Buffy-bridge `1b719dc` (flashed to COM5 on 2026-12-25); the
  working tree has unflashed review fixes 2-5. C3 is compiled only and not
  flashed.
- Update `COMPUTER_TRANSFER_BUFFY.md` before any push.
