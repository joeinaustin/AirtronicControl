# LIVE automated test plan (next live test run)

Date: 2026-12-26, copied to Buffy-bridge32E on 2026-12-29.
Runner: `Buffy-bridge32E/live_autotest.ps1` (same folder as this plan).
Status: plan and script written; **not yet run on hardware**. The plan records S3 project history; the 32E board is not flashed or tested yet.

This plan covers the open LIVE tests from the 2026-12-26 review:

- Normal follow: Firefly HEAT starts heat, Firefly OFF stops heat.
- Idle sleep and wake.
- Force OFF.
- 250k Firefly loss and recovery.
- Room ambient timeout and mode/setpoint timeout.
- Rule 21: heater fault turns Firefly heat OFF, bridge stays LIVE, new HEAT
  allowed after 30 s.
- UI lockup / "Failed to fetch" watch (optional HTTP polling).

## Run order for the live session (user plan, 2026-12-26)

Do the steps in this order. Do not start the automated runner until step 3.

1. **500k tests first (UI, user-led).** The user runs the 500k tests from the
   web UI. The assistant only monitors serial on COM5 and records what happens.
   Do not run `live_autotest.ps1` during this step. Close the serial monitor
   before any flash, then reopen it after the flash.
2. **LIVE bridge.** After the 500k tests pass, test LIVE mode with the real
   Firefly and heater.
3. **Automated tests last.** If the 500k tests and LIVE bridge tests work, stop
   the heater, reset everything (stop LIVE, Stop all tests, wait for heater
   idle, then board reset or `RESET_PASSIVE` to passive listen), and then the
   assistant runs `live_autotest.ps1` from this plan.

## Manual results already covered (2026-12-26)

Seen manually on the real heater with EasyStart Pro disconnected:

- 500k: WAKE500 no ACK (expected); WAKEBURST PASS; OEM HEAT 80F/65F reached
  HEATING and warmed; Stop all returned the heater to IDLE after 233 s.
- OEM HEAT with FF ambient 80F: started from a silent bus with Firefly ambient
  (59.4 F), reached HEATING, hot air. Firefly ambient changes were forwarded in
  `0x54` and `0x65` (seen at 60.1 F).
- LIVE: GO LIVE, idle sleep, Firefly HEAT 70F wake and HEATING, Firefly ambient
  forwarded. Firefly OFF: 15 s settle, HEAT OFF, cooldown to IDLE, idle sleep.
- Decoder bug found during the manual run: Firefly status frames alternate
  `91 00/02` and `81 ... 40/01`. The bridge read the mode from byte 1 on both
  frame types, so `ffMode` flipped between HEAT and OFF. This caused one heater
  restart after Firefly OFF. **Fixed in the working tree 2026-12-26** (mode now
  only from `0x91` frames; `0x81` updates setpoint only) and compiled, but NOT
  flashed. Retest T2 and run T4-T6 only after this build is flashed.

T1 (LIVE HEAT start/setpoint) and T3 (wake on HEAT) were covered manually.
T2 was observed but needs a clean retest after the Firefly decoder fix.

## What is automatic

The runner owns COM5 and drives the bridge. It:

1. Starts and stops tests with serial commands (`GO LIVE`, `FORCE_OFF`,
   `STOP_BRIDGE`, `STATUS`, `ERRLOG`).
2. Watches serial log lines (`[LIVE]`, `[FORCE OFF]`, `[ERRLOG]`,
   `[FF UI]`, `[FIREFLY]`) and polls `STATUS`.
3. Decides PASS or FAIL for each check and writes one log file plus a summary.

You do **not** type commands or report status. For a few tests a physical
change is required (Firefly panel button, unplug the 250k bus, make the heater
fault). The runner prints one `>>> ACTION:` line, waits, and detects the change
by itself. No key press is needed. If the change does not happen before the
timeout, that check is recorded as FAIL.

## Before the run (setup once)

1. The latest build (commit `91acb5c`, 2026-12-26) is flashed on the S3 at
   COM5. Confirm the boot log (`KILOVER v6 ...`, AP URL, TWAI ready). Ask the
   user before flashing again. Item 1 (4-minute LIVE "wait for HEATING"
   timer) is still open; see the Rule 21 note below.
2. Heater area is safe and clear. Heater is connected and idle.
3. EasyStart Pro is off or disconnected from the 500k heater bus.
4. Firefly panel is powered and awake on the 250k bus.
5. Close the Arduino serial monitor. The runner needs COM5 alone.
6. For the UI watch: connect the PC to the bridge Wi-Fi AP and add `-HttpWatch`.
   Without it the serial tests still run and the UI watch is skipped.
7. This runner is the LAST step. Do not start it until the user's UI 500k
   tests and LIVE bridge tests passed, the heater is stopped, and the bridge
   is reset to passive listen with the heater idle.

## Run

From the project root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Buffy-bridge32E\live_autotest.ps1
```

Options:
- `-Port COM5` (default)
- `-AdoptLive` (keep a bridge that is already LIVE; do not STOP_BRIDGE first)
- `-SkipBasics` (skip T1-T3 already covered by the manual run 2026-12-26)
- `-Skip250kLoss` (skip T5)
- `-SkipRule21` (skip T6)
- `-HttpWatch` and `-BridgeUrl http://192.168.4.1` (poll `/api/status` every 2 s)
- `-LogPath <file>` (default `Buffy-bridge/LIVE_AUTOTEST_LAST_RUN.log`)

The runner stops LIVE in a `finally` block with `STOP_BRIDGE` and waits for
idle, even after a failed check.

## Preconditions checked by the runner

- Board answers serial; `DEBUG ON` is set.
- Bridge state: with `-AdoptLive`, a bridge that is already LIVE is kept. Without
  it, the runner sends `STOP_BRIDGE` and waits for passive listen and plain idle
  heater (up to 7 minutes). With `-SkipBasics`, the current LIVE idle sleep is
  accepted; T4 is the first test and waits for Firefly HEAT and HEATING.
- Heater is plain idle (`heaterState=0x03`, `heaterFault=0x00`).
- Firefly room data is fresh (`roomFresh=1`).
- Firefly is in HEAT (`ffMode=HEAT`) with a setpoint in 41-100 F and at least
  1 F above the room temperature, so the heater has a reason to start. If not,
  the runner prints an ACTION line and waits up to 180 s.

## Tests

### T0. Firefly mode decode stability (HEAT)

Precondition: Firefly in HEAT (room fresh). Runner samples `ffMode` at start,
6 s, and 12 s, and counts `[FIREFLY] Thermostat opMode=` log lines in that
window.

Pass checks:
- `STATUS ffMode=HEAT` at all 3 samples.
- Zero opMode transition log lines in 12 s.

This catches the 2026-12-26 bug where paired `0x81` status frames flipped
`ffMode` HEAT/OFF.

### T1. LIVE start and normal follow (HEAT)

Runner sends `CLEAR_FRAMES`, `GO LIVE`, then polls for up to 210 s.

Pass checks:
- Serial: `GO LIVE active — continuous bridge TX enabled on 500k heater bus.`
- `STATUS`: `live=1`, `phase=LIVE BRIDGE`, `liveSleep=0`.
- Serial: `[LIVE] Heat attempt watch started`.
- `STATUS`: `heaterState=0x09`, `heaterFault=0x00`, `fanConfirmed=yes`,
  `ffMode=HEAT`, `ffSpF` in 41-100 F, `roomFresh=1`.
- `tx500` rose; `txFailed` did not rise.
- Serial: `[LIVE] Heater reports HEATING (0x09): start attempt confirmed.`

### T2. Firefly OFF follow and idle sleep

ACTION: set the Firefly panel to OFF. The runner waits up to 180 s.

Pass checks:
- `STATUS`: `ffMode=OFF`.
- Serial: `[LIVE] Firefly OFF: 15 s settle, keeping old frames.`
- `STATUS`: heater returns to plain idle (`heaterState=0x03`,
  `heaterFault=0x00`) within 330 s (includes cooldown).
- Serial: `[LIVE] Idle sleep: all 500k TX stopped like the OEM.` and
  `STATUS liveSleep=1` within 60 s after idle.
- `tx500` stays the same over a 3 s sample (500k TX stopped).

### T3. Wake on Firefly HEAT

ACTION: set the Firefly panel back to HEAT (same setpoint). The runner waits up
to 180 s.

Pass checks:
- `STATUS`: `ffMode=HEAT`.
- Serial: `[LIVE] Idle sleep ended. 500k TX resumes.` and `liveSleep=0` within
  15 s.
- Heater reaches `heaterState=0x09`, `heaterFault=0x00`, `fanConfirmed=yes`
  within 210 s.
- `tx500` is rising again.

### T4. Force OFF

Precondition: heater is heating (`0x09`). Runner sends `FORCE_OFF`.

Pass checks:
- Serial: `[FORCE OFF] Started: OFF + heartbeat until heater reports plain IDLE or 7 min.`
- Bridge stays LIVE (`live=1`) during the sequence.
- Serial: `[FORCE OFF] Heater reports plain IDLE. Done.` within 330 s, and
  `STATUS` heater `0x03` fault `0x00`.
- Firefly mode stays HEAT (the bridge must not turn Firefly heat off here).
- New heating starts after the 30 s heat delay: `heaterState=0x09` between 25 s
  and 240 s after the Done line (time is logged).

### T5. 250k Firefly loss and recovery

Precondition: heater is heating (`0x09`). ACTION: disconnect the 250k Firefly
bus (unplug the Firefly connector or 250k wire). The runner detects loss when
`agesMs rx250` is over 3000 ms (timeout 200 s).

Pass checks (serial lines matched from the loss mark):
- About 20 s after loss: `[ERRLOG] Room ambient old, last value`.
- About 30 s after loss: `[ERRLOG] 250k filter-off test` (wait ends, accept-all
  test starts for 12 s).
- About 42 s after loss: `[ERRLOG] 250k bus silent/timeout`.
- About 60 s after loss: `[ERRLOG] Room ambient timeout, heat off`.
- About 120 s after loss: `[ERRLOG] Mode/setpoint timeout, heat off`.
- Heater returns to plain idle after the stop (`0x03`, fault `0x00`, up to
  330 s).
- ACTION: reconnect the 250k bus. Runner waits up to 180 s:
  - Serial: `[LIVE] 250k Firefly frames are back. HEAT delayed 30 s.`
  - `ERRLOG` contains `250k Firefly frames back` (checks review fix 5; this
    needs the new build flashed).
  - `STATUS`: `roomFresh=1` and `agesMs rx250` under 3000 ms.
  - If Firefly came back in OFF, ACTION: set Firefly to HEAT again.
  - If Firefly is HEAT, heater is still idle after 20 s (30 s heat delay), then
    reaches `0x09` within 240 s.

### T6. Rule 21 - heater fault turns Firefly heat OFF

Precondition: heater is heating (`0x09`) and Firefly is in HEAT. This test
needs a safe way to make the heater fault while heating (for example cut heater
fuel as the user directs). Skip with `-SkipRule21` if not safe.

ACTION: make the heater fail now while Firefly still asks for HEAT. The runner
watches up to 300 s.

Pass checks:
- Serial: `[LIVE] Heater fault seen (state=...` (15 s fault grace starts).
- Serial: `[LIVE] HEATER FAIL: ...` within about 25 s after the fault is seen.
- Serial: `[FF UI] Sent Firefly heat OFF (panel frame 1FEF9: 81 FF FF FF FF FF FF 01).`
- Bridge stays LIVE (`live=1`, `phase=LIVE BRIDGE`), no fault lockout.
- `STATUS`: `ffMode=OFF` within 20 s (the Firefly accepted the panel OFF
  frame). If the Firefly panel did not change, this check fails and the UI
  must be checked by eye.
- `STATUS ffMode=OFF` stays OFF for 6 s with zero opMode transition log lines.
- `ERRLOG` contains `Heater fault` and `Firefly heat OFF` entries.
- ACTION: after the Firefly shows heat OFF, wait 30 s, then set Firefly to HEAT
  again. Runner waits up to 150 s and checks for a new
  `[LIVE] Heat attempt watch started` line (new attempt allowed; a second
  failure is not part of this check).
- ACTION: restore heater fuel/power to normal.

### Rule 21 / item 1 note

The 4-minute "wait for HEATING" timer is still in the flashed `1b719dc` build.
In that build, a heater that never reports HEATING and never faults (for
example a disconnected 500k bus) makes the bridge send Firefly heat OFF after
4 minutes. This is the "heater never hears HEAT" case the user wants handled by
retry (item 1: remove the 4-minute start timer). After item 1 is implemented
and flashed, add this case as T7: disconnect the 500k heater bus while Firefly
asks HEAT, expect NO Firefly heat OFF and continued retries. Do not run T7
until the item 1 build is flashed.

### UI lockup / "Failed to fetch" watch

With `-HttpWatch`, the runner polls `http://192.168.4.1/api/status` every 2 s
during the whole run. At the end it records total polls and failed/timeout
polls. Zero failures is a PASS. Any failure is a FAIL with the count. This
only proves the HTTP server answers; it does not replace one look at the new
buttons, popups and pages in a browser.

## Limitations

- A separate loss of only ambient frames or only mode/setpoint frames is not
  possible with wire unplugging on this bus. T5 removes all 250k Firefly frames
  and waits long enough to hit both the 60 s room timeout and the 120 s
  thermostat timeout.
- Physical steps still need a person: Firefly panel buttons, unplug/reconnect
  the 250k bus, make the heater fault safely. The runner waits for these
  changes and needs no key presses.
- T6 makes the heater fault on purpose. Stop if anything looks unsafe. Use
  `STOP_BRIDGE` or `FORCE_OFF`; cut heater power if unsafe.

## After the run

- Cleanup also runs a non-LIVE test-mode check: `listen250kf` for 8 s, then
  `stop_all`. It passes if `ffMode` is stable and no `Thermostat opMode=`
  flip lines appear. This covers the same Firefly decoder used by the manual
  OEM heat-with-FF test.
- Keep the serial/result log: `Buffy-bridge/LIVE_AUTOTEST_LAST_RUN.log`.
- Record results and the serial lines in `COMPUTER_TRANSFER_BUFFY.md` and
  `Buffy-bridge/SERIAL_TESTING.md`. Do not clear the error log unless the user
  asks.
- Check the browser UI (pages, popups, new buttons) by eye if not already done.
