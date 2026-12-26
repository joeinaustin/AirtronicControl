# Bridge rules — plain English

This is the single rules document for the bridge. It explains what the bridge
must do and why. Older notes in other files are history only; this file wins.
It is written in simple words on purpose. The codes (like `0x54`) are the CAN message names that the
heater and Firefly use. They are kept so the rules can be checked against the
code.

See `OEM_DIFFERENCES.md` for every known remaining difference from the OEM
captures, kept as a possible-problem list for fault finding. See
`CAPTURE_PLAN.md` for how to record clean captures with the DSD SH-C30G and
diCAN (capture list, wiring, checks, and limits).

Last updated: 2026-12-25 (Rule 21 added).

## Where these notes come from

- `fireflybridge/bridgerequirementsandnotes.txt` — the first list of rules from the user.
- `fireflybridge/HANDOFF_FIREFLY_TWAI.md` — Firefly message decode and the timing rules.
- `fireflybridge_twai_web/heater_control_core.h` — the heater controller that was tested first.
- `EsparWebController/HANDOFF.md` — real recordings of the factory (OEM) heater controller.
- `Buffy-bridge/README.md`, `COMPUTER_TRANSFER_BUFFY.md` — what Buffy v6 says today.

## The basic idea

The Firefly wall panel (a thermostat) controls the coach heater. The heater is
an Espar Airtronic. They do not talk to each other. The Firefly is on a 250 kbit
CAN bus. The heater is on a 500 kbit CAN bus. The bridge board sits on both
buses. It listens to the Firefly. It tells the heater what to do.

The bridge must be careful. The heater does not like fast changes. A wrong
command can leave the heater burning or confused. So most rules below are
about waiting, turning off first, and never guessing.

---

## Rule 1 — Two separate buses

- The Firefly wall panel is on the 250 kbit bus. The bridge listens to it with a
  small CAN chip called MCP2515.
- The Espar heater is on the 500 kbit bus. The bridge talks to it with the
  ESP32's built-in CAN controller.
- The bridge listens on the Firefly bus. It sends no data there, except one
  proven panel-style heat OFF frame after a LIVE heater failure (Rule 21).
  (One self-test uses the CAN chip's own internal loopback, so nothing goes
  on the bus.)

## Rule 2 — The bridge is silent at boot

- At power on, nothing is sent to the heater. The bridge only listens.
- The heater gets commands only after the user presses **GO LIVE**, or presses
  a test button that is clearly labelled as sending a message.
- **STOP LIVE** stops all sending.
- If the bridge was LIVE when power was lost, it comes back LIVE after power
  returns. The user must press **STOP LIVE** to end it.

## Rule 3 — How the bridge reads the Firefly

The Firefly sends many messages. The bridge uses three of them.

- **Thermostat mode and setpoint** (message `1FFE2`).
  The mode is a small number: 0 = OFF, 1 = COOL, 2 = HEAT. Other values
  (AUTO, FAN ONLY, AUX HEAT) are treated as "not heater heat". The heat
  setpoint is in whole degrees Fahrenheit. **Every setpoint is checked against
  the real OEM controller range 41-100 °F (user-confirmed; 2026-12-25).** This
  is a guard, not a clamp: an out-of-range setpoint is never sent to the
  heater. The old 57-97 °F clamp code is removed.
  - **Firefly setpoint:** the Firefly UI range is 50-90 °F, inside 41-100 °F,
    so an out-of-range request is not expected. If one arrives, the bridge
    rejects it, logs `ERR_SETPOINT_RANGE` (id 1; name `Setpoint out of
    range`), and keeps the last valid setpoint. If there was no valid
    setpoint yet, the request is ignored and no heat can start.
  - **Test setpoint:** the web setpoint box has `min=41 max=100`. `test_heat`,
    `oem_heat`, and `oem_heat_ff` reject an explicit setpoint outside 41-100
    °F with a plain message and no TX.
  The bridge does not send commands to the Firefly in normal firmware. (Rule
  review 2026-12-24; clamp removed, all-setpoint check added 2026-12-25.)
- **Room temperature** (message `1FF9C`).
  The room temperature is converted to the scale the heater uses.
  A message that says "sensor not fitted" is ignored.
- **Panel button presses** (message `1FEF9`).
  This is only noted for diagnostics. The bridge does not take the mode or
  setpoint from it. It does not change the cooling state from it either.

Older Firefly units send room temperature in message `1FFE0` instead. That is
kept as a fallback.

The bridge turns heat on only when the Firefly mode is HEAT. Every other mode
means no heat.

## Rule 4 — How the bridge talks to the heater

- A heater command is a group of four messages, sent one after the other:
  `0x54` carries the order (HEAT or OFF) and the numbers. `0x55`, `0x56` and
  `0x57` carry fixed setup bytes that the heater expects.
- For HEAT, `0x54` carries the setpoint in tenths of a degree Celsius
  (80 °F becomes 267) and the room temperature in a different scale.
  The setpoint rounds up to the next 0.1 °C, like the OEM captures
  (65 °F becomes 184, 70 °F becomes 212).
- For OFF, the setpoint bytes are "don't care" (`0xFE`/`0xFF`). The room
  field still carries the Firefly room temperature when it is usable, like
  the OEM. In LIVE the last known value is usable up to 60 s (Rule 9). If
  the room is missing or more than 60 s old, it sends "not available".
- HEAT uses the control bytes `09 05`. OFF uses `08 00` after the first
  HEAT in this run, else `00 00` before any run. The `08` bit stays latched
  until the next GO LIVE (controller power-up), like the OEM round 1
  captures. (Applied 2026-12-24 from round 1.)
- A short "I am here" heartbeat (`0x60D`) goes out every 100 ms. It uses
  the OEM steady value `0D 10 79 AC 0A 20 70 00`. If GO LIVE starts with a
  silent heater, it first uses the OEM cold-start handshake: `10 78` for
  4.0 s, `11 78` for 6.1 s, `11 79` for 1.8 s, then `10 79`. If a fresh
  heater status (0x2C4) was heard in the last 5 s, it starts at `10 79` at
  once. (Applied 2026-12-24 from round 1.)
- The command group repeats every 200 ms. It starts about 10 ms after the
  100 ms heartbeat. Frames inside the group are about 0.5 ms apart. The
  heartbeat and command group keep this rhythm during wake attempts too.
- The bridge sends a status burst (`0x65`): 4 identical frames, 150 ms
  apart, about every 38.5 s. The first burst is about 0.1 s after GO LIVE
  (or after wake from idle sleep). The sequence byte stays the same inside
  one burst and moves to the next number (1 to 3) on the next burst. It
  runs while the bridge is awake in LIVE, also when the heater is idle.
  The room word in 0x54 and 0x65 is held at the value from the last burst
  start (like the OEM). If Firefly room is missing or more than 60 s old,
  it sends `FE FF` ("not available"). From 20 s to 60 s it uses the last
  known value and logs a warning (Rule 9). (Applied 2026-12-24 from round 1.)
- Full configuration set: 18 messages in the round 1 OEM cold-start order:
  `062,063,066,06D,10A,05C,05D,05E,05F,060,061,064,067..06C`. 0x62 is
  `12 00 00 00 00 00 01 F1`; 0x63 is `32 01 01 00 00 00 00 00`. Sent as 4
  groups, 150 ms apart, starting about 2 s after GO LIVE (or restored
  LIVE), like the OEM. Frames inside a group are about 0.85 ms apart. It
  is NOT sent on wake attempts. Heat tests send the same 4 groups about 2 s
  after test start (Rule 14). (Applied 2026-12-24 from round 1.)
- Wake burst after a quiet bus (applied 2026-12-24 from round 1): when the
  bridge starts to send in LIVE (GO LIVE, wake from idle sleep, or after a
  bus hold clears) and no 500k frame was seen or sent for 2 s, and no fresh
  0x2C4 in the last 2 s, it sends 0x60D flat out for 87 ms (OEM: 327 frames
  in 86.5 to 86.9 ms). The heater never sees the 250k side; it only sees
  what the bridge does on the 500k bus.
  It is time based, not frame count based. The code feeds frames as the TWAI
  TX queue frees, does not block the main loop, and drops un-ACKed frames
  when 87 ms is over. Right after the burst: OFF group and first 0x65 burst
  at once, heartbeat 10 ms later, next group about 120 ms later. No burst
  when the heater is already awake (1324).
- The heater answers with a status message (`0x2C4`) and a heartbeat
  (`0x625`). The status says the heater state, a sub-state, and a fault code.

## Rule 5 — Setpoint and OFF settle

Setpoint change, while LIVE and the Firefly says HEAT:

- Keep sending the same frames as before for 30 seconds. Do not send OFF
  during those 30 seconds.
- If heating is on, keep sending HEAT with the old setpoint for 30 seconds.
- If heat is not on yet (12 second OFF gap or rate limit), keep sending OFF.
  Do not start heat with the old setpoint.
- If the Firefly setpoint changes again inside 30 seconds, the 30 second timer
  restarts. The old setpoint stays in use.
- If the Firefly setpoint returns to the value already in use inside 30
  seconds, the hold is cancelled and nothing changes. No OFF/HEAT cycle.
- After 30 seconds with no change, use the new setpoint. If HEAT was on, turn
  HEAT off first. Send OFF for the normal 12 second OFF gap, then send HEAT
  with the new setpoint (Rule 6).
- Setpoint changes while the Firefly is OFF, cooling, or not LIVE do not
  start any timer. They are only recorded. When the Firefly later says HEAT,
  the latest setpoint is used at once (subject to the OFF gap, rate limit, and
  Rule 9). This matches the OEM, which needs a manual OFF before a new
  setpoint and run time.

Firefly OFF, while LIVE and heat was requested:

- Firefly OFF is different from a setpoint change, but it also settles.
  Keep sending the same frames as before for 15 seconds.
- If the Firefly returns to HEAT inside 15 seconds, nothing changes.
- After 15 seconds of steady OFF, accept OFF: stop HEAT and send OFF.
- A Firefly OFF is rate limited by this 15 second settle, so fast accidental
  presses do not make a burst of conflicting commands.
- Cooling is not delayed by this 15 second settle; it turns heat off at once
  (Rule 7). Stale data follows Rule 9 (last room value up to 60 s, then
  heat off; mode/setpoint up to 120 s, then heat off).

## Rule 6 — Always turn the heater off before a new setpoint

The heater must first get an OFF command before it gets a new HEAT command
with a different setpoint. The old controller waited at least 7 seconds after
the OFF message went out. The bridge notes use a 12 second wait. The bridge
sends OFF again and again during the whole wait, so OFF always comes at least
12 seconds before HEAT. The OEM needs a manual OFF before a new setpoint and
run time; the bridge's 30 second setpoint hold and OFF gap keep that shape.

## Rule 7 — Cooling turns the heater off

If any Firefly zone is in COOL, the bridge sends OFF and does not allow heat.
The same happens when the test "simulated cooling" switch is on.

## Rule 8 — Do not change the heater too often

- At least 15 seconds between one change and the next.
- No more than 2 changes in any 60 seconds.
- An OFF from safety, or an accepted Firefly OFF (after its 15 s settle), is
  never delayed by this limit.

A "change" means the heater going from OFF to HEAT.

## Rule 9 — Old or missing data turns the heat off

- Room temperature from the Firefly: fresh for 20 seconds. From 20 to 60
  seconds the bridge keeps using the last known room value and logs a
  warning. After 60 seconds without room data, heat goes off and a running
  heater is stopped with OFF (logged).
- Thermostat mode or setpoint: wait longer. It is fresh for 120 seconds
  (2 minutes). After 120 seconds without mode/setpoint data, heat goes off
  and a running heater is stopped with OFF (logged).
- A quiet heater while it is off is normal. The heater often sends nothing for
  long periods when off. That is not an issue.
- If the heater was awake or heating and sends no frames for 30 seconds: stop
  HEAT, show a 500k issue, and try to wake it (see Rule 18).
- Firefly 250k frames missing in LIVE: wait, then test accept-all, then stop
  the heater on timeout (see Rule 18). A 250k loss no longer holds 500k TX at
  once. The bridge keeps using last known values until a timeout stops heat.
- After Firefly 250k frames come back: wait 30 seconds (HEAT blocked) before
  the bridge sends HEAT again.

## Rule 10 — How the heater is started and woken

The first controller waited for the heater to be fully idle before it sent
HEAT. The factory recordings show the factory controller also sends HEAT while
the heater is still cooling down, after the OFF gap. The bridge keeps the
12 second wait and then sends HEAT. A heater fault always stops it.

Waking a silent heater (from the round 1 OEM traces):

- While Firefly says OFF and the heater is silent: the bridge sleeps (no
  500k TX) after 10 s. See the idle sleep note below.
- When Firefly asks for HEAT and the heater is silent while the bridge is
  already sending: send heartbeat every 100 ms and the OFF command group
  every 200 ms. No 18-message config set. If the bus has been quiet for 2 s
  and no fresh 0x2C4 was heard in 2 s (for example after idle sleep), first
  send the 87 ms 0x60D wake burst (Rule 4), then heartbeat + OFF. The OEM
  heater wakes about 0.1 to 0.2 s after the first 0x54. The config set is
  sent only at GO LIVE and at heat test start.
- An answer needs a fresh heater status (0x2C4) in the last 5 s. A
  `0x625`-only cold-boot flood is NOT an answer (round 1 capture 1259).
- If there is no answer: show a 500k issue popup after 60 seconds and keep
  sending.
- The wake burst carries the controller's settings, not an address. Its
  temperature sensor field must stay set to "controller sensor" (we already
  send that).
- Idle sleep (applied 2026-12-24 from round 1): the OEM controller stops all
  500k TX about 9 to 12 s after the last screen touch. The bridge does the
  same: when LIVE is awake, Firefly does not ask for HEAT, the config set is
  done, and the heater is plain idle (or silent/unknown), stop all 500k TX
  after 10 s. Keep listening on 250k. Resume TX at once when Firefly asks
  for HEAT. The normal OFF gap and wake rules then apply. The "heater lost"
  rule does not fire during bridge sleep (the heater is silent by design).
- The heater's own controller stops the burn if the controller is silent for
  about 15 seconds. So silence is also a heater-side failsafe.
- The OEM 87 ms 0x60D wake burst is copied (Rule 4). Not copied on purpose:
  the one 313-frame 0x65 flood in capture 1327 (looks like a controller
  glitch). See OEM_DIFFERENCES F3.

## Rule 11 — Check that the heater really started heating (manual test)

In a manual HEAT test (`Test Live HEAT` or serial `HEAT`), the heater must
report "heating" within 90 seconds. If not, the bridge stops the test and
sends OFF. After the test starts sending (after its 2 s listen), the test
gives the heater 15 seconds to answer before it treats the heater as lost
(`TEST_HEAT_WAKE_GRACE_MS`). This grace starts when test TX starts, not when
the button is pressed.

This check is not used in LIVE mode. In LIVE the heater turns itself off when
the room reaches the setpoint, while the Firefly still says HEAT. A 90 second
check would stop a normal, working heater. LIVE has its own longer failure
check in Rule 21 (4 minutes for HEATING, fault grace 15 seconds).

## Rule 12 — A heater fault means stop

If the heater reports fault state or a fault code, the bridge stops heating
and sends OFF.

- In LIVE: a fault that lasts 15 seconds ends the current Firefly heat request
  by Rule 21: the bridge stops HEAT, turns the Firefly UI heat OFF, logs the
  error, stays LIVE, and allows a new Firefly HEAT after 30 seconds. It does
  not close the bridge or set the test fault lockout.
- In a manual heat test: a fault still stops the test with OFF until idle,
  logs the error, and sets the fault lockout (GO LIVE retries).

One exception: the heater status says idle, with fault value 4. The other
project found this is a power-up lock after a heater power cut, not a real
fault. The bridge does not treat it as a fault. It shows a 500k issue on the
Bridge page and does not send fan commands. The right handling is still a
TODO test on the real heater (see TODO 1 at the end).

## Rule 13 — Stopping means OFF until the heater says it is idle

When stopping, the bridge keeps sending OFF and the heartbeat. It stops when
the heater reports that it is plain idle: state `0x03`, sub-state `0x00`,
fault `0x00`. The wait limit is 420 seconds (7 minutes). Then the bridge goes
quiet and resets the CAN hardware.

## Rule 14 — The test buttons

- **Test Live HEAT** / `test_heat`: sends HEAT and keeps sending until OFF or
  stop. It uses the same proven OEM start sequence as `oem_heat` (2026-12-25
  fix): listen 2 s on 500k, quiet-bus 87 ms 0x60D cold-start wake burst,
  microsecond OEM heartbeat/command/status rhythm, and the 4 config groups
  150 ms apart about 2 s after start. It ignores the Firefly mode and setpoint:
  it uses the test window setpoint, and uses fake ambient if set, else live
  Firefly ambient. A manual heat test is not blocked by fresh heater status or
  plain idle. If the Firefly room ambient frames go missing for about 3 frames
  in a row (15 s at the ~5 s ambient rate) while Firefly ambient is used, the
  test stops, turns heat off with the normal OFF-until-idle shutdown, and
  shows a warning popup (also on `/test-500k`) that explains why. (Rule review
  point 5, 2026-12-24; OEM path fix 2026-12-25.)
- **GO LIVE during a heat test:** the web UI shows a popup with two choices:
  Cancel (stay in the test, no change) or Stop heat test, then LIVE pending.
  The second choice stops the heat test with the normal OFF-until-idle
  shutdown, then starts LIVE by itself when the stop finishes. While the
  stop runs, the Bridge page shows `LIVE PENDING - TEST STOP` and a
  `LIVE PENDING` badge, and the GO LIVE button is disabled. `/api/status` has
  `livePending`. STOP LIVE, STOP ALL, Test OFF or Force OFF cancels the
  pending LIVE. (Rule review point 7, 2026-12-24.)
- **Test Live HEAT OEM start traffic (fixed 2026-12-25):** `test_heat` and
  serial `HEAT` now call the same `beginOemHeatRun()` / `serviceOemHeat()` path
  as the proven `oem_heat` test. They listen 2 s first with no TX; a silent
  listen forces the OEM cold-start heartbeat steps (`10 78 ...`), then the
  87 ms 0x60D wake burst, then the OEM microsecond scheduler (100 ms heartbeat,
  200 ms command group, 0x65 burst, config set 4 groups 150 ms apart from
  about 2 s). The old legacy queue path (3 ms gaps, 4 ms ACK wait per frame,
  no cold-start wake) is no longer used for any heat test. It caused `Test
  Live HEAT` and serial `HEAT` to fail while `oem_heat` worked.
- **Why the old 500k heat tests failed (2026-12-25):** the old `test_heat`
  and serial `HEAT` used the legacy queued TX path (`queueHeartbeat()` /
  `queueCommandGroup()` / `pumpTx()`). That path sends one frame at a time with
  3 ms gaps and a 4 ms ACK wait inside `pumpTx()`, schedules heartbeat/command/
  init/status with `millis()` enqueue order, can drop frames when the 40-slot
  queue is full, and its wake burst used steady `10 79` heartbeat (no 10 78
  cold-start step). Its 0x65 status used fresh Firefly room or `FE FF`, not
  fake ambient. The proven `oem_heat` test used the 2 s listen, cold-start
  wake, microsecond OEM scheduler, and OEM post-wake rhythm. All heat tests now
  use that same path.
- **OEM start heat** / `oem_heat [F] [AMB]` (new test button on `/test-500k`, 2026-12-25):
  listens on the 500k bus for 2 s with no TX first. If the bus is silent it
  sends the OEM 87 ms 0x60D wake burst; if frames were heard it skips the burst.
  Then it sends the OEM start rhythm from the captures: 100 ms heartbeat,
  200 ms HEAT command group (0x54 flags 09 05), 0x65 status burst at 100 ms and
  every 38.5 s, and the 18-message config set in 4 groups 150 ms apart about
  2 s after start. Only the setpoint and fake ambient values come from the test
  inputs; all other frames and timings match the OEM captures. Test gating and
  stop rules are the same as other heat tests.   Results show in Last Test Result
  and on serial when DEBUG is ON. **This test is the proven standard for starting
  heat (user, 2026-12-25):** it lit the real heater and the air output warmed.
  Use its frames, order and timing as the reference for the bridge and all heat
  tests. Do not change it without a new real-heater test.
- **Test OFF** / `test_off`: cancels running tests and sends an OFF probe.
- **Heat OFF** / `send_off`: sends the OFF command group.
- **Send heartbeat wakeup** / `wake500`: sends one cold-start wake heartbeat
  `0D 10 78 AC 0A 20 70 00` (the proven OEM 10 78 step), not the steady 10 79
  frame. No OFF, config or heat.
- **Send wake burst** / `burst500`: one-shot test directly under the heartbeat
  button. Sends 0x60D flat out for 87 ms like the OEM quiet-bus wake burst,
  using the cold-start 10 78 frame when no fresh heater status was heard. No
  OFF, no config set, no heat. Checks ACK/listens for wake response, resets
  TWAI to idle, and reports PASS or FAIL with a plain sentence in the UI.
- **Listen 500k only** / `listen500`: listen-only test (flashed to S3
  2026-12-25 in `1b719dc`, not hardware-tested yet) directly under Stop all. Watches the 500k bus until Stop all tests; it has no time limit, sends no frame, and when stopped manually reports elapsed time and frames heard by type (heater status, heartbeat, other IDs) as a plain sentence in the UI and serial when DEBUG is ON. Stop all ends it with no frame sent.
- **Temp-Only Bridge**: sends the Firefly room temperature to the heater in a
  `0x54` message with "don't care" command bytes. It does not start heat.
- **HELLO**: sends the 18-message config set, heartbeat and OFF for 20
  seconds.
- **MCP Test**: 15 second self-test of the Firefly CAN chip.
- **MCP Loopback**: internal self-test of the Firefly CAN chip, no bus traffic.
- **Listen 250k Filtered / Listen 250k**: listen-only on the Firefly bus. No
  sending.

## Rule 15 — Stopping tests

### Two stop versions (user rule, 2026-12-25)

Every test must give a plain result sentence in the UI (Last Test Result on both test pages, via `lastTestMsg`) and print a plain result on serial when DEBUG is ON. This covers old tests, new tests, and later tests.

Test pages must share the same top controls: **Stop all tests** and the Bridge ON/OFF button (**GO LIVE** green when stopped, **STOP LIVE BRIDGE** red when LIVE, same popup on Home, Bridge and both test pages). While the bridge is LIVE, all test buttons and Stop all tests are disabled and greyed out; when stopped, they are enabled and back to normal color; during a running test, Stop all tests stays enabled. **temp-only-bridge is a test**: it is blocked while LIVE, disabled on the 500k page while LIVE, and Stop all tests clears its queued frame. **FORCE HEATER OFF is an emergency button, not a test**: it is excluded from every test rule. It stays enabled while LIVE, during tests, and during a stop sequence; test gating never blocks it; it does not write Last Test Result. Its own behavior is Rule 19.

**Manual heat test is a test, not LIVE (user rule, 2026-12-25):** the bridge is not active during `test_heat`, so bridge rules must not block it. Do not block on fresh heater status, plain IDLE heater state, fresh Firefly ambient/thermostat, 30 s settle, holds or rate limits. Use the wake burst to wake a silent heater and the fake ambient box/command (`AMBIENT`) when Firefly ambient is missing. Only test rules apply: blocked while LIVE, while another test/stop/OFF sequence runs, or after a heater fault lockout; the test's own safety stops (90 s no HEATING, room ambient lost, stop all/STOP) still apply.

There are only two stop versions:
1. **Stop all tests / `stop_all`** stops any test: old tests, new tests (`burst500`,
   `listen500`, `temp-only-bridge`) and future tests. It sends no frame for non-heat tests. For a
   heat test it sends the safe OFF shutdown until the heater is idle.
2. **STOP LIVE / `stop_bridge`** stops the LIVE bridge (and any test state).
   When the heater may be running, its popup offers Stop + send OFF, Stop
   silently (NO OFF), or Cancel.

Other stop-like items are not extra stop buttons:
- **Stop silently (NO OFF)** is a choice inside the STOP LIVE popup, not a
  separate stop button. It is needed when the bus is broken or sending OFF is
  not safe; it warns that the heater may keep running.
- **FORCE HEATER OFF** (`force_off` / `force_off_stop`) is a separate heater
  safety control (Rule 19), not a test or LIVE stop. It is needed to send OFF
  when the bridge is in WAIT/hold or LIVE and the heater may be burning. Its
  LIVE popup can stop LIVE first or keep LIVE on while it sends OFF.
- **Stop heat test, then LIVE pending** in the GO LIVE popup is part of GO LIVE,
  not a stop button. It safely stops a running heat test with OFF, then starts
  LIVE by itself.
- **Heat OFF** / `send_off` is a test command that sends the OFF command group,
  not a stop control.
- Serial/API old names kept for old scripts: `stop_all_and_off` (old one-shot
  OFF probe API alias), `test_off` (manual OFF probe), `off` (legacy HELLO/HEAT
  stop), `pause`/`stop` (old names for stop_bridge), and `stop_bridge_silent`
  (manual-only silent choice used by the popup). There are no other web stop
  buttons.

- Stop buttons must work on every test: old tests (`mcp_test`, loopback,
  `listen250k`, `listen250kf`, `hello`, `test_heat`), new tests (`listen500`,
  `burst500`) and future tests. `stop_all` cancels all non-heat test state and
  resets the chips, with no frame sent. If an OFF shutdown (`Stopping`) or
  FORCE OFF is already running, Stop all keeps that safety shutdown running
  and says so (ok=1); `STOP_BRIDGE_SILENT` cancels it at once with no frame.
  `burst500` is only 87 ms long and finishes before a stop can interrupt it.
- Tests that do not turn on heat: Stop, Cancel, `STOP_BRIDGE` and Stop All
  cancel the test and send no frame, unless the heater may be running (next
  bullet). Test OFF is labelled as sending: it cancels tests and sends an
  OFF probe. Only buttons labelled as sending may send.
- `STOP_BRIDGE` (old names `PAUSE`/`STOP`): if the heater is fresh plain IDLE
  (`0x03`, sub-state `0`, fault `0`), it stops with no OFF. If the heater may
  be running (heat test on, LIVE heat on, or heater not fresh plain idle), it
  sends OFF + heartbeat until the heater reports plain IDLE, or 7 minutes
  pass. In the web UI the STOP LIVE buttons open a popup with three choices
  when the heater may be running: Cancel / Stop silently (NO OFF) / Stop +
  send OFF.
- `STOP_BRIDGE_SILENT` (manual only, no web button) stops at once and sends
  no OFF. The heater may keep running.
- Exception for heat tests: `STOP_ALL` while a heat test runs sends OFF like a
  normal OEM shutdown: stop HEAT, keep sending OFF and heartbeat until the
  heater reports plain IDLE, or 7 minutes pass. No Yes/No popup is shown; the
  OFF shutdown always runs. (User decision 2026-12-24.)

## Rule 16 — A missing heater reply is shown, not hidden

On a 500 kbit test message, the bridge waits 4 ms after sending. If no other
device acknowledged the message, it raises one "No frame ACK" warning on the
screen. The message is still sent. LIVE traffic is not checked this way.
The loopback test does not use the bus and has no acknowledgement.

## Rule 17 — Reset the CAN hardware after every test and after LIVE stop

When a test ends (pass, fail or stopped), the bridge resets the CAN controller
it used to a known quiet state. The Firefly CAN chip goes to configuration
mode. The heater CAN controller is stopped, removed and set up fresh at 500
kbit. The same happens when LIVE stops. GO LIVE starts with fresh hardware.

## Rule 18 — LIVE bus problems, hold and recovery

When the user presses GO LIVE:

- All tests are disabled.
- The browser goes to the Bridge page. That page shows bridge status and any
  bus problems.
- A ready 500k controller, Firefly frames, and a silent heater that is off are
  all OK. LIVE starts. A silent heater is not a 500k issue.
- **250k Firefly frames missing:** the bridge waits first, and logs the
  stages. If no Firefly frame has arrived since GO LIVE, it waits 60 seconds
  (nothing is heating yet, so nothing needs to be turned off). If Firefly
  frames worked and then stopped, it waits 30 seconds. During this wait it
  keeps normal 500k traffic. If values were seen before, it uses the last
  known room, mode, and setpoint values (Rule 9 timeouts still apply). If
  the bridge just went LIVE and has no Firefly data yet, it does not heat.
- **Accept-all test:** after the wait, the 250k issue shows on the Bridge page
  and the bridge re-inits the MCP2515 with filters off (accept-all) for 12
  seconds to see if ANY 250k frames arrive. Then filters are restored. If at
  least one frame arrived (for example other bus traffic), the bridge logs it
  and waits longer (60 seconds before another test). If no frames arrived at
  all, it logs a timeout and sets heat off, which stops a running heater with
  OFF. While missing, the test repeats every 60 seconds. Any Firefly DGN frame
  ends the loss, restores the filter, logs it, and blocks HEAT for 30 seconds.
- **MCP2515 not ready:** retry every 5 seconds. Show the 250k issue only after
  the same 60/30 second wait; then set heat off (stops a running heater).
- **250k comes back:** the bridge resumes. If Firefly says HEAT, wait 30
  seconds of steady Firefly data before sending HEAT. Normal rules still
  apply: OFF gap, 15 seconds between changes, rate limit.
- **Room/mode timeouts stop heat:** see Rule 9. The last room value is used
  for up to 60 seconds; mode/setpoint is used for up to 120 seconds. After
  that, heat goes off and OFF is sent to stop a running heater.
- **Stopping heat on timeout while LIVE:** a room, mode/setpoint, or 250k
  timeout turns HEAT off and sends OFF until the heater is idle. It does not
  end LIVE. LIVE resumes when Firefly data is good again (with the 30 s HEAT
  delay after a 250k loss).
- **500k controller not ready**, or **another controller is heard on the 500k
  bus** (the factory EasyStart Pro must be off or disconnected during LIVE;
  two controllers cause fault P000342): hold TX and show a 500k issue.
- **Heater quiet while off, Firefly says OFF:** send like the OEM (100 ms
  heartbeat, 200 ms OFF group). No issue popup.
- **Heater silent, Firefly asks for HEAT:** wake attempts as in Rule 10. No
  issue popup until 60 seconds with no answer.
- **Heater was awake or heating, then quiet:** a fresh 0x2C4 status is a
  wake answer. After 30 seconds with no heater frame: stop HEAT, show the
  500k issue popup, and start wake attempts. When it answers with a fresh
  0x2C4, send OFF for the normal 12 second gap before HEAT. This rule does
  not fire while the bridge is in idle sleep (no 500k TX, heater silent by
  design).
- **Idle with fault value 4:** show a 500k issue only (see Rule 12).
- The bridge stays LIVE and keeps checking. When the problem clears, it starts
  bridging by itself.
- Only **STOP LIVE** ends LIVE. Any issue popup has **Keep waiting**: press it
  to hide the popup while the issue stays shown on the Bridge page.
- LIVE stays on across power cycles.

## Rule 19 — Force OFF button

- **FORCE HEATER OFF is an emergency button, not a test.** It is excluded
  from all test rules (not disabled by LIVE, tests, or a stop sequence; not
  part of test gating; no Last Test Result).
- The Bridge page always shows **FORCE HEATER OFF**, whether LIVE is on or
  not. Use it when the heater was left running and you do not know why.
- When the bridge is LIVE, the button opens a popup with three choices:
  1. **Stop LIVE and then send OFF**: LIVE ends (saved off, passive listen),
     then the Force OFF sequence runs.
  2. **Continue LIVE - send OFF**: LIVE stays on. Force OFF runs; after the
     heater is idle, normal LIVE bridging continues. New HEAT is delayed
     30 seconds.
  3. **Cancel**: nothing is sent.
- When the bridge is not LIVE, the warning popup is unchanged:
  **Cancel** / **Yes - FORCE OFF**.
- It works even while TX is held by a bus problem. It cancels tests and listen
  mode when not LIVE.
- After confirm, the bridge sends heartbeat and the OFF command group every
  200 ms until the heater reports plain idle (state 0x03, sub-state 0, fault
  0), or 7 minutes pass. Then it stops sending.
- After Force OFF finishes, new HEAT commands are delayed 30 seconds.

## Rule 20 — Error log

- The bridge keeps a persistent error log in NVS (namespace `elog`). It
  survives reboot, flash and power loss.
- It keeps up to 100 entries. When full, the oldest entry is dropped.
- Each entry has: error name, detail text, count, boot number, first seen
  time, and last seen time. Times are seconds since boot plus the boot
  number (the board has no clock).
- The same error does not add a new entry in the same boot. After a rate
  limit of 60 seconds, a repeat adds 1 to the count and updates the last seen
  time and detail. Repeats inside 60 seconds are ignored (rate limit). The
  first boot number and first seen time are never overwritten.
- The same error in a later boot adds a new entry. Old entries keep their
  boot number. The log is saved to NVS only when an entry really changes.
- Hooks: setpoint out of range (with Firefly value and used value), heater
  fault stop, 500k bus issue, heat test stopped because room ambient was
  lost, 250k loss stages (filter-off test started, frames but no Firefly, no
  frames/timeout, Firefly frames back), room ambient last-value grace, room
  ambient timeout, mode/setpoint timeout, heater failed to start in LIVE,
  Firefly heat set OFF after a heater failure, MCP2515 init/bus/RX overflow,
  TWAI init/reset, Wi-Fi AP failure, ESP32 low heap, ESP32 abnormal reset,
  and other `addError` messages.
- Error ids 16-23 (2026-12-26): `ERR_MCP_INIT` (16, MCP2515 init failed),
  `ERR_MCP_BUS` (17, MCP2515 EFLG bus error), `ERR_MCP_OVR` (18, MCP2515 RX
  overflow), `ERR_TWAI_INIT` (19, 500k TWAI init failed), `ERR_TWAI_RESET`
  (20, 500k TWAI reset failed), `ERR_WIFI_AP` (21, softAP failed or no IP),
  `ERR_LOW_HEAP` (22, free heap under 20 kB; re-arm above 30 kB),
  `ERR_ESP_RESET` (23, abnormal reset reason: brownout, panic, or watchdog).
  The rate-limit table now covers ids 0-31.
- Error ids 14 and 15 are new in Rule 21: `ERR_HEATER_START_FAIL` (heater did
  not reach HEATING in 4 minutes, or was lost for 4 minutes) and
  `ERR_FF_HEAT_OFF` (Firefly heat OFF sent or failed). `ERR_HEATER_FAULT` (id 2)
  is used when a LIVE heater fault lasts 15 seconds.
- Read it with serial `ERRLOG` or `GET /api/errlog`; clear it with serial
  `ERRLOG_CLEAR` (old name `ERRCLEAR`). The log prints `[ERRLOG] ...` lines on
  serial when an error is logged.

## Rule 21 — LIVE heater failure turns the Firefly heat OFF

User rule, 2026-12-25. Applies in LIVE when the Firefly asks for HEAT.

- The bridge watches each Firefly HEAT request and waits for the heater to
  report HEATING (`0x09`). The wait is **4 minutes** (`LIVE_HEAT_START_TIMEOUT_MS`),
  so the heater can try to start several times.
- A heater fault must last **15 seconds** (`LIVE_HEATER_FAULT_GRACE_MS`) before
  it counts. A short fault can clear and the heater can keep trying.
- After HEATING has been seen once, normal setpoint idle (heater turns itself
  off at setpoint while Firefly still says HEAT) is not a failure. A fault
  lasting 15 seconds, or heater status lost for **4 minutes**
  (`LIVE_HEATER_LOST_TIMEOUT_MS`), ends the request.
- When the bridge gives up, it does these steps:
  1. Stop HEAT and keep sending OFF to the heater.
  2. Send the proven Firefly panel-style heat OFF frame on the 250k bus:
     ID `0x19FEF99B` (DGN `1FEF9`, source address `0x9B`), data
     `81 FF FF FF FF FF FF 01`. In plain words: byte 1 is `FF` (not a standard
     mode), last byte `01` means heat OFF (the proven T-1b frame; `81` is the
     panel-style header, not a heat ON order). This is the only 250k data
     frame the bridge sends in normal firmware.
  3. Log errors: `ERR_HEATER_FAULT` (id 2) for a fault, or
     `ERR_HEATER_START_FAIL` (id 14) for no HEATING / lost heater, plus
     `ERR_FF_HEAT_OFF` (id 15) for the Firefly OFF frame (sent or TX failed).
     Serial prints `[LIVE] HEATER FAIL: ... Firefly heat OFF sent ...` and
     `[FF UI] Sent Firefly heat OFF ...`.
  4. Stay LIVE. Do not stop the bridge, do not enter the stop sequence, and
     do not set the heater fault lockout.
  5. Block a new heater HEAT command for **30 seconds**
     (`FF_HEAT_OFF_RETRY_MS`) using the normal HEAT delay.
- Do not block the Firefly UI from commanding heat ON again after about
  30 seconds. At or after 30 seconds, the next Firefly HEAT is a **brand-new
  attempt**: the start watch resets and the heater gets a full new 4 minute
  chance to start. The 12 second OFF gap is already satisfied by the 30 second
  wait.
- The 15 second Firefly OFF settle is bypassed for this forced OFF; old Firefly
  HEAT request state is cleared so it cannot keep sending HEAT.
- If the 250k MCP2515 is not configured or the Firefly OFF frame fails to send,
  the bridge still logs `ERR_FF_HEAT_OFF` with `FF heat OFF TX failed`, stops
  HEAT, and still allows a new Firefly HEAT after 30 seconds.
- This rule does not change manual heat tests: they keep the 90 second
  no-HEATING stop, and a fault stop there still closes the bridge (Rule 12).

## Rule 22 — Notify LED (`notify_pin`)

User request, 2026-12-26. The ESP32-S3 GPIO 2 drives a status LED. `notify_pin = 2`,
active HIGH (HIGH = LED on, LOW = LED off). Wiring: GPIO 2 -> 330 Ω resistor ->
red LED anode; LED cathode -> GND (about 4 mA). S3 only (GPIO 2 is a strapping
pin on the ESP32-C3).

- Normal states (no active error blink):
  - **Solid ON** when LIVE is healthy: `g_liveMode && phase == Running &&
    !g_heaterFaultLockout && !g_liveHold && !g_issue250 && !g_issue500 &&
    !g_forceOffActive`.
  - **One short flash (200 ms) every 10 s** in every other state (passive/off,
    waiting, fault lockout).
- Error blink: `logError()` calls `notifyNote(id)`. Current errors are this
  boot's error log entries with a non-zero blink count, in the order they were
  first logged (oldest first; the same blink code is kept once). Flash rate:
  set on the Settings page ("Notify LED flash rate", seconds per blink), saved
  in NVS `bridge` / `led_rate` as milliseconds. Default 0.5 s, range 0.1-5.0 s,
  stored in 0.1 s steps. One blink is half the rate ON and half OFF (0.25 s
  each at the default). Gap after each code: 2 x the rate when one error is
  current (1 s at default); 6 x the rate when more than one error is current
  (3x the normal gap; 3 s at default). The sequence repeats from the first
  code until `ERRLOG_CLEAR` or reboot. A new error rebuilds the list and
  restarts at the oldest current code. Info/recovery entries do not blink.
- RX overflow auto-clear (2026-12-26, user request, V2): the code 12 blink
  (MCP2515 RX overflow) stops after 5 minutes with no new RX overflow
  (`NOTIFY_OVR_AUTO_CLEAR_MS`). The error log entry stays. A new overflow
  resets the quiet timer and starts the blink again. `ERRLOG_CLEAR` clears the
  timer and the log.
- Settings API: `GET /api/settings` returns `ssid` and `ledRate` (seconds).
  `POST /settings/save` accepts `ssid` and `notifyRate` (0.1-5.0 s). The AP
  reconfigures only when the SSID changed; saving the rate alone does not
  disconnect the AP.
- Blink codes: 1 setpoint out of range, 2 other error, 3 heater fault or heater
  start fail, 4 250k Firefly loss, 5 500k bus issue, 6 test room lost, 7 250k
  no frames, 8 room ambient timeout, 9 thermostat timeout, 10 MCP2515 init
  failed, 11 MCP2515 bus error, 12 MCP2515 RX overflow, 13 TWAI 500k init
  failed, 14 TWAI 500k reset failed, 15 Wi-Fi AP failed, 16 ESP32 low heap,
  17 ESP32 abnormal reset.
- No blink: `ERR_250K_FILTER_TEST` (7), `ERR_250K_ANY_FRAMES` (8),
  `ERR_250K_RESTORED` (10), `ERR_ROOM_GRACE` (11), `ERR_FF_HEAT_OFF` (15).
- `ERRLOG_CLEAR` calls `notifyClear()` and returns the LED to the normal state.
- Serial `STATUS` shows `notifyBlinks=`.

---

## What the code does now

Checked against the rules on 2026-12-25 after review items 1-20. Both
ESP32-S3 and ESP32-C3 builds pass. The latest firmware was flashed to the
ESP32-S3 on COM5 on 2026-12-25 (upload and hash verify passed). It has not
been run on a real Firefly and heater yet. Live bus tests are the next step.

Review items 1-20 summary: clearer serial names; `STOP_BRIDGE` / popup;
`test_heat` needs fresh HEAT; GO LIVE clears old Firefly data; no setpoint
timeout while heating; running-test guard and popup; MCP2515 reset on stop;
setpoint hold cancels on return; OFF dwell resets after idle sleep;
`CLEAR_FRAMES` clears all three lists; settings JSON/AP password hardening;
issue popup dismiss key uses flags only; dead external cooling removed; error
log keeps per-boot entries and skips unchanged saves; `HELLO`/`HEAT` return
real ok result; button styles/preview text/phase badge cleanup; serial test
runner hardened.

**Why these review changes (2026-12-25):**

- Clear command names and manual-only warnings make it hard to confuse a
  harmless stop with a hard reset that sends no OFF (`RESET_PASSIVE`).
- `STOP_BRIDGE` sends OFF when the heater may be running, and the 3-choice
  popup makes the silent choice explicit. `STOP_BRIDGE_SILENT` is manual-only
  and warns that the heater may keep running.
- `test_heat` needs fresh HEAT status so an old fan confirmation cannot allow
  a heat test.
- GO LIVE clears old Firefly data so LIVE never acts on stale values.
- Setpoint age 120 s only blocks starting heat; once heat is on, the last
  valid setpoint stays in use until a new value or Firefly OFF. All thermostat
  frames older than 120 s still stop heat.
- One running-test guard and popup stop two tests from fighting over the CAN
  chips and show the user what is running.
- MCP2515 reset on every stop leaves the 250k chip in clean Configuration
  mode (no RX/ACK/TX) so old frames cannot leak into the next test.
- Setpoint return cancels the hold (user rule: if state ends where it started,
  do nothing). OFF gap restarts after idle sleep so wake starts with OFF.
- Settings/AP password hardening follows the rule to never save or expose
  clear-text passwords. NVS keeps only the SSID; passphrase is compile-time
  in RAM only.
- Dead external cooling code was removed because it was unused and confused
  real Firefly zone cooling.
- Error log keeps per-boot entries so old history is not overwritten, and
  saves only on a real change to reduce flash writes.
- Issue popup keeps its closed state while the same bus flags remain; age
  text changes no longer reopen it.
- `CLEAR_FRAMES` clears all three frame lists for clean tests; `HELLO`/`HEAT`
  report the real result for scripts; phase badge shows `PASSIVE` in idle.

**Matches the rules:**

- Rules 1 to 21 are in the code (Rule 19 is the Force OFF button, Rule 20 is the error log, Rule 21 is the LIVE heater failure -> Firefly heat OFF rule).
- Rule 4: LIVE now uses a microsecond transmit scheduler. Heartbeat every
  100 ms; command group every 200 ms about 10 ms later; group frames 0.5 ms
  apart; burst frames 0.85 ms apart; status burst 4 identical frames 150 ms
  apart about every 39 s; OFF carries fresh room temperature; setpoint rounds
  up. Round 1 changes (2026-12-24): OEM heartbeat identity `10 79 AC 0A` with
  optional cold-start handshake; HEAT flags `09 05`; OFF flags `08 00` after
  the first HEAT (latched until GO LIVE), else `00 00`; config set uses the
  round 1 bytes (062 `...01 F1`, 063 `32 01 01`) and 01 order, 4 groups
  150 ms apart, starting about 2 s after GO LIVE only.
- Rule 10 / idle sleep (2026-12-24): wake uses the quiet-bus 87 ms 0x60D
  burst when the bus was quiet 2 s, then heartbeat + OFF; no config set, 60 s
  issue timer kept. OEM-like idle sleep stops all 500k TX after 10 s when
  Firefly is not asking for HEAT and the heater is plain idle or silent; 250k
  listening stays on; TX resumes on HEAT. Heater-lost does not fire during
  sleep. Wake answer requires fresh 0x2C4. Status burst: first at 0.1 s,
  period 38.5 s, room word latched at burst.
- Rule 6: OFF repeats every 200 ms during the 12 second wait.
- Rule 9: room ambient is used fresh for 20 s, last known value up to 60 s,
  then heat off. Mode/setpoint age (120 s) only blocks starting heat; while
  heat stays on, the last valid setpoint stays in use until a new valid
  setpoint or Firefly OFF. All thermostat frames older than 120 s turn heat
  off. Quiet heater while off is not an issue. Heater lost while awake or
  heating after 30 s is an issue.
- Rule 10: wake with heartbeat + OFF (no config set), 60 s issue timer;
  quiet-bus wake burst as in Rule 4. No wake while Firefly says OFF; bridge
  idle sleep applies instead.
- Rule 11/14: all 500k heat tests (`test_heat`, serial `HEAT`, `oem_heat`,
  `oem_heat_ff`) now use the proven OEM path: 2 s listen, cold-start wake burst,
  microsecond OEM scheduler, OEM config groups. Wake grace is 15 s from TX
  start. `wake500`/`burst500` use cold-start 10 78 frames. Built 2026-12-25,
  flashed to S3 COM5 (`36f2701`), not tested on hardware yet.
- Rule 12: in LIVE, a heater fault lasting 15 s stops heat, turns Firefly heat
  OFF, logs, stays LIVE and allows a new try after 30 s (Rule 21). In manual
  tests, a heater fault stops the test, sends OFF, and sets the fault lockout.
  Idle with fault value 4 is shown as a locked-idle issue, not a fault.
- Rule 21: LIVE heat attempt wait 4 minutes for HEATING; fault grace 15 s;
  lost heater 4 minutes; then send Firefly panel-style OFF (`0x19FEF99B`, data
  `81 FF FF FF FF FF FF 01`), log `ERR_HEATER_FAULT`/`ERR_HEATER_START_FAIL`
  plus `ERR_FF_HEAT_OFF`, stay LIVE, block new HEAT 30 s, then treat the next
  Firefly HEAT as a brand-new attempt. Built for S3 and C3 on 2026-12-25;
  included in S3 COM5 flash `36f2701` on 2026-12-25; not hardware-tested yet.
- Rule 18: 250k Firefly loss waits 60 s after GO LIVE or 30 s after frames
  worked, then runs a 12 s MCP accept-all test. Any 250k frame = wait longer
  (60 s, logged). No frames = timeout, heat off, running heater stopped with
  OFF (logged). Test repeats every 60 s while lost. Firefly frames return =
  filter restored, log, HEAT delayed 30 s. A 250k loss does not hold 500k TX
  at once. Quiet heater while off gives no popup. Another controller on the
  500k bus is detected and holds TX with an issue.
- Rule 19: FORCE HEATER OFF button on the Bridge page, always shown. In
  LIVE it offers Stop LIVE and then send OFF / Continue LIVE - send OFF /
  Cancel (`force_off_stop` / `force_off`). Not LIVE: warning popup with
  Yes - FORCE OFF. Works during a hold, sends OFF until plain idle or
  7 minutes, then delays HEAT 30 s.

**Earlier fixes kept:**

- Panel button message `1FEF9` no longer changes the cooling state.
- Stopping waits for plain idle: state `0x03`, sub-state `0x00`, fault
  `0x00`.
- Stop timeout is 420 seconds (7 minutes).
- `HEAT` and `test_heat` require plain idle (sub-state `0x00`).
- LIVE gives the Firefly bus 60 seconds after GO LIVE (when no frames were
  ever seen) before a 250k issue; 30 seconds after frames worked and stopped
  (Rule 18).

**Round 2 rule review (2026-12-24, applied in code; included in the 2026-12-25 S3 flash):**

- Rule 3: setpoint clamp REMOVED (2026-12-25, user request). The bridge sends
  the Firefly/test setpoint unchanged. OEM controller range is 41-100 °F;
  Firefly UI range is 50-90 °F, so no out-of-range request is expected.
  `ERR_SETPOINT_RANGE` keeps id 1 but is no longer logged; `ffSpOor` stays
  false. This replaces the earlier 57-97 °F clamp note under this review.
- Rule 5: 30 second setpoint hold keeps the old frames. Firefly OFF has a
  15 second settle. Setpoint changes while not LIVE + HEAT do not start a
  timer.
- Rule 15: a heat test stopped by `STOP_BRIDGE` or `STOP_ALL` sends OFF
  until plain IDLE (OEM shutdown). Tests that never turned on heat send no
  stop frame. The old Stop All Yes/No popup is removed; the STOP LIVE popup
  offers Cancel / Stop silently / Stop + send OFF when the heater may be
  running.
- Rule 20: persistent error log (100 entries, NVS, `ERRLOG` / `ERRLOG_CLEAR`,
  `/api/errlog`).
- Point 5: heat test ignores Firefly mode and setpoint. Missing room ambient
  frames (3 in a row / 15 s) stop the test with OFF-until-idle and a warning
  popup on `/test-500k` (`testWarnSeq` / `testWarn` in `/api/status`).
- Point 7: GO LIVE during a heat test shows a popup (Cancel / Stop heat test,
  then LIVE pending). Pending LIVE stops the test with OFF-until-idle, then
  starts LIVE automatically at idle (or at the 7 min stop limit). Bridge page
  shows `LIVE PENDING - TEST STOP`; `livePending` is in `/api/status`.
- Point 8: Test Live HEAT (and serial `HEAT`) sends the quiet-bus 87 ms 0x60D
  wake burst and the 4-group config set about 2 s after test start.
- Point 9 / 250k loss (user decision 2026-12-24): whole 250k Firefly loss
  waits 60 s after GO LIVE (nothing to turn off yet) or 30 s after frames
  worked, then runs a 12 s MCP accept-all test to look for ANY 250k frames.
  Any frames = wait longer (60 s, log it). No frames = timeout, stop heater,
  log it. A 250k loss no longer holds 500k TX at once. Mode/setpoint waits
  120 s. Room ambient uses last known value from 20 s to 60 s, then stops
  heat. Every stage logs an error-log entry.

**Earlier decisions (still active unless superseded above):**

- 250k Firefly lost in LIVE (SUPERSEDED 2026-12-24): the old rule stopped
  sending on 500k and did not send OFF. The new 250k loss rules in Rule 18
  replace it: wait, test accept-all, then stop heat on timeout.
- 250k returns and says HEAT: delay 30 seconds before sending HEAT.
- Force OFF is always on the Bridge page, in LIVE or not, with warning and
  confirm. It sends OFF until plain idle or 7 minutes.
- A quiet heater while off is normal. Send OEM traffic (100 ms heartbeat,
  200 ms OFF group) and no wake burst.
- Silent heater when Firefly asks HEAT: wake burst first, like OEM and the
  other project.
- Heater lost while awake or heating: 30 seconds, then issue and wake tries.
- Idle with fault value 4: show issue only, no fan command, until the real
  heater power-up test is done (TODO 1).
- Two controllers on one bus: detect the other controller's frames in LIVE,
  hold TX and show a 500k issue.

**Still to check on the real bus (after the user says flash):**

- Firefly decode on live traffic (mode, setpoint, room temperature, cooling).
- LIVE follow timing with a real heater.
- Wait-state popup and automatic resume.
- Heater that does acknowledge messages on the 500k bus.
- 7 minute stop timeout.
- Wake attempts with a real sleeping heater.
- Force OFF from the Bridge page, in LIVE and idle.
- Other controller detection with a real EasyStart Pro.
- 30 s heater-lost detection while heating.
- Rule 21 on the real heater: force/observe a failed start, confirm Firefly UI
  goes heat OFF, error log has the new entries, HOT stays off, and a new
  Firefly HEAT after 30 s starts a fresh 4 minute attempt.
- Frame timing measured on a scope or CAN analyzer: heartbeat 100 ms, command
  group 200 ms about 10 ms after heartbeat, 0.5 ms group spacing, 0.85 ms
  burst spacing. The scheduler compiles but has not been measured on hardware.
- The 0x62 / 0x63 config-set contents, heartbeat identity, and the extra
  0x08 command flag: see TODO 2.

---

## TODO — open hardware tests

### TODO 1: Heater cold power-up and idle fault value 4 (hard to test)

Power wiring limit: the heater supplies power to the EasyStart Pro controller.
So the heater cannot be power-cycled while the controller stays powered
without major rewiring or a separate bench supply.

What the captures already show:

- 1259 (heater alone at power-up, no controller): heater sends only 0x625,
  21,727 frames in 5.65 s, then silent. No 0x2C4 status, so no fault byte.
- 1305 (OEM plugged into a quiet heater): 0x2C4 state 02, then state 03,
  fault byte 0x00.
- 1324 (heater and OEM powered together): 0x2C4 state 02 -> 03, fault 0x00.
- No capture shows plain idle with fault value 4.

Current code: plain idle with fault value 4 is not treated as a real fault.
It shows a 500k issue, sends no fan commands, and does not heat.

Todo only if a bench supply or rewiring is ever available:

1. Power the EasyStart Pro from a bench supply so it stays on.
2. Cut heater main power (20 A fuse F1) for 10 s. The heater control box is
   fed through the 20 A fuse. The 5 A fuse in the controller lead only
   powers the controller and does not power down the heater.
3. Restore heater power. Record 500k frames for 2 minutes.
4. Look for 0x2C4 plain idle (state 0x03, sub-state 0) with fault 0x04.
   Does it clear by itself? How long does it take?
5. Decide: keep show-issue-only, or send a fan command (09 02) to release
   it. Fan-only is currently left out on purpose.

Without that test: keep the current handling (show issue, no fan, no heat).

### TODO 2: Understand the config set and the 0x62 message

The full 18-message config set is not identical in every OEM event:

- 01: full set x4 (150 ms apart), order starts 062,063,066,06D,10A, then
  05C..061,064,067..06C. 0x62 = `12 00 00 00 00 00 01 F1`.
- 09: full set x4 (150 ms apart), order starts 066, then 05C..064,067..06C,
  06D,10A. 0x62 = `12 00 00 00 00 00 00 F0`.
- 10: no full set. Only 0x62: 3 copies of `12 00 00 00 04 00 00 F0`, then
  4 copies of `12 00 00 00 08 00 00 F1`.
- Old captures 01 and 09 show 0x63 = `32 00 01 ...`; round 1 shows
  `32 01 01 ...`. The bridge sends the round 1 value.
- **Round 1 update (2026-12-24, SH-C30G captures):** at cold start/hot-plug
  the OEM uses 4 groups 150 ms apart, order starts `062,063,066,06D,10A,
  05C...`; 0x62 = `12 00 00 00 00 00 01 F1`; 0x63 = `32 01 01 ...`.
  Start is about 1.95 s after the first controller frame. No full set on
  screen wake, on later resume, or on an already-initialised hot-plug.
  Heartbeat steady bytes = `10 79 AC 0A`; `10/11` and `78/79` only change
  during cold-start handshake. Flags: HEAT `09 05`, FAN `09 02`, OFF after
  a run `08 00`, idle OFF before any run `00 00`.
  Bridge changes 1 to 8 (heartbeat identity + cold start, flags, config set
  bytes/order/timing, no config on wake, idle sleep, wake needs 0x2C4,
  status burst timing + room latch, and the quiet-bus 87 ms 0x60D wake burst)
  are applied in code on 2026-12-24 (in the 2026-12-25 S3 flash; not tested on the real
  bus). The burst is time based, not a fixed 328-frame count. The one
  313-frame 0x65 flood is left out on purpose. Fan-only is left out on
  purpose.
  See `OEM_DIFFERENCES.md` section F and `CAPTURE_ANALYSIS_ROUND1.md`.

Todo for 0x62 / 0x63 (OEM only, clean 500k capture, 15-20 s each):

1. A controller cold start is needed to see 0x62 and 0x63. You do not need to
   cycle heater power. File 1305 shows that unplugging the EasyStart Pro
   connector and plugging it back in while the heater stays powered sends the
   full 18-message set. Wait a few seconds between unplug and plug-in.
2. Change one setting at a time, easiest and most reversible first:
   a. Temperature units: F <-> C.
   b. Preset run time / timer: 30 min vs 2 h, or timer off vs on. Old file 10
      had 0x62 bytes `... 04 00 ...` and `... 08 00 ...`, so a time value is
      a strong candidate.
   c. Temperature offset / calibration: 0 vs +2 C.
   d. Sensor selection / zone, if the panel has it. This may change 0x63.
   e. Heat level / fan setting / operating mode (try last; these also change
      0x54 commands).
3. For each change: write down the change, capture from before replug to
   15-20 s after. Compare 0x62, 0x63, and set order with round 1
   (0x62 = `12 00 00 00 00 00 01 F1`, 0x63 = `32 01 01 ...`). Put the setting
   back before the next test.
4. If a setting changes a byte, record which setting maps to which byte and
   decide if the bridge must follow it.
5. If no user setting changes 0x62 or 0x63, they likely come from a service
   or factory setting. Keep the fixed round 1 values and close this TODO.

Other open checks for the real heater:

- The bridge now uses the OEM steady heartbeat value (`0D 10 79 AC 0A 20 70
  00`) and the cold-start handshake. On real tests, check that the heater
  accepts it. Also record why the OEM changes bytes 1 and 2 at controller
  start and wake.
- Watch the command flags too. The OEM uses `09 05` in round 1 for HEAT, `08
  00` OFF after a run, `00 00` idle OFF. Older captures had `01 05` in some
  runs. Record which setting or event makes the extra 0x08 bit appear.
- From the bridge test page (not LIVE, heater off), send one variant at a
  time. Check the heater replies with heartbeat and status and then takes
  OFF/HEAT normally. Stop if anything looks wrong.

### TODO 3: Setpoint clamp — REMOVED (2026-12-25)

- **Clamp removed by user request (2026-12-25):** the bridge no longer clamps
  setpoints. The Firefly UI range is 50-90 F, inside the real OEM controller
  range of 41-100 F, so an out-of-range request is not expected.
- Removed: `OEM_MIN_SETPOINT_F`/`OEM_MAX_SETPOINT_F`, the raw clamp
  (`MIN_HEATER_SETPOINT_RAW`/`MAX_HEATER_SETPOINT_RAW`), and the clamp blocks.
  The `0x54` setpoint conversion formula is unchanged.
- **All-setpoint guard added (2026-12-25, user request):** `setpointInRange()`
  checks every source against 41-100 F. Firefly out-of-range: log
  `ERR_SETPOINT_RANGE` (id 1) and keep last valid setpoint (ignore if none).
  Test out-of-range: reject with plain message and no TX. Web setpoint box
  has `min=41 max=100`. `ffSpFireflyF`/`ffSpOor` now show a rejected Firefly
  value (red on Bridge/250k pages) when a valid previous setpoint exists.
- **Test page step buttons and OOR reset (2026-12-25, user request):** up/down
  (▲/▼) buttons next to the Setpoint °F and Fake ambient °F boxes change the
  value by 1 °F inside each input's min/max (Setpoint 41-100 F, Fake ambient 41-100 F; the OEM range is the master for both). The Setpoint button text updates at once. If the user types an
  out-of-range value, it is reset to the min or max and a `Temperature
  adjusted` popup says the old value and the reset value. Server test guards
  still reject OOR serial values with no TX. Built S3 1097615 bytes 83%, C3
  1200375 bytes 91%; S3 flashed to COM5 as `c7295dc` (code `8f2d600`) on
  2026-12-25 (upload and hash verify PASS, boot log OK); C3 not flashed; not
  hardware-tested or UI-viewed yet.

- **2026-12-25 user request:** "Change the listen 500k test to be unlimited. It will be stopped manually". `listen500` now has no time limit and no automatic timeout. It reports the elapsed time and frame counts when Stop all tests is pressed; the result sentence ends with `(stopped manually)`. Button and running-test text updated to remove `10 s`; serial and help text say `until Stop all tests`. Built S3 1097907 bytes 83%, RAM 63724 19%; C3 1200667 bytes 91%, RAM 55040 16%; both compile PASS; S3 flashed to COM5 as `1b719dc` on 2026-12-25 (upload PASS, hash verify PASS, hard reset, boot log OK: KILOVER, AP URL, TWAI ready); not hardware-tested or UI-viewed yet.

