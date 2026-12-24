# Round 1 capture analysis - DSD SH-C30G with diCAN (OEM only)

Date: 2026-12-24. Captures: `EsparWebController/captures/shc30g/*.csv`.
All files are diCAN exports, mode Silent, no filter, host time stamps.

These five captures were made with the heater and the EasyStart Pro only.
No bridge was connected.

**Status (2026-12-24, later):** changes 1 to 8 below are applied in code
(heartbeat identity + cold-start handshake, HEAT/OFF flags, config set
bytes/order, config set at GO LIVE only, OEM-like idle sleep, wake needs
fresh 0x2C4 status, status burst timing + room latch, quiet-bus 0x60D wake
burst for 87 ms by time). No fan-only code. The 065 flood is not copied.
Not flashed, not tested on the real bus.

## How to read the results

- diCAN uses PC time stamps. Time between normal frames is good:
  heartbeat 100 ms, command group 200 ms, heater alive 100 ms, heater
  status 220 ms, status bursts 150 ms, init groups 150 ms. Gaps between
  frames under 2 ms (inside a group or burst) are rough.
- All five files show a complete bus with no filter. Long gaps in the
  files are real quiet periods, not logger holes (the controller and
  heater both stop).
- Frame bytes and frame order above about 2 ms are reliable.

## File by file

### 1. `1259-500-pwrup-nocontroller.csv` - heater power-up, no controller

- Heater sends 0x625 only, back to back: 21,727 frames in 5.65 s.
  Data always `25 00 CE BA 0D 54 5C 06`.
- No 0x2C4 status frame at all while alone.
- After 5.65 s the heater is fully silent.
- This is the cold power-up state without a controller.

### 2. `1305plugOEMwaittimeout+30s.csv` - OEM plugged into quiet heater

- 60D starts with a fast burst of 328 frames in 96 ms, data
  `0D 10 78 AC 0A 20 70 00`.
- 054 OFF group at 11.104: `00 00 FE FF FE FF 00 00` (room not yet
  known), then `00 00 FE FF 99 02 00 00` at 11.423.
- 065 burst of 4 frames at 11.104, 150 ms apart, payload `97 02 01`.
- Heater wakes: 0x625 at 11.202, 0x2C4 state 02 at 11.203, state 03 at
  12.303. Wakes about 0.19 s after the first 054.
- Full 18-message config set starts at 12.963, about 1.95 s after the
  first controller frame: 4 groups, 150 ms apart.
  - Order seen: `062,063,066,06D,10A` then `05C,05D,05E,05F,060,061,
    064,067..06C`.
  - 0x62 = `12 00 00 00 00 00 01 F1`.
  - 0x63 = `32 01 01 00 00 00 00 00`.
  - 06D = `12 00 00 00 00 00 00 F0`; other bytes match the bridge.
- 60D payload changes during controller start:
  - `10 78` at 11.016 to 15.023 (4.0 s)
  - `11 78` at 15.023 to 21.133 (6.1 s)
  - `11 79` at 21.133 to 22.933 (1.8 s)
- 60D stops at 22.933. 054 continues to 28.423. All traffic stops at
  28.423. Heater silent after that.
- 60D resumes at 48.847 with a 328-frame burst, payload `10 79`.
  054 at 48.934, 065 burst `A0 02 03`. Heater replies at 49.032 with
  0x625 CE then CF and 0x2C4 state 02. Quiet gap 25.9 s.
- No 18-message set on this resume. All later 60D is `10 79`.
- 054 stays OFF `00 00 FE FF <room> 00 00` the whole file.
- 065 bursts: `97 02 01` at 11.1, `99 02 02` at 21.1, `A0 02 03` at
  48.9. Sequence is 1, 2, 3.

### 3. `1310startheat75f30m-waithot-manoff-wiatcool-tap.csv`

- Starts with a hot-plug 60D 328-frame burst, payload `10 79`, at 9.674.
  Already-initialised controller: no 18-message set here.
- 054 OFF `00 00 FE FF 9B 02` until 20.740.
- At 20.335: 60D 328-frame burst starts again; 0x625 CE/CF; 0x2C4 state
  02 at 20.521, back to 03 at 21.323.
- 054 HEAT at 20.740: `09 05 EF 00 9B 02` (0xEF = 239 = 75 F).
  2C4 state 08 at 20.962, state 09 at 21.622, substate 20 at 66.063.
- Room word in 054 updates only when the 065 bursts happen:
  9B 02 -> A3 02 at 50.34 -> A1 02 at 89.14 -> A3 02 at 127.94 ->
  A0 02 at 166.54 -> A1 02 at 205.34 -> A0 02 at 243.95.
- 065 bursts: 4 frames 150 ms apart, about every 38.2 to 38.5 s
  (bursts at 50.18, 89.11, 127.81, 166.49, 205.18, 243.85, 321.71,
  360.37, 562.22, 599.95). Sequence rolls 01, 02, 03. Room word in 065
  matches the 054 room word.
- 60D is not continuous in idle: after a 4 s window it stops, and stops
  completely during screen sleep (for example 322.6 to 360.3 = 37.7 s,
  364.3 to 562.1 = 197.8 s).
- Manual stop: 054 switches at 320.345 to `08 00 FE FF A0 02 00 00`.
  2C4 goes 01 20 at 320.389, then 03 08 (cooling) at 320.609. Cooldown
  to plain idle 03 00 at 360? (see body) and OFF keeps flags `08 00`
  for the rest of the capture (also after later wake at 360, 562, 599).
- Tap wake at 360.326: starts with 60D 328-frame burst, then normal
  100 ms heartbeat, 054 `08 00 ...`, 065 burst, and heater wakes
  (0x625 25 10 CF once at 360.423, 2C4 back to idle). No 18-message set.
- Tap wake at 562.130 and 599.861: same pattern. 060D runs 4 s only
  after each wake; 054/0x625/0x2C4 continue about 9.2 s, then all stop.
- 0x625 is every 100 ms, usually `25 00 CF BA 0D 54 5C 06`.
  0x2C4 is every 220 ms.

### 4. `1324s-PWRstart-wOEM-waitScreenTimeout.csv` - power-up with OEM

- Both powered together. First frame 0x625 at 77.159 (`25 00 CE...`),
  054 at 77.195 `00 00 FE FF FE FF`, 0x2C4 state 02 at 77.161,
  state 03 at 78.260.
- 60D starts at 77.185 with NO 328 burst: `10 78` for 4.0 s, `11 78`
  for 6.1 s, `11 79` at 87.307 for 1.8 s.
- 065 first burst at 77.266 (0.08 s after start): `AF 02 01`.
- Full 18-message set starts at 79.145 (~1.96 s after first frame):
  4 groups 150 ms apart, same bytes as file 2:
  0x62 = `12 00 00 00 00 00 01 F1`, 0x63 = `32 01 01 ...`.
- 60D stops at 89.106. 054 continues to 94.396, then complete silence
  for 20.56 s.
- At 114.960: 60D 328-frame burst `10 79`, 054 OFF, 065 `B6 02 02`;
  heater wakes at 115.146 (CE/CF, 2C4 state 02 then 03). No 18-set.
  All traffic stops at 124.169.
- No heater fault bytes (fault byte 0x00) in any 2C4 frame.

### 5. `1327start39min-fanonly-runfewmin-manualstop-waitTrafficStop.csv`

- Hot-plug 60D 328-frame burst at 9.598 (`10 79`). No 18-message set.
- 054 OFF `00 00 FE FF AF 02` until 17.404.
- 054 FAN ONLY `09 02 FE FF AF 02` from 17.404.
  2C4 state 21 00 (fan) at 17.705, room word falls from C3 02 to 6F 02
  during the fan run.
- 054 switches to OFF `08 00 FE FF BD 02` at 240.608 (manual stop).
  Heater 2C4 stays 21 00 for about 75 s, then 03 00 at 315.814.
  At 317.569 60D resumes with a 328 burst; 065 sends a fast flood of 313
  copies `C0 02 02` in 0.09 s (unusual); heater wakes again (2C4 02->03).
- 60D windows: on 9.6-13.6 (4 s), off 3.5 s, on 17.1-255.4 (while fan
  runs and 15 s after stop), off 23.9 s, short resume 279.3, off 37.3 s,
  resume 317.6-321.6 (4 s).
- 065 bursts are 4 frames 150 ms apart about every 37.8-38.9 s while
  awake, sequence rolling 1..3. Room word is in 054/065; 2C4 room/temp
  bytes differ here (heater sensor, not the panel room value).

## What this means for the bridge code

See the "Changes from round 1 captures" list in `OEM_DIFFERENCES.md`,
section A. Main points:

1. Heartbeat identity is OEM: `0D 10 79 AC 0A 20 70 00`, with the
   cold-start handshake after GO LIVE into a silent heater. (Applied)
2. HEAT flags are `09 05`, OFF after a run `08 00`, idle OFF `00 00`.
   (Applied)
3. Config set uses 062 `...01 F1`, 063 `32 01 01`, 01 order. (Applied)
4. Config set is sent about 2 s after GO LIVE, not on wake. (Applied)
5. Heater wakes from 060D + 054 OFF in about 0.2 s; no config set needed.
   (Wake path applied; 60 s issue timer kept.)
6. OEM controller stops all 500k TX when idle/screen-off. (Applied: bridge
   sleeps after 10 s idle, resumes on HEAT; no heater-lost issue in sleep.)
7. Heater alone at power-up sends 625-only flood for 5.6 s, then silence.
   (Applied: wake answer and cold-start check need a fresh 0x2C4 status.)
8. 0x65 first burst 0.1 s, period 38.5 s, room word latched at burst.
   (Applied.)
9. Quiet-bus wake burst: 0x60D flat out for 87 ms (OEM 327 frames), only
   after a quiet bus, time based not count based. (Applied.) The 313-frame
   065 flood is not copied (appears once, in 1327).
10. Fan-only (`09 02`) is left out on purpose.

Open points for a round 2 OEM capture plan are in
`CAPTURE_PLAN_ROUND2.md` / `CAPTURE_PLAN_ROUND2.txt`.
