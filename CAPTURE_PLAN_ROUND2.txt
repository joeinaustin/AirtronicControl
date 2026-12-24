# Capture plan round 2 - OEM questions after round 1

Date: 2026-12-24. Adapter: DSD SH-C30G with diCAN, same setup as round 1.
Use the same 500 kbit heater bus. Never transmit. One controller at a time.
Put files in `EsparWebController/captures/shc30g/`.

These tests answer the questions left open by the five round 1 captures.
Do them with the EasyStart Pro only (bridge off or disconnected).
Keep tests short. Write the time of each button press in the file note.

## Check before each capture

- Bit rate 500000, Silent/Listen only if offered, no filter.
- Record 2 s before the action and 10-20 s after, unless the table says more.
- Check no gap over 0.5 s during the action, except real quiet periods.
  Add a note when a quiet period is expected.

## Tests

1. `r2-oem-powerup-1`, `r2-oem-powerup-2`
   - Power off heater and OEM controller for 10 s.
   - Connect OEM, then apply power to both together.
   - Record 30 s.
   - Purpose: repeat the round 1 power-up result. Confirm 0x62 = `...01 F1`,
     0x63 = `32 01 01`, init order, 060D start bytes, and the 2 s delay.
   - Between the two runs change one EasyStart Pro setting (for example
     F/C units, heat level, fan setting, sensor/zone). Write down what
     changed. Purpose: see what 0x62 or 0x63 tracks.

2. `r2-oem-idle-timeout`
   - Power up heater and OEM together. Do NOT touch the screen.
   - Record 150 s.
   - Purpose: see the exact idle cycle: first TX window, quiet gap,
     second short TX window, then final silence. The round 1 file 1324
     woke again 20.5 s later without a button press. Find out if that is
     normal or needs a tap.

3. `r2-oem-idle-tap`
   - Continue after final silence (wait 30 s). Start recording, then tap
     the screen once.
   - Record 20 s.
   - Purpose: confirm wake without the 18-message set, and see which
     frames come first (60D burst, 054 `08 00` or `00 00`, 065 burst).
   - Do it twice if easy: once after a short sleep and once after 2 min.

4. `r2-oem-heat-off`
   - OEM awake, heater plain idle. Start HEAT at 75 F.
   - Record 30 s (start through heating).
   - Then start a new capture, press OFF, record 30 s through cooldown.
   - Purpose: confirm HEAT flags `09 05`, OFF flags `08 00`, and the
     cooldown state `03 08`. Note how long the controller keeps sending
     054 after OFF.

5. `r2-oem-setpoint`
   - Heater heating at 75 F for at least 30 s. Start recording.
   - Change setpoint to 85 F. Record 45 s.
   - Purpose: confirm if the OEM sends OFF first, how long it waits, and
     the new HEAT flags and setpoint word. Our bridge waits 30 s and sends
     OFF during the setpoint settle time.

6. `r2-oem-fan-off`
   - OEM awake, heater idle. Start fan-only. Run about 30 s.
   - Start a new capture, press OFF, record 120 s.
   - Destination question: in round 1 file 1327, 054 changed to `08 00`
     but the heater stayed in state 0x21 for 75 s. Confirm this happens
     when you press OFF, and how long it lasts with a fresh capture.

7. `r2-oem-heater-boot`
   - Heater power only (OEM controller disconnected or off). Start
     recording, then apply heater power. Record 20 s.
   - Then, without stopping recording (or as a second file
     `r2-oem-plug-awake`), connect the OEM controller. Record 15 s.
   - Purpose: confirm the 625-only flood (about 5.6 s) and the response
     when the OEM starts.

8. `r2-oem-awake-plug`
   - Heater already awake and sending frames (OEM disconnected just
     before? If not possible, skip this test).
   - Start recording, connect OEM, wait, then press HEAT.
   - Record 20 s.
   - Purpose: confirm an already-initialised OEM sends no 18-message set
     and still heats normally.

## After these OEM tests

The bridge live capture set from `CAPTURE_PLAN.md` still applies after
flash, with these changes:
- Add `bridge-idle-sleep` (30 s idle after GO LIVE) to compare with
  `r2-oem-idle-timeout`.
- Add `bridge-heat-start` (start HEAT at 75 F, 30 s) to compare with
  `r2-oem-heat-off` / `r2-oem-setpoint`.
- Record one capture across a bridge power cycle or STOP LIVE to check
  the init set and heartbeat start bytes.
- In every bridge capture, check 0x54 flags, 0x62/0x63 bytes, heartbeat
  identity, and 0x65 first burst time.

If you want to flash and test the bridge first, tests 1, 2, 3, 4 and 6 are
the most useful OEM reference. Tests 5, 7 and 8 can wait.
