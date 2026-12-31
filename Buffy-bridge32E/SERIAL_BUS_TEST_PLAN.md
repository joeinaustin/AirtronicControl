# Buffy-Bridge Serial Bus Test Plan

Date: 2026-12-25, updated 2026-12-31 for Buffy-bridge32E. BLE/Wi-Fi/D35 changes were added on 2026-12-31 (compiled only, not flashed): `wifi on|off|status`, `paircode <6 digits>`, `pairclear`; `wifi on` is refused when the `D35` wireless switch is OFF; `/settings` saves the AP password and the BLE pair code separately. The default no-TX script now stops LIVE first (`RESET_PASSIVE` + `live=0`) and checks `test_heat 40` instead of a bare `test_heat`. See `BUILD_ESP32_32E.md`. Applies to current Buffy-bridge32E firmware (review items 1-20 applied, dual-core CAN split with CAN task on core 1 at priority 10 and app loop on core 0, 1 MHz SPI, shared RAM file, software filter, non-blocking TWAI TX, battery API, and new serial tests added).

This plan uses serial commands only. It starts with the 500k heater bus, then checks the 250k Firefly bus, then runs a LIVE bridge test.

**Why the plan says these things (2026-12-25):** `HELLO` ends by itself after 20 s and sends no extra OFF, so the plan no longer tells you to send `OFF` at the end. `ERRLOG_CLEAR` is optional because the log is history and is only cleared when the user asks. `STOP_BRIDGE_SILENT` is listed manual-only with a warning because it sends no OFF and the heater may keep running. Wait for the normal 12 s OFF gap before heat; the 15 s value is the minimum gap between control changes, not the OFF wait. When ambient returns, LIVE control resumes on fresh room data; the 120 s wait applies only to missing mode/setpoint frames. These fixes keep the steps matched to the current code.

**Stop rule:** at any point, if a result is not what this plan says, stop. Do not go to the next stage. Send `STOP_ALL`, then `RESET_PASSIVE` when safe, and record what happened. If the heater is running, use `STOP_BRIDGE` or `OFF` first and wait for idle.

**Manual-only commands:** `RESET_PASSIVE`, `CLEAR_FRAMES`, `STEP_NEXT`, `STEP_PREV`, `ERRLOG_CLEAR`, `SIM_COOLING`, `HB500`, `TEST_OFF`, `STOP_ALL_AND_OFF`, `STOP_BRIDGE_SILENT`, `HELLO`, `HEAT`, `OFF`, `TXQUEUETEST` and `MCPTX` have no web button. `RESET_PASSIVE` is a hard reset. It cancels a run or stop at once and sends no OFF frames. Do not use it while the heater may be burning; use `STOP_BRIDGE` or `FORCE_OFF` and wait for idle first. `STOP_BRIDGE_SILENT` stops at once and sends no OFF; the heater may keep running. Old names (`RESET`, `CLEAR`, `NEXT`, `PREV`, `ERRCLEAR`, `TEST COOL`) still work.

---

## Stage 0 - Setup and baseline (no CAN TX)

### Hardware and PC setup

- ESP32-DevKit-32E on its CH340G COM port. No other serial monitor open.
- 500k bus wired: TWAI TX=26, RX=25 through SN65HVD230. Confirmed 2026-12-30: D26 to CTX, D25 to CRX. Heater bus powered.
- 250k bus wired: MCP2515 with INT=18, SCK=19, MOSI=21, MISO=22, CS=23 through the TXS0108E: INT `D18-A8/B8`, SCK `D19-A7/B7`, MOSI `D21-A6/B6`, MISO `D22-A5/B5`, CS `D23-A4/B4`. Keep 3.3 V on side A (VCCA) and 5 V on side B (VCCB). Common ground. See `WIRING_ESP32_32E.md` and the pictures `esp32-s32e.png`, `TXS0108E.png`, `MCP2515.png` in this folder.
- Notify LED on GPIO 33 (`D33`). See `WIRING_ESP32_32E.md`.
- This firmware is for the 32E board. It was flashed on **2026-12-31 (boot 34)** with the core fix and verified with heat ON: CAN task on core 1 (priority 10), app loop on core 0, MCP SPI at 1,000,000 Hz, `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`, `txFailed=0`. Stable heat run: `rx250All=35398`, `tx500=8482`; CANable 250k room frames 14-16 per 15 s, max gap 2.015 s. Earlier 2026-12-30 checks passed: `PINLOOP` D25-D26 jumper test, and `LISTEN500` heard heater frames (291 in 10 s, `twaiErr=0`) after the TX/RX GPIO fix (TX=26, RX=25). Web stages below are still pending. The old S3 board is not used for this plan.
- Terminators in place on both buses. Check 120 ohm between CANH and CANL when power is off if in doubt.
- EasyStart Pro (OEM 500k controller) state is listed in each stage.
- Safe area around the heater. Know where heater power can be removed if needed.

### Commands

```
DEBUG ON
KILOVER
SELFTEST
TESTLIST
CANCORE
BATTERY
BATTERYTEST
SOFTFILTERTEST
STATUS
ERRLOG
```

### Pass

- `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`.
- `TESTLIST` prints the ordered tests, new dual-core checks first, then all old tests.
- `SELFTEST` ends with `fail=0` and `[SERIAL] ok=1` (now includes battery decode, software filter, ring sizes, and dual-core handle checks).
- `CANCORE` shows the CAN task running on **core 1** (priority 10), loop counter and shared file fields, battery status, TX queue and MCP request counters, software filter list, and hardware accept-all note. Boot shows `[CORE] app loop running on core 0`, `[CORE] CAN task started on core 1 only (priority 10)`, and `[MCP MODE] NORMAL ... at 1000000 Hz SPI`.
- `BATTERYTEST` and `SOFTFILTERTEST` both end `PASS` and `ok=1`.
- `BATTERY` shows `valid=0 voltage=none` before any 12 V DGN `1FFFD` frame; that is normal with no bus traffic yet.
- `STATUS` shows `live=0`, `phase=Passive Listen`, `mcpPhase=MONITOR`.
- Record these baseline numbers: `rx250`, `rx500`, `tx500`, `txFailed`, `rxOverflows`, `twaiMiss`, `twaiErr`.

### Stop if

- `SELFTEST` fails.
- `CANCORE` shows the CAN task missing or stalled.
- The board resets or serial stops.
- `tx500` rises during passive setup.

---

## Stage 0b - CAN core shared-file check and battery API (no CAN TX)

### Goal

Prove the new dual-core split works before any bus TX: the CAN core must fill
the shared RAM file, and the new serial/battery checks must pass.

### Setup

- Same wiring as Stage 0. 250k MCP2515 and 500k TWAI connected.
- EasyStart Pro can stay connected for this read-only stage if it is awake
  (it helps make 500k traffic).

### Commands

```
CANCORE
CANCORETEST 3          (alias CANFILETEST 3; drains shared rings, no TX)
BATTERY
BATTERYTEST
SOFTFILTERTEST
TXQUEUE
LISTEN250KF
(wait 10 seconds for Firefly frames)
CANCORE
CANFILETEST 3
STOP_ALL
BATTERY
```

Optional browser check (PC on bridge AP): open `http://192.168.4.1/api` and
`http://192.168.4.1/api/battery`.

### Pass

- `CANCORE` shows `task=running`, `core=1`, loops rising, and the shared rings
  and counters. `twaiStatus` fields are present. The boot log shows the app loop
  on core 0 and MCP SPI at 1,000,000 Hz.
- `CANFILETEST 3` prints PASS with `loops=+...`, and `version=+...` or frame
  counters rising. With no 250k/500k traffic it may FAIL with a clear hint;
  that is not a code failure, it means no frames arrived. Run `LISTEN250KF` or
  wake the EasyStart Pro, then repeat.
- `BATTERYTEST` and `SOFTFILTERTEST` end PASS and `ok=1`.
- `BATTERY` live value is a 12 V-system reading (about 12-14 V), `sa=AF`
  preferred when that source is present, `dgn=1FFFD`.
- `CANFILETEST 3` after `LISTEN250KF` shows filtered 250k frames entering the
  shared file (version rises); `rx250All` also rises on any 250k activity.
- `/api/battery` returns JSON with `ok:true` and `batteryVoltage` about 12-14 V;
  `/api` shows the same value. This value is read-only and not used by bridge
  logic.
- `STOP_ALL` sends no frame.

### Stop if

- CAN task is missing/stalled, or the board resets when the CAN core runs.
- `CANFILETEST` fails even with known 250k and 500k traffic on the buses.
- Shared file counters stop rising while traffic is present.
- `BATTERY` shows a value outside 6-18 V or rejects a valid 12 V frame.
- `rxOverflows` climbs without recovery, or `tx500` rises during this stage.

---

## Stage 1 - 500k bus simple watch (no bridge TX)

### Goal

Make sure the bridge hears the heater bus correctly before it sends anything.

### Setup

- Bridge passive: send `RESET_PASSIVE`, then `STATUS`.
- EasyStart Pro connected to the 500k bus.
- Heater is idle. Wake the EasyStart Pro or heater with one button press if the bus is quiet.

### Prompt user

> Please wake the EasyStart Pro or heater now. Keep the bridge passive. Tell me when the screen is awake.

### Commands while the bus is active

```
CLEAR_FRAMES
STATUS
FRAMES 500
STATUS      (repeat every 1 second for 10 seconds)
FRAMES 500 RX
FRAMES 500
```

### Pass

- `rx500` goes up over the 10 seconds.
- `tx500`, `txFailed` do not change.
- `STATUS` shows `heaterState=0x03` `heaterFault=0x00` when the heater is plain idle.
- `agesMs heaterStatus` and `heaterAlive` are small (under about 1000 ms) while the heater is awake.
- `twaiMiss` and `twaiErr` stay at baseline or move by only a few counts.
- `FRAMES 500 RX` shows recent frames with ID `0x2C4` and/or `0x625` and small ages.
- `0x2C4` bytes look like state `03`, sub-state `00`, fault `00`.
- `FRAMES 500 TX` shows no frames, or only old frames from earlier tests.

### Stop if

- `rx500` does not go up while the EasyStart Pro is awake and the heater is powered.
- `tx500` goes up (bridge sent a frame without a test command).
- `heaterState` is not `0x03` while the heater should be idle.
- `heaterFault` is not `0x00`.
- `twaiMiss` or `twaiErr` climbs over a short time.
- Serial output stops or the board resets.

If this stage fails, do not run any 500k TX test. Check wiring, termination, power, and common ground first.

---

### Test 1b - Listen-only 500k test (`listen500` / UI "Listen 500k only")

This button is directly under Stop all on `/test-500k`. It listens until Stop all tests and sends no CAN frame. It has no time limit.

```
listen500
(observe, then press Stop all tests)
```

### Pass 1b

- `[TEST LISTEN500] Started: listening on the 500k bus until Stop all tests (no TX).`
- After Stop all tests the UI Last Test Result shows plain text like: `Heard 123 500k frames in 10.3 s (stopped manually). Heater status 0x2C4: 12. Heater heartbeat 0x625: 111. Other IDs: 0.`
- `tx500` does not change during the test.
- If no frames are heard, the result says: `Heard no 500k frames in 10.3 s (stopped manually). Check heater power, CANH/CANL wiring, common ground and terminators.`

### Stop 1b if

- The test shows FAIL (no frames) or the bus counters/errors climb.

---

## Stage 2 - 500k wake and keep-alive response (TX, no heat)

### Goal

Check that the bridge can send on the 500k bus, get ACKs, and see the heater respond to wake/keep-alive traffic. No HEAT command is sent in this stage.

### Setup

- Heater plain idle: `heaterState=0x03`, `heaterFault=0x00`, fresh status.
- Disconnect or fully turn off the EasyStart Pro so it does not talk on the 500k bus with the bridge.
- Record `tx500`, `txFailed`, `rx500` from `STATUS`.

### Prompt user

> Please disconnect or power off the EasyStart Pro on the 500k bus. Leave the heater powered and idle. Tell me when it is off.

### Test 2a - One wake frame (`wake500`)

```
RESET_PASSIVE
STATUS
wake500
(wait 2 seconds)
STATUS
FRAMES 500 TX
FRAMES 500 RX
```

### Pass 2a

- `[TEST WAKE500] OK: queued 0x60D wakeup frame (heartbeat).` and `[SERIAL] ok=1`.
- `tx500` goes up.
- No `[NO ACK] Frame 0x60D ... NOT acknowledged` line.
- `txFailed` does not go up.
- `FRAMES 500 TX` shows `0x60D` with fresh age.
- Heater state stays idle if it sends status. A single wake frame may not wake a sleeping heater. That is OK in 2a.

### Stop 2a if

- `[NO ACK]` appears.
- `txFailed` goes up.
- `twaiErr` climbs.
- Heater reports a fault or non-idle state.

### Test 2a-2 - Wake burst (`burst500` / UI "Send wake burst")

This sends the OEM quiet-bus wake burst: 0x60D flat out for 87 ms. No OFF, no config set, no heat. It is the button directly under "Send heartbeat wakeup" on `/test-500k`.

```
RESET_PASSIVE
STATUS
burst500
(wait 2 seconds)
STATUS
FRAMES 500 TX
```

### Pass 2a-2

- `[TEST WAKEBURST] PASS: Sent <n> frames of 0x60D in <m> ms. All frames were acknowledged on the 500k bus.` and `[SERIAL] ok=1`.
- The UI Last Test Result shows the same plain sentence.
- `tx500` jumps by about 300 frames in 87 ms.
- No `[NO ACK]` line; `txFailed` does not go up.
- Heater state stays idle if it sends status. No heat starts.

### Stop 2a-2 if

- `[TEST WAKEBURST] FAIL: ... NO ACK ...` appears, or the "No frame ACK" popup shows.
- `txFailed` or `twaiErr` climbs.
- Heater reports a fault or non-idle state.

### Test 2b - Keep-alive and init (`HELLO`, 20 seconds)

`HELLO` sends the init burst, heartbeat `0x60D`, and IDLE command for 20 seconds.

```
CLEAR_FRAMES
HELLO
STATUS       (every 2 seconds during the 20 seconds)
FRAMES 500 RX
FRAMES 500 TX
```

After 20 seconds the board prints `HELLO finished; monitoring only.`

### Pass 2b

- `HELLO: init burst + heartbeat + IDLE command for 20 s.` and `[SERIAL] ok=1`.
- `tx500` goes up quickly and then keeps going during the 20 seconds.
- No `[NO ACK]` lines.
- `txFailed` does not go up.
- Heater replies with `0x625` and/or `0x2C4`; `rx500` goes up.
- `STATUS` shows heater `heaterState=0x03`, `heaterFault=0x00` (idle, no fault).
- `FRAMES 500 TX` shows `0x60D`; `FRAMES 500 RX` shows `0x2C4` and `0x625`.
- After 20 seconds `HELLO` ends by itself and stops TX. No extra OFF command is needed: its command frames were already OFF/IDLE during the 20 s. (`OFF` only stops a running HELLO early and sends no OFF at that point.) Then send `STATUS`, `FRAMES 500`, and `RESET_PASSIVE`; verify idle and passive.

### Stop 2b if

- No ACK or `txFailed` goes up.
- Heater does not reply and does not show fresh `0x625` or `0x2C4`.
- Heater enters any state other than idle, or any fault appears.
- `fanConfirmed=yes` or the heater starts heating. This stage must not heat.
- Serial stops or the board resets.

Do not go to Stage 3 if Stage 2 fails.

---

## Stage 3 - Manual 500k heat test like the UI (`TEST_HEAT`)

### Goal

Start a short heat run the same way as the 500k page **Test Live HEAT** button, confirm the heater starts and follows the ambient temperature, then stop it the normal way.

`TEST_HEAT` is a manual test, not LIVE. Bridge rules do not block it. It needs:
- fresh Firefly ambient temperature from 250k, OR a fake ambient value set with `AMBIENT <F>`,
- no `g_heaterFaultLockout` from an earlier test fault.

It does not need fresh heater status or plain idle. It now uses the same proven OEM start sequence as `oem_heat`: listen 2 s on 500k, quiet-bus 87 ms 0x60D cold-start wake burst, then OEM microsecond rhythm and 4 config groups. The 500k bus remains the focus of this stage.

### Prompt user

> I am about to start a real heat test on the heater. Please make sure the heater area is safe and clear, the EasyStart Pro is still off, and the 250k Firefly ambient sensor is connected. Tell me when I can start.

### Pre-check commands

Optional: send `ERRLOG_CLEAR` only if the user asks to clear old errors. Do not clear the log by default.

```
RESET_PASSIVE
DEBUG ON
STOP_ALL
STATUS
LISTEN250KF
(wait for 0x1FF9C ambient frames, then:)
STATUS
```

### Pass pre-check

- `LISTEN250KF` says `[LISTEN250KF] OK` and `[SERIAL] ok=1`.
- `STATUS` shows `roomFresh=1`, `roomF=<a real temperature>`, `agesMs room` under 20000, `heaterState=0x03`, `heaterFault=0x00`, ages `heaterStatus`/`heaterAlive` small.
- `ffSpF` is the Firefly setpoint value (Firefly UI range 50-90 F; OEM controller range 41-100 F). The bridge does not clamp it.
- `tx500` is still at baseline before the heat command.

### Stop before heat if

- No fresh ambient (`roomFresh=0` or room age over 20 s).
- Heater is not plain idle.
- Any heater fault is present.
- `LISTEN250KF` fails.

### Start test

Pick the setpoint you want, for example 75 F. Use a value in the OEM controller range 41-100 F (Firefly UI range 50-90 F). A test setpoint below 41 F or above 100 F is rejected with a plain message and `ok=0` (no TX). Fake ambient is optional; set `AMBIENT 65` for fake ambient (OEM range 41-100 F; out of range is rejected with `ok=0`), or leave Firefly ambient fresh.

```
CLEAR_FRAMES
TEST_HEAT 75
(watch serial for the first 5 seconds)
STATUS       (every 2 seconds for 30 to 90 seconds)
FRAMES 500 TX
FRAMES 500 RX
```

### Expected at start

- `[TEST HEAT] ok=1 setpoint=75.0F ambient=<room>F ... (OEM start: listen 2 s, wake burst, OEM rhythm...)` and `[SERIAL] ok=1`.
- First 2 s: no 500k TX yet; `[OEM HEAT] Listen done: ...` then a silent bus starts the 87 ms wake burst (`[OEM HEAT] Bus silent. Start 87 ms 0x60D wake burst like OEM.`).
- TX traffic starts after the listen: `tx500` goes up, `txFailed` stays at baseline or 0.
- `FRAMES 500 TX` shows:
  - `0x60D` heartbeat frames with the OEM cold-start bytes when the bus was silent (`10 78 ...`), fresh age,
  - `0x54` HEAT command (`09 05`) and `0x65` status burst right after the wake burst,
  - config frames including `0x62`, `0x63` in 4 groups 150 ms apart from about 2 s after TX start.
- `FRAMES 500 RX` shows `0x2C4` state changes: `0x08` (heat start) then `0x09` (heating). `0x625` stays fresh.
- `STATUS` shows `heaterState=0x08` then `0x09`, `heaterFault=0x00`, `fanConfirmed=yes` after `0x09`.
- The room value in `STATUS` stays fresh if the 250k bus is still listening.

### Stop test normally

Use one of:
- `STOP_ALL`: normal heat-test stop. Sends OFF until the heater reports idle.
- `OFF`: same stop path when a run is running.
- `SEND_OFF`: send OFF now.
- `FORCE_OFF`: start the OFF-until-idle sequence.

Expected stop:
- `[STOP ALL] OK: heat test stopped. Sending OFF until heater reports IDLE (normal shutdown).`
- `tx500` keeps rising while OFF and heartbeat are sent.
- Heater leaves heating and goes through cooldown back to `heaterState=0x03` `heaterFault=0x00`.
- Then traffic stops (LIVE idle sleep is 10 seconds; test stop waits for idle).
- `STATUS` ends `phase=Passive Listen`, `live=0`, `mcpPhase=MONITOR`.

### Stop immediately if

- No ACK, `txFailed` climbs, or `twaiErr` climbs.
- `TEST HEAT` is blocked for any reason. Read the block line and stop.
- Heater does not reach heating (`heaterState=0x09` / `fanConfirmed=yes`) and the bridge stops the test after about 90 seconds.
- Heater state or fault is not expected.
- Any unexpected heater, fan, or serial behavior happens.
- The heater does not return to idle after `STOP_ALL` / `OFF`. Use heater power only if it is unsafe.

After idle, send `STOP_ALL`, `RESET_PASSIVE`, `STATUS` and confirm passive.

---

## Stage 4 - 250k Firefly bus check before LIVE

### Goal

Make sure the bridge sees every 250k Firefly frame it needs before it goes LIVE. Do not go LIVE in this stage.

### Setup

- Bridge passive, heater idle.
- 250k Firefly bus connected and powered. Firefly thermostat connected and awake.
- EasyStart Pro still off the 500k bus.
- 500k bus quiet; record `tx500`.

### Test 4a - Filtered listen

```
RESET_PASSIVE
LISTEN250KF
STATUS       (after 5, 10, 20 seconds)
FRAMES 250K
```

### Pass 4a

- `[LISTEN250KF] OK` and `[SERIAL] ok=1`.
- `STATUS` shows `mcpListening=1`, `mcpFiltered=1`, `rx250` goes up. Hardware
  filters are off (accept-all on MCP2515); the CAN core software-filters 250k
  frames to the 6 Firefly DGNs plus `1FFFD`.
- `last250kId` is one of the Firefly IDs (`0x19FF...`), not a foreign ID.
- `FRAMES 250K` shows Firefly frames with DGN `1FFE2` (mode/setpoint) and `1FF9C` (ambient). DGN `1FEF9` may also appear.
- `roomFresh=1`, `roomF` is close to the real room temperature, room age under 20 s.
- `ffMode` matches the Firefly panel.
- `ffSpReq` and `ffSpF` are valid temperatures; ages `thermostat`/`setpoint` are fresh (under about 120 s, normally a few seconds).
- `rxOverflows` does not keep rising. `tx500` does not change.

### Test 4b - Accept-all check

```
CLEAR_FRAMES
LISTEN250K
(watch 10 seconds)
STATUS
FRAMES 250K
STOP_ALL
STATUS
```

### Pass 4b

- `[MCP FILTER] ACCEPT-ALL masks=0 PASS` and `[LISTEN250K] OK`.
- Foreign IDs may appear in serial lines and `FRAMES 250K` during `LISTEN250K`
  (for example `0x18...`). This is expected in accept-all; `LISTEN250KF`
  software-filters them out.
- Firefly mode, room, and setpoint still decode.
- `STOP_ALL` says `No frame sent.` and `[SERIAL] ok=1`.
- `STATUS` shows `mcpListening=0`, `mcpFiltered=0`, `tx500` unchanged.

### Test 4c - Re-filter and confirm clean

```
RESET_PASSIVE
LISTEN250KF
(wait 10 seconds)
STATUS
FRAMES 250K
```

### Pass 4c

- Filtered listen starts again (`LISTEN250KF`).
- Only Firefly frames appear in the filtered shared ring / listen view; no foreign IDs.
- `CANFILETEST 3` shows the CAN core filling the shared file while filtered listen runs.
- `roomFresh=1`, mode and setpoint fields stay fresh.

### Prompt user - Firefly heat command

> Please set the Firefly thermostat to HEAT and set the desired heat setpoint now (for example 75 F). Keep the 250k bus connected. Tell me when the panel shows HEAT and the setpoint.

### Check after the prompt

```
STATUS       (repeat every 1 second for 5 seconds)
FRAMES 250K
```

### Pass after prompt

- `ffMode=HEAT`.
- `ffSpReq=<your setpoint>`, `ffSpF=<your setpoint>`, `ffSpOor=0`.
- `ffMode` and setpoint ages are fresh.
- `roomFresh=1`, `cool=0`, `coolSim=0`.
- `live=0`, `mcpPhase=MONITOR`, `tx500` still unchanged.

### Setpoint pass-through check (no clamp)

> Set the Firefly panel to a value near a limit of its UI range (for example 50 F or 90 F) for 5 seconds, then tell me. Do not use a value outside the OEM controller range 41-100 F.

Expected:
- `ffSpReq=<panel value>`, `ffSpF=<same value>`, `ffSpOor=0`.
- No `Setpoint out of range` entry in `ERRLOG` for values inside 41-100 F.
- The bridge sends the same setpoint value to the heater (check `FRAMES 500 TX` `0x54` if needed).
- If a value outside 41-100 F is ever sent, expect `ERRLOG` `Firefly <X>F out of range 41-100F; keeping <Y>F` (or `ignored`), `ffSpOor=1` when a previous valid value exists, and no TX with the bad value.
- Then set the panel back to the desired value.

### Stop before LIVE if

- Any required Firefly frame is missing or stale.
- `roomF`, `ffMode`, or setpoint decode looks wrong.
- Filtered listen lets foreign IDs through, or accept-all floods overflows without recovery.
- Firefly setpoint is out of range and you did not plan to test it.
- `tx500` changes while not LIVE.

---

## Stage 5 - LIVE bridge test

### Goal

Let the bridge control the heater from the Firefly. Start short, verify each step, and stop with `STOP_BRIDGE`.

### Setup

- Stage 4 passed and 250k filtered listen is active.
- Firefly is in HEAT at the desired setpoint.
- Heater is plain idle with no fault.
- EasyStart Pro is off/disconnected from 500k.
- Area around heater is safe.
- Record baseline `tx500`, `rx500`, `rx250`, `txFailed`.

### Prompt user

> Please confirm: the Firefly panel is in HEAT at <setpoint> F, the EasyStart Pro is off the 500k bus, and the heater area is safe. Reply when ready and I will start LIVE.

### Start LIVE

```
CLEAR_FRAMES
GO LIVE
STATUS       (every 2 seconds for the first 30 seconds)
FRAMES 500 TX
FRAMES 500 RX
```

### Pass - first 30 seconds

- `GO LIVE active — continuous bridge TX enabled on 500k heater bus.` and `[SERIAL] ok=1`.
- `STATUS` shows `live=1`, `phase=LIVE BRIDGE`, `livePending=0`, `liveSleep=0`.
- `tx500` goes up; `txFailed` stays at baseline or 0.
- About 2 seconds after start, 4 config groups appear in `FRAMES 500 TX` (`0x62`, `0x63`, `0x66`, etc. with fresh ages).
- If the bus was quiet, the 87 ms wake burst appears.
- `0x60D` heartbeat frames run every about 100 ms.
- Heater starts after the normal 12 second OFF gap (and rate limit). It goes `0x08` then `0x09`.
- `STATUS` shows `ffMode=HEAT`, `ffSpReq=<setpoint>`, `ffSpF=<setpoint>`, `ffSpOor=0`, `roomFresh=1`.
- `heaterFault=0x00`, `fanConfirmed=yes`.
- `FRAMES 500 TX` shows HEAT command frames (`0x54` flags `09 05`) for your setpoint.
- No controller conflict: no other `0x60D`/`0x54` frames from the EasyStart Pro.

### Live follow checks

1. **Firefly OFF:** prompt user to set Firefly to OFF.
   - Expected within about 15 seconds: bridge sends OFF (`0x54` flags `08 00`), heater stops and returns to idle `0x03`, `heaterFault=0x00`.
   - Then prompt user to return Firefly to HEAT at the desired setpoint.
   - Expected: bridge waits the normal 12 second OFF gap (and rate limit) and starts heat again; heater reaches `0x08` then `0x09`.
2. **Setpoint change (optional):** while heating, prompt user to change setpoint by 10 F.
   - Expected: bridge keeps the old setpoint for 30 seconds, then sends the new value and re-starts heat. `settleRemS` in status/UI can show the remaining time.
   - Do not change the setpoint while the heater is off; it should apply directly.

### Stop LIVE normally

```
STOP_BRIDGE
```

Expected:
- LIVE stops, bridge sends OFF until the heater reports idle.
- `STATUS` ends `live=0`, `phase=Passive Listen`, heater idle `0x03`, fault `0x00`.
- Then `STOP_ALL`, `RESET_PASSIVE`, `STATUS`.

### Stop immediately if

- Heater fault appears or state is not expected.
- `txFailed` climbs or bus errors climb.
- Heater ignores Firefly OFF or will not go idle.
- Setpoint or mode sent to heater does not match the Firefly.
- Heater starts when Firefly is OFF, or does not start when Firefly is HEAT and conditions are good.
- Any unexpected frame, fuel, fan, or heater behavior.

Recovery while LIVE: `STOP_BRIDGE` stops LIVE and sends OFF; `FORCE_OFF` sends OFF until idle while staying LIVE; `FORCE_OFF_STOP` stops LIVE first, then sends OFF until idle. Use heater power only if unsafe.

---

## Stage 6 - Advanced live rule tests (optional, after Stage 5 passes)

### Live session order (user plan, 2026-12-26)

1. **500k tests first (UI, user-led).** The user runs the 500k tests from the
   web UI. The assistant only monitors serial on COM5 and records results. Do
   not run `live_autotest.ps1` yet.
2. **LIVE bridge.** After the 500k tests pass, test LIVE mode with the real
   Firefly and heater.
3. **Automated tests last.** If the 500k tests and LIVE bridge tests work, stop
   the heater, reset everything (stop LIVE, Stop all tests, wait for heater
   idle, then board reset or `RESET_PASSIVE` to passive listen), and then the
   assistant runs `live_autotest.ps1` from `LIVE_AUTOTEST_PLAN.md`.

Run one at a time. Each test needs a fresh idle start. Stop on any failure.

The LIVE tests below can be driven by the automated runner `live_autotest.ps1`
(plan: `LIVE_AUTOTEST_PLAN.md`). It sends the serial commands, waits for
physical actions, polls `STATUS`/`ERRLOG`, and writes PASS/FAIL to
`LIVE_AUTOTEST_LAST_RUN.log`.

### 6a. 250k Firefly loss just after LIVE

1. `STOP_BRIDGE`, wait idle, `RESET_PASSIVE`; Firefly still connected.
2. `GO LIVE`; within 5 seconds, prompt user to disconnect/cover the Firefly 250k bus (or power it off).
3. Watch serial/status for 60 s start wait.
4. Expected: bridge keeps sending; logs `250k` issue; runs accept-all test after the wait; if any frames arrive, waits longer (`LIVE_250K_ANY_WAIT_MS=60 s`); if no frames, logs timeout and stops the heater with OFF.
5. Pass: heater stops normally and error log has the right entries. `tx500` follows the expected stop.

### 6b. 250k loss after running for a while

1. Go LIVE with Firefly HEAT; let heater heat for at least 30 s.
2. Prompt user to disconnect the Firefly 250k bus.
3. Expected: wait 30 s (`LIVE_250K_LOSS_WAIT_MS`), then accept-all test for 12 s.
4. Any 250k frames: wait 60 s more. No frames: timeout and stop heater.
5. Reconnect Firefly; expected: bridge logs Firefly return and resumes after the return delay.

### 6c. Missing ambient / room timeout

1. Go LIVE with Firefly HEAT.
2. Stop ambient frames only (or cover/remove ambient source) while mode/setpoint remain.
3. Expected: use last ambient value for 20 s, log warning; at 60 s log room timeout and stop heater.
4. Restore ambient; expected: room data becomes fresh again and normal LIVE control resumes (subject to OFF gap and rate limits). The 120 s wait applies only to missing mode/setpoint frames, not to ambient.

### 6d. GO LIVE during a manual heat test (pending LIVE)

1. `RESET_PASSIVE`; `LISTEN250KF` for ambient; `TEST_HEAT 75`; wait until heater is heating.
2. Send `GO LIVE`.
3. Expected: popup/serial says LIVE is pending; heat test stops with normal OFF-until-idle; when idle, LIVE starts automatically; `livePending` goes `1` then `0`.

### 6e. Rule 21: LIVE heater failure turns Firefly heat OFF (NOT run yet)

1. Code must be flashed first (ask the user). Keep the heater area safe; use a safe way to make the heater fail to start (for example heater fuel/power off with the Firefly still asking HEAT).
2. `GO LIVE` with Firefly in HEAT, fresh ambient and setpoint. Watch serial for `[LIVE] Heat attempt watch started: waiting for heater HEATING.`
3. Expected after about 4 minutes with no HEATING: serial `[LIVE] HEATER FAIL: heater did not reach HEATING in 4 min. Firefly heat OFF sent. New Firefly HEAT allowed in 30 s.` and `[FF UI] Sent Firefly heat OFF (panel frame 1FEF9: 81 FF FF FF FF FF FF 01).` The Firefly UI must show heat OFF. `ERRLOG` must show `Heater failed to start, FF off` (id 14) and `Firefly heat set OFF (heater fail)` (id 15).
4. Expected: bridge stays LIVE (does not go passive or set fault lockout) and sends OFF to the heater. Wait 30 s, set Firefly UI to HEAT again. Expected: a brand-new 4 minute attempt starts, with a new `[LIVE] Heat attempt watch started...` line.
5. Optional fault case: if the heater reports a fault for 15 s, expected: Firefly heat OFF, `Heater fault` (id 2) and `Firefly heat set OFF (heater fail)` (id 15) in `ERRLOG`, bridge stays LIVE, new Firefly HEAT allowed after 30 s.
6. Stop safely with `STOP_BRIDGE` / `FORCE_OFF` as needed. Record what the Firefly UI showed.

---

## Final wrap-up

```
STOP_ALL
RESET_PASSIVE
DEBUG ON
STATUS
ERRLOG
```

- Confirm `phase=Passive Listen`, `mcpPhase=MONITOR`, `live=0`, heater idle/fault 0, listening off.
- Save serial log and note results for each stage.
- Do not clear the error log unless the user asks.
- Update `COMPUTER_TRANSFER_BUFFY.md` and `Buffy-bridge/SERIAL_TESTING.md` with the results.
