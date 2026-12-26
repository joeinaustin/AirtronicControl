# OEM trace differences — possible problem list

Last updated: 2026-12-25 (Rule 21 added).

This file lists every known difference between what the factory (OEM)
EasyStart Pro controller did in the captures and what the Buffy bridge does
now. Keep it as a fault-finding list. If the heater does something unexpected,
check these items first.

Sources:

- `EsparWebController/captures/oem/*.csv` (11 OEM captures).
- `EsparWebController/captures/shc30g/*.csv` (5 new OEM-only captures,
  2026-12-24, SH-C30G with diCAN). See `CAPTURE_ANALYSIS_ROUND1.md`.
- `Buffy-bridge/Buffy-bridge.ino` at current HEAD (2026-12-25, after review
  items 1-20).
- `BRIDGE_RULES.md` (Rules 1 to 21 and TODO 1 to TODO 3).

Status note: "Applied in code" below means the change is in the current
source. Rule 21 (LIVE heater failure -> Firefly heat OFF) and the fixed 500k
heat tests (2026-12-25, commit `36f2701`) are built for S3 and C3. The later S3
build at commit `1b719dc` (with unlimited `listen500`) was flashed to COM5 on
2026-12-25 (upload and hash verify passed, boot log OK); C3 is not flashed.
The working tree also has unflashed review fixes 2-5 (see
`COMPUTER_TRANSFER_BUFFY.md`). Not tested on the live bus yet.

Why this file changed on 2026-12-25: new C9 for Rule 21 LIVE heater failure ->
Firefly heat OFF (flashed to S3 COM5 2026-12-25 in `36f2701`); C5 updated to separate LIVE fault
handling from manual test fault lockout. C2 removed the external-cooling check
because that dead code was removed from the firmware; real Firefly zone
cooling still turns heat off. C2 now uses the 20 s room grace/60 s timeout
and 120 s thermostat stale rules. C3 now describes the current 250k-loss wait
(60 s start / 30 s loss), 12 s accept-all test, and no immediate 500k TX
hold. C5 adds the fault lockout in manual tests (bridge closes until GO LIVE,
RESET_PASSIVE, or reboot); in LIVE, Rule 21 turns Firefly heat OFF, stays LIVE
and allows a new try after 30 s (new C9, 2026-12-25). The old "not flashed yet" notes became a clear "applied in code;
latest firmware not flashed" status so nobody assumes these changes are on the
board. Build/flash state lives in `COMPUTER_TRANSFER_BUFFY.md` and README.
The S3 flash on 2026-12-25 now includes these changes; per-change lines below
that say "not flashed" were true when the change was written and mean "not
tested on the live bus yet".

"Bridge" below means the code in LIVE mode unless marked as test-only.
"OEM" means the EasyStart Pro controller in the captures.

---

## A. Frame contents that still differ from the OEM

### A1. Heartbeat identity (confirmed by round 1 captures)

- **OEM:** steady value is `0D 10 79 AC 0A 20 70 00`.
  - At controller cold start only: `10 78` for about 4.0 s, `11 78` for
    about 6.1 s, `11 79` for about 1.8 s, then `10 79` on the next wake.
  - Screen tap wake after sleep: stays `10 79`. No `11` bytes.
  - Bytes after `AC 0A` are always `20 70 00`.
- **Bridge (after 2026-12-24 change):** LIVE and queued heartbeat use
  `0D 10 79 AC 0A 20 70 00`. If GO LIVE starts with a silent heater, LIVE
  first sends the OEM cold-start handshake: `10 78` 4.0 s -> `11 78` 6.1 s
  -> `11 79` 1.8 s -> `10 79`. If the heater was heard in the last 5 s,
  it starts at `10 79`. Applied in code; latest firmware not flashed.

### A2. Command flag bytes (answered by round 1 captures)

- **OEM round 1 (all 5 files):**
  - HEAT: `09 05` (never `01 05`).
  - FAN ONLY: `09 02`.
  - OFF after a heat or fan run (cooldown and later idle): `08 00`.
  - OFF at cold start before any run: `00 00`.
  - `08 00` stays after the heater returns to plain idle; it clears only
    at controller power-up.
- **Bridge (after 2026-12-24 change):** HEAT `09 05`; OFF `08 00` after the
  first HEAT in the controller run, else `00 00`. The flag latch clears at
  GO LIVE. Same helper is used in LIVE and the queued test path. Applied
  in code; latest firmware not flashed.
- **Left out on purpose:** fan-only `09 02` (user decision).

### A3. No fan mode

- **OEM:** sends `09 02` commands for fan mode and used a fan run to clear
  the idle fault-4 power-up lock (see TODO 1).
- **Bridge:** never sends a fan command. Every non-HEAT state becomes OFF.
- **Risk:** the bridge cannot clear the power-up lock, and the heater never
  gets fan-only ventilation.

### A4. Full configuration set (18 messages) and the 0x62 message

- **OEM:** full set is not the same in every event.
  - 01: 4 groups of 18, order starts `062,063,066,06D,10A,05C...`; 0x62 ends
    `... 00 01 F1`.
  - 09: 4 groups of 18, order starts `066,05C..064,067..06C,06D,10A`; 0x62
    ends `... 00 00 F0`.
  - 10: no full set. Only 0x62: 3 copies of `... 04 00 00 F0`, then 4 copies
    of `... 08 00 00 F1`.
- **Round 1 (1305 hot-plug and 1324 cold power-up):** full set starts about
  1.95 s after the first controller frame, 4 groups 150 ms apart, order
  starts `062,063,066,06D,10A,05C...`; 0x62 = `12 00 00 00 00 00 01 F1`,
  0x63 = `32 01 01 ...`. No full set on an already-initialised hot-plug
  (1310, 1327), on screen wake after sleep, or on the 1324 resume.
- **Bridge (after 2026-12-24 change):** sends the round 1 set: 0x62
  `...01 F1`, 0x63 `32 01 01`, round 1 order (`062,063,066,06D,10A,05C...`),
  4 groups 150 ms apart, starting about 2 s after GO LIVE (or restored
  LIVE). No config set on wake attempts. Applied in code; latest firmware not flashed.
- **Risk:** 0x62 and 0x63 still vary between captures. Round 2 tests what
  setting drives them.

### A5. 0x63 message, second byte

- **OEM old captures:** `32 00 01 ...`.
- **OEM round 1 (both full sets, 1305 and 1324):** `32 01 01 ...`.
- **Bridge (after 2026-12-24 change):** sends `32 01 01 00 00 00 00 00`
  for the cold-start full set. (Applied in code; latest firmware not flashed.) The byte may follow a
  controller setting; see round 2 test 1.

### A6. 0x62 / 0x6D / clock values fixed

- **OEM:** 0x6D is `12 ... F0` in the full sets; clock 0x10A is fixed in our
  captures (`10 00 01 20 10 01`). 0x62 value varies as in A4.
- **Bridge:** sends the 09 values fixed, including a fixed clock.
- **Risk:** if the heater ever uses the clock or settings, the bridge does not
  update them like the OEM.

### A7. Room temperature source and value

- **OEM:** room word in 0x54 and 0x65 comes from the EasyStart Pro's own room
  sensor (or an external sensor).
- **Bridge:** sends the Firefly ambient word. This can differ in value, place,
  update rate and filtering.
- **Risk:** the heater regulates on the room word it receives. A different
  number or a slower update can change run time, control pauses and comfort
  compared with the OEM, even though the frame format is the same.
- **Bridge (after 2026-12-24 change):** LIVE holds the room word from the
  last 0x65 burst start and uses it in 0x54 and 0x65 until the next burst,
  like the OEM. If Firefly room is stale, it sends `FE FF` at burst time
  and while stale. The queued test path still sends the live room value.
  (Applied in code; latest firmware not flashed.) (OEM warning from the other project: HEAT with
  `FE FF` and sensor mode `01` off made the heater regulate on 0 °C. The
  bridge only sends `FE FF` in OFF, and in HEAT only if the Firefly room is
  stale, which also blocks HEAT by rule.)

### A8. Status burst sequence and first burst timing

- **OEM round 1:** first burst about 0.08 to 0.10 s after the first
  controller frame. Bursts are 4 frames 150 ms apart, about every 38.1 to
  38.9 s while awake. Sequence 01, 02, 03 rolls per burst. Bursts pause
  during controller sleep. Room word in 0x65 equals the 054 room word.
  One early burst appeared 10 s after the first in 1305.
- **Bridge (after 2026-12-24 change):** same format. First burst 0.1 s
  after GO LIVE and after each wake from idle sleep; period 38.5 s; room
  word latched at burst start and used in 054 and 065 until the next burst.
  (Applied in code; latest firmware not flashed.)

### A9. Off command room value uses Firefly value

- Fixed in this review: OFF now carries the Firefly room value when fresh.
  Covered by A7 for the value itself.

---

## B. Timing differences that remain

The new LIVE scheduler targets the OEM numbers. These are not yet measured
on hardware, and some parts are approximate.

### B1. Frame spacing not measured

- **OEM measured (clean stretches):** command frames start 0.5–0.6 ms apart;
  burst frames about 0.5–1.5 ms apart (median about 0.9 ms).
- **Bridge target:** 0.55 ms in a command group, 0.85 ms in a burst, using
  `delayMicroseconds` waits between `twai_transmit` calls.
- **Risk:** the TWAI driver and loop load can stretch these gaps. No scope or
  analyzer check has been done yet.

### B2. Heartbeat to command offset

- **OEM:** command group starts about 10 ms after the heartbeat (median
  9.8 ms).
- **Bridge target:** 10 ms, with microsecond anchors.
- **Risk:** small jitter only. Verify on hardware.

### B3. Heartbeat period and wobble

- **OEM:** median 100 ms, but it varies about 80 to 110 ms in normal running
  and has a few 50 ms doubles at start/wake transitions.
- **Bridge:** fixed 100 ms anchor; falls back and resyncs if it falls more
  than 300 ms behind.
- **Risk:** not identical wobble. Normally small.

### B4. Heartbeat inside wake/init bursts

- **OEM:** heartbeat and command group keep running while the wake groups go
  out; a heartbeat sometimes lands inside the burst frame list.
- **Bridge:** scheduler inserts an overdue heartbeat or command group between
  burst frames. Delays can be up to one frame gap (about 0.85 ms) plus the
  inserted group time.
- **Risk:** close to OEM but not exact. Also a 15 ms burst group can delay
  the web server and other loop work briefly.

### B5. Status frame during a burst

- **OEM:** status frame can interleave with normal traffic.
- **Bridge:** a status frame due during a 15 ms init burst waits until the
  burst group ends.
- **Risk:** up to 15 ms late, about every 39 s.

### B6. Init burst phase at GO LIVE

- **OEM 01 capture:** burst starts about 50 ms after a heartbeat (controller
  boot).
- **Bridge:** at GO LIVE it sends the first heartbeat, starts the init group,
  and may insert the command group at +10 ms inside the group.
- **Risk:** phase is not identical to the 01 capture. Unknown if the heater
  cares.

### B7. Full set at every GO LIVE even if heater is awake

- **OEM:** full set seen at controller boot and during a heat wake/cooldown
  in 09. Not sent while already running normally.
- **Bridge:** always sends 4 init groups at GO LIVE (or restored LIVE), even
  when the heater is awake and idle.
- **Risk:** the OEM controller also sends at boot, so this is close. If the
  heater reacts badly to a config set while heating, this could matter.
  The bridge does not send the set in normal LIVE except wake attempts.

### B8. Wake groups: 4 groups, sometimes 3 in traces

- **OEM:** 4 groups seen in 01 and 09; 3 in the 0x62-only event in 10. Some
  3-group events may be logger holes.
- **Bridge:** always 4 groups per attempt, retry every 15 s.
- **Risk:** low.

### B9. Wake schedule after no answer

- **OEM:** no traces of a heater that stays asleep after a wake attempt.
- **Bridge:** retries 4 groups every 15 s, shows an issue after 60 s, keeps
  trying.
- **Risk:** this is a bridge rule, not measured OEM behavior.

---

## C. Behavior differences that come from our rules (intentional)

These are not from the OEM traces, but the heater will see different command
sequences than with the EasyStart Pro. Keep them in mind when diagnosing.

### C1. Slower setpoint changes

- **OEM:** OFF then new HEAT in as little as 7.0 s (10 capture) and 7.7 s
  (07 capture); no 30 s settle; heating continued during cooldown.
- **Bridge:** 30 s steady setpoint wait, 12 s OFF gap, 15 s minimum between
  changes, max 2 changes per minute. Sends OFF during the settle wait.
- **Risk:** slower response, and the heater may be told OFF where the OEM
  would have kept the same or changed heat sooner.

### C2. Firefly conditions can turn heat off

- **Bridge:** room older than 20 s uses the last value for up to 60 s, then
  OFF. Thermostat mode/setpoint older than 120 s turns heat off. Also OFF
  when any zone is cooling or the setpoint is still settling.
- **OEM:** no Firefly bus; it only knows its own panel and timers.
- **Risk:** heater gets OFF or stays OFF in states where the OEM would heat.
  This is required by the project rules.

### C3. 250k Firefly loss, held TX and Force OFF

- **Bridge:** on 250k loss it waits (60 s after GO LIVE, 30 s after frames
  worked), then runs a 12 s MCP2515 accept-all test. Any 250k frame means
  wait longer; no frames means timeout, heat off, running heater stopped with
  OFF. It does not hold 500k TX at once. On recovery it delays HEAT 30 s.
  Force OFF sends OFF + heartbeat until plain idle or 7 minutes.
- **OEM:** no such state; it sends heartbeat and commands continuously.
- **Risk:** intended safety behavior, but it does not look like an OEM
  controller to the heater during a 250k problem.

### C4. Heater lost while awake or heating

- **Bridge:** after 30 s with no heater frames while the last state was not
  plain idle, it stops HEAT, shows an issue and starts wake attempts. When the
  heater answers, it sends 12 s OFF before HEAT.
- **OEM:** no trace of this fault case; behavior unknown.
- **Risk:** if a real heater can pause frames longer than 30 s while busy,
  the bridge will stop heat and try to wake.

### C5. Heater fault handling and idle fault value 4

- **Bridge in LIVE (Rule 21, 2026-12-25):** a fault that lasts 15 s ends the
  Firefly heat request: stop HEAT, send the proven Firefly panel-style heat OFF
  frame on 250k, log `ERR_HEATER_FAULT` and `ERR_FF_HEAT_OFF`, stay LIVE, and
  block a new HEAT only 30 s. After 30 s a new Firefly HEAT is a brand-new
  attempt. A fault shorter than 15 s can clear and the heater can retry.
- **Bridge in manual tests:** any fault state or fault code stops the test,
  sends OFF until idle, logs the error, and closes the bridge (fault lockout)
  until GO LIVE (one retry), RESET_PASSIVE, or a reboot.
- **Bridge exception:** idle with fault value 4 is shown as a locked-idle
  issue, not a fault, and no fan command is sent.
- **OEM:** fault handling and fault-4 behavior are not in the captures.
- **Risk:** the OEM might clear or handle a fault differently, and might use
  fan mode for the power-up lock. See TODO 1.

### C6. Other controller on the 500k bus

- **Bridge:** detects controller heartbeat/command frames from another node
  while LIVE, holds TX and shows an issue. The factory EasyStart Pro must be
  off or disconnected.
- **OEM:** not applicable (it is the only controller).
- **Risk:** detection could see a false frame or miss one during a bus error.
  Two active controllers cause heater fault P000342.

### C7. Passive mode and startup

- **Bridge:** sends nothing at boot or in passive mode. Only GO LIVE (or
  restored LIVE) starts 500k traffic.
- **OEM:** sends continuously whenever powered.
- **Risk:** intentional rule. The heater will be silent until GO LIVE.

### C8. OFF gap when heater is already idle

- **Bridge:** after wake or heater recovery it sends OFF for 12 s before HEAT.
- **OEM:** no proof it waits when the heater is already idle; it did wait
  about 7 s after a setpoint OFF in captures.
- **Risk:** slower start, no known heater harm.

### C9. LIVE heater failure turns Firefly heat OFF (Rule 21, 2026-12-25)

- **Bridge:** in LIVE, waits up to 4 minutes for HEATING (`0x09`) so the
  heater can try several starts. A lasting fault (15 s) or heater status lost
  for 4 minutes also ends the request. On give-up it stops HEAT, sends the
  Firefly panel-style OFF frame (`0x19FEF99B`, data
  `81 FF FF FF FF FF FF 01`) on the 250k bus, logs errors, stays LIVE, and
  allows a new Firefly HEAT after 30 s as a brand-new attempt. Normal setpoint
  idle while Firefly still says HEAT is not a failure.
- **OEM:** the EasyStart Pro is the thermostat itself, so there is no second
  Firefly UI to turn off. No equivalent trace behavior.
- **Risk:** intended safety behavior, but this is the only normal-firmware
  250k data frame the bridge sends. If the Firefly rejects or ignores the
  frame, the bridge logs `FF heat OFF TX failed` only when MCP2515 TX fails;
  an accepted frame with no UI change is not confirmed by the bridge (only
  T-1b on the real Firefly confirmed the frame). Not tested in LIVE yet.

---

## D. Test-mode and non-LIVE paths that are not OEM-like

- `HELLO`, `test_off`, `send_off`, `wake500`, `hb500`, `temp-only-bridge`,
  `stop_all_and_off`, and non-LIVE Force OFF still use the old simple TX queue:
  3 ms between frames, one frame per loop, and one-shot config/command calls.
  They are probes and shutdown paths, not heat starts.
- **Fixed 2026-12-25:** `HEAT`, `test_heat`, `oem_heat`, and `oem_heat_ff`
  no longer use the old queue. All four now use the proven OEM start path:
  2 s listen, cold-start wake burst, OEM microsecond scheduler, OEM heartbeat/
  command/status rhythm, and 4 config groups 150 ms apart. The old queue path
  was the reason `test_heat` and serial `HEAT` failed while `oem_heat` worked.
- `wake500` now sends the cold-start wake frame `0D 10 78 AC 0A 20 70 00`;
  `burst500` uses the cold-start 10 78 burst when the heater is silent.
- Test modes still do ACK checks with a 4 ms wait after each frame on the old
  queued paths; LIVE and the OEM heat test scheduler do not.

---

## E. Bridge internals that can cause bus differences (possible bugs)

- The LIVE scheduler and the old queue both exist in the same sketch. In LIVE
  the queue should stay empty, except during a non-LIVE switch. If queue
  traffic and scheduler traffic ever mix, frame spacing and repeated bursts
  can differ.
- `serviceLiveTx` uses `delayMicroseconds` waits and can block the main loop
  for about 15 ms during each init group. Web requests and CAN receive handling
  can be delayed by that much.
- If the microsecond schedulers fall far behind (pause, reset, long block),
  they resync by jumping the anchor. That can skip or bunch a heartbeat or
  command group compared with the OEM cadence.
- `twai_transmit` returns after queueing, not after the frame leaves the bus.
  If the TWAI hardware TX queue fills, the real bus timing can stretch without
  any warning.
- The bridge counts TX frames (`tx500`) when accepted by the driver, not when
  acknowledged or sent on the wire. Do not use that count as proof of bus
  timing.

---

## F. Round 1 capture findings (2026-12-24)

Full details: `CAPTURE_ANALYSIS_ROUND1.md`.

### F1. OEM controller sleeps when idle; bridge never sleeps

- **OEM:** with heater off and no screen touch, the controller stops all
  500k TX after about 9 to 12 s awake. Heater stops 0x625/0x2C4 about
  0.2 s later. On screen tap, controller resumes 60D + 054 OFF + 065
  within 0.2 s; heater answers in about 0.1 to 0.2 s.
- **Bridge before:** LIVE sent 60D 10/s + 054 OFF 5/s + 065 bursts
  forever, so the heater never slept.
- **Decision (user, 2026-12-24): option (b), stop like OEM.** Bridge now
  stops all 500k TX after 10 s when Firefly is not asking for HEAT, the
  config set is done, and the heater is plain idle (or silent/unknown).
  250k listening stays on. TX resumes at once when Firefly asks HEAT, then
  the normal wake and OFF gap rules apply. "Heater lost" does not fire
  while sleeping. Status JSON has `liveSleep`. Applied in code; latest firmware not flashed.
- **Remaining question:** whether the bridge idle timer should match the
  OEM's ~9 s screen timeout more closely (round 2 idle-timeout test).

### F2. Heater cold power-up with no controller

- **OEM/heater:** power-up with no controller sends 0x625 only,
  back-to-back, 21,727 frames in 5.65 s (`25 00 CE BA...`), then silent.
  No 0x2C4 status; fault byte unknown from this test.
- **Bridge:** current wake logic treats any 0x625 as "heater answered".
  A 625-only flood would clear `g_wakeActive` while `heaterFresh()` is
  still false. After the flood ends, wake restarts.
- **Applied 2026-12-24 (user approved):** a wake answer needs a fresh
  0x2C4 status in the last 5 s (`heaterStatusHeard()`). A 0x625-only cold
  boot flood is ignored for wake and for the cold-start heartbeat check.
  Applied in code; latest firmware not flashed.
- **TODO 1:** still needs the 20 A heater fuse test for fault value 4.

### F3. OEM fast 60D burst and 065 flood at wake

- At the start of each 60D TX window (plug, cold start, tap wake, resume
  after gap) the OEM sends 328 copies of 0x60D in about 96 ms, then
  normal 100 ms heartbeat. One wake in 1327 sent 313 copies of 0x65 in
  0.09 s.
- **Bridge:** sends none of these bursts.
- **Sender is clear from the CAN ID:** 0x60D and 0x65 are controller
  (EasyStart Pro) frames. The heater sends 0x625 and 0x2C4/0x2C5/0x2C6.
  So both long bursts are from the controller, not the heater.
- **Older traces check (2026-12-24):** the 60D burst is normal OEM
  controller behavior. It appears in older OEM captures too, at the start
  of each controller send window: 01 (n=327, 48.25 s), 02 (n=198 and 253),
  03 (n=200 and 231), 05 (n=233), 07 (n=32), 09 (n=228, 22, 20, 62, 330,
  214, 317), 10 (n=273). Usually about 90 to 120 ms long, then 100 ms
  heartbeat. First cold start uses `0D 10 78...`, later ones `0D 10 79...`.
  The 313-frame 065 flood appears only once, in 1327 at 317.594 s (n=313,
  89 ms, `C0 02 02 00...`), right when 60D resumes at 317.569. No other
  capture (old or new) has a 065 run of 20 or more frames.
- **When does the burst happen (check 2026-12-24):** in all bursts but one,
  no heater frame (625/2C4/2C5/2C6) appeared in the 2 s before the burst.
  The exception is 1310 at 20.33 s: the last heater frame was about 1.45 s
  before. In 1324 the controller and heater were powered together. The
  controller's first 60D at 77.185 used the cold-start `10 78` with normal
  100 ms spacing (101, 100, 100 ms) and NO burst. The heater had already
  sent 625 and 2C4 at 77.159, just before. So the burst appears when the
  controller starts to send on a quiet bus with a silent heater. It does
  not appear when the heater is already awake. 1259 (heater alone) cannot
  show a 60D burst because no controller was powered. It only shows the
  heater cold-boot 625 flood.
- **Burst shape (check 2026-12-24, SH-C30G captures):** 327 copies of
  0x60D sent back-to-back for 86.5 to 86.9 ms (mean 0.265 ms per frame).
  That is full CAN wire speed (one 8-byte frame at 500k is about 0.26 ms).
  No idle time between frames. Right after the 327th frame comes the normal
  054-057 group, then 065 status, then normal 100 ms heartbeat (next 60D
  about 9.5 ms after the group). The count is 327 every time: hot-plug,
  cold start, resume after silence, silent heater or quiet heater. The
  heater's first frame comes about 186 ms after burst start (about 99 ms
  after burst end). So it is not "send until ACK" and not "send until the
  heater wakes": it is a fixed flat-out burst of about 87 ms. If the heater
  did not ACK, a CAN transmitter would go bus-off after about 32 failed
  frames. Instead the stream is clean and normal traffic follows. So the
  heater ACKs these frames even when it is off/asleep. Old captures show
  198 to 330 frames: the old adapter drops frames at about 3750 frames/s;
  01 (327) and 09 (330) match the new count.
- **Applied 2026-12-24 (user approved):** wake burst by time, 87 ms
  (`LIVE_WAKE_BURST_US`), 0x60D flat out, sent only when the 500k bus was
  quiet for 2 s (`BUS_QUIET_MS`, no RX or TX) and no fresh 0x2C4 in 2 s.
  Trigger: any moment LIVE starts to send on a quiet 500k bus (GO LIVE,
  wake from idle sleep, or after a 250k bus hold clears), with a 2 s
  anti-repeat guard. Frames are fed non-blocking to
  the small TWAI queue each loop pass (no long block of web/250k work), and
  any un-ACKed frame is dropped at 87 ms with `twai_clear_transmit_queue()`.
  Frame count is logged (`[LIVE] Wake burst done: N frames in M ms`) for
  the live test. After the burst: OFF group + first 0x65 at once, heartbeat
  10 ms later, next group +120 ms. Applied in code; not tested on hardware; latest firmware not flashed.
  Still not copied: the 065 flood; it looks like a one-off controller glitch.

### F4. Heater acts on 054, not on heartbeat alone

- In 1310 the 60D heartbeat stops during idle awake windows while 054
  continues; the heater keeps sending 0x625/0x2C4. When 054 stops, the
  heater stops. A silent heater wakes about 0.1 to 0.2 s after 054.
- **Applied 2026-12-24:** the 4 init groups are removed from wake
  attempts; heartbeat + 054 OFF run; the 60 s wake issue timer is kept.
  Applied in code; latest firmware not flashed.

### F5. Room word is held between status bursts

- OEM 054 room word changes only at 065 burst time (about every 38 s);
  between bursts it stays fixed. Bridge sends the live Firefly room value
  every 200 ms.
- **Applied 2026-12-24:** latch the room word at each 065 burst start and
  use it for 054 and 065 until the next burst. Keep the "FE FF when Firefly
  room is stale" safety rule. Applied in code; latest firmware not flashed.

### F6. Other timing checked in round 1

- 60D->first 054 offset about 9.5 ms (bridge 10 ms: OK).
- 054 group start-to-start 200.0 ms (bridge 200 ms: OK).
- 054 frames 0.2 to 0.9 ms apart (bridge 0.55 ms: OK, rough host time).
- 625 alive 100 ms; 2C4 status 220 ms (heater side; bridge does not TX).
- Init groups 150 ms apart, 18 frames each (bridge matches count and gap).
- 0x2C4 states seen: 02 wake, 03 idle, 08 heat start, 09 heating (byte1
  20 = burner on), 01 stop, 03 08 cooling, 21 00 fan only.
- No fault codes in round 1 captures; area 2C4 fault byte stayed 0x00.

## How to use this list

If the heater behaves differently from the OEM:

1. Check section B first for timing and section A for frame contents.
2. Check section C for our intentional rules.
3. If a test mode was used, check section D.
4. Capture the 500k bus with a clean logger and compare the first 5 seconds
   around the event with the OEM captures listed above.
5. Record the result in this file and update `BRIDGE_RULES.md` if the rule
   changes.

## G. Summary of round 1 changes (2026-12-24)

Applied in code (latest firmware not flashed; not tested on the real bus):

1. Heartbeat identity `0D 10 79 AC 0A 20 70 00`; cold-start handshake after
   GO LIVE into a silent heater.
2. HEAT flags `09 05`; OFF flags `08 00` after first HEAT, else `00 00`.
3. Config set bytes and order from round 1 (`062,063,066,06D,10A,05C...`,
   062 `...01 F1`, 063 `32 01 01`).
4. Config set 4 groups 150 ms apart starting about 2 s after GO LIVE only;
   no config set on wake; 60 s wake issue timer kept.
5. Idle sleep: stop all 500k TX after 10 s idle; keep 250k listening;
   resume on HEAT; no heater-lost issue in sleep.
6. Wake answer needs fresh 0x2C4 status; 625-only cold-boot flood ignored.
7. Status burst: first at 0.1 s, period 38.5 s, room word latched at burst.

Left out on purpose: fan-only `09 02`.

8. Quiet-bus wake burst: 0x60D flat out for 87 ms when the 500k bus was
   quiet 2 s and no fresh 0x2C4 in 2 s (GO LIVE or wake from sleep).
   Frame count is not fixed; duration matches the OEM. (Applied in code; latest firmware not flashed.)

Not copied: the one 313-frame 065 flood (looks like a controller glitch).

Related open work: TODO 1 (cold power-up test, fault value 4) and TODO 2
(config set 0x62, heartbeat bytes at start, command flag bit) in
`BRIDGE_RULES.md`.
