# OEM trace differences — possible problem list

Last updated: 2026-12-24.

This file lists every known difference between what the factory (OEM)
EasyStart Pro controller did in the captures and what the Buffy bridge does
now. Keep it as a fault-finding list. If the heater does something unexpected,
check these items first.

Sources:

- `EsparWebController/captures/oem/*.csv` (11 OEM captures).
- `Buffy-bridge/Buffy-bridge.ino` at commit `78c41ab`.
- `BRIDGE_RULES.md` (Rules 1 to 19 and TODO 1 / TODO 2).

"Bridge" below means the code in LIVE mode unless marked as test-only.
"OEM" means the EasyStart Pro controller in the captures.

---

## A. Frame contents that still differ from the OEM

### A1. Heartbeat identity

- **OEM:** `0D 10 79 AC 0A 20 70 00` in steady state. Two bytes move at
  controller start and during a wake event: byte 1 goes `10`/`11`, byte 2
  goes `78`/`79` (seen in 01 and 09).
- **Bridge:** fixed `0D 10 82 B6 09 20 70 00`, copied from the other project.
- **Risk:** the heater may check the identity in some state, or may use the
  changing bytes. The other project found a heater accepts made-up IDs. Our
  earlier heat test with this bridge value worked.
- **If a problem appears:** change the bridge to the OEM steady value and
  record the changing bytes at start/wake. See TODO 2.

### A2. Extra command flag bit (0x08)

- **OEM:** HEAT command starts `09 05` in several captures (03 to 08 and
  early 09) and `01 05` in 10 and late 09. OFF command starts `08 00` in
  several captures and `00 00` in 01, 02 and 10.
- **Bridge:** always `01 05` for HEAT and `00 00` for OFF.
- **Risk:** unknown meaning. If the bit selects a heat level, mode or
  priority, the heater may act differently from the OEM in some situation.
- **If a problem appears:** try the other form and log which OEM setting
  turns the bit on. See TODO 2.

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
- **Bridge:** sends the 09 full set, fixed, as 4 groups 150 ms apart at GO
  LIVE and at each wake attempt.
- **Risk:** 0x62 clearly changes with something on the controller. The bridge
  sends one snapshot. If the heater expects another 0x62 value, or a partial
  update, it may ignore a setting, wake slowly, or behave differently from the
  OEM.
- **If a problem appears:** capture what changed on the EasyStart Pro before
  the wake; use the TODO 2 plan.

### A5. 0x63 message, second byte

- **OEM:** `32 00 01 ...` in both full-set captures.
- **Bridge:** now matches `32 00 01 ...` (sensor selection stays `01`).
- No known difference now.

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
- **Bridge when Firefly room is stale:** sends OFF with "not available"
  (`FE FF`) in the room field and 0x65 also sends `FE FF`. The OEM always has
  a room value and sends it. (OEM warning from the other project: HEAT with
  `FE FF` and sensor mode `01` off made the heater regulate on 0 °C. The
  bridge only sends `FE FF` in OFF.)

### A8. Status burst sequence and first burst timing

- **OEM:** sequence number 1 to 3, constant in a burst, next number next
  burst. Burst about every 39 s. Captures start mid-run; the first burst time
  after controller start is not known.
- **Bridge:** same format and interval. First burst about 1 s after GO LIVE.
  Sequence keeps running across runs; it is not reset.
- **Risk:** low. Only timing of the very first burst and sequence phase may
  differ from the OEM at controller boot.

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

- **Bridge:** OFF when Firefly room is older than 20 s, thermostat older than
  30 s, any zone is cooling, external cooling seen in 15 s, or setpoint is
  still settling.
- **OEM:** no Firefly bus; it only knows its own panel and timers.
- **Risk:** heater gets OFF or stays OFF in states where the OEM would heat.
  This is required by the project rules.

### C3. 250k Firefly loss, held TX and Force OFF

- **Bridge:** on 250k loss it stops ALL 500k sending and shows an error. A
  heater that is busy stops itself after about 15 s of silence. On recovery
  it delays HEAT 30 s. Force OFF sends OFF + heartbeat until plain idle or
  7 minutes.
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

- **Bridge:** any fault state or fault code stops heat and sends OFF, except
  idle with fault value 4 (shown as a locked-idle issue, no fan release).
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

---

## D. Test-mode and non-LIVE paths that are not OEM-like

- `HELLO`, `HEAT`, `test_heat`, `test_off`, `send_off`, `wake500`, `hb500`,
  `temp-only-bridge` and `stop_all_and_off` still use the old simple TX queue:
  3 ms between frames, one frame per loop, and single config burst calls.
  They are made for testing, not for OEM-like operation. Only LIVE uses the
  new microsecond scheduler. If a test causes an unexpected heater response,
  remember the frame timing there is different.
- Non-LIVE Force OFF also uses the simple queue (3 ms spacing).
- HELLO and manual HEAT tests send only one 18-message group, not 4 groups
  150 ms apart.
- Test modes do ACK checks with a 4 ms wait after each frame; LIVE does not.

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

## How to use this list

If the heater behaves differently from the OEM:

1. Check section B first for timing and section A for frame contents.
2. Check section C for our intentional rules.
3. If a test mode was used, check section D.
4. Capture the 500k bus with a clean logger and compare the first 5 seconds
   around the event with the OEM captures listed above.
5. Record the result in this file and update `BRIDGE_RULES.md` if the rule
   changes.

Related open work: TODO 1 (cold power-up test, fault value 4) and TODO 2
(config set 0x62, heartbeat identity, command flag bit) in `BRIDGE_RULES.md`.
