# Clean capture plan — DSD SH-C30G (CANable mode)

Last updated: 2026-12-24.

Use the CANable/CANgaroo setup you already use with the SH-C30G. The adapter
ships with candleLight (gs_usb) firmware and is CANable compatible. No new
software is needed. diCAN is listed only as an optional backup.

Goal: record short, clean 500 kbit/s heater bus captures with the DSD TECH
SH-C30G so we can compare the OEM EasyStart Pro with the bridge, and answer
TODO 2 in `BRIDGE_RULES.md`.

The SH-C30G is a CANable-style USB-to-CAN adapter (gs_usb / candleLight
type). It can listen on the bus. It cannot give lab-grade sub-millisecond
time stamps on a Windows PC. This plan works within that limit: the captures
can prove frame order, frame bytes, frame counts, and 100 to 200 ms timing.
They cannot prove 0.5 ms spacing. For that we still need a scope or a logic
analyzer, or we accept the coarse check.

---

## 1. Setup (once)

1. Use your current CANable software (for example Cangaroo) and the SH-C30G
   firmware you already have. If you need another option, DSD TECH's free
   diCAN also supports the SH-C30G.
2. Wire the SH-C30G 4-pin terminal to the **500 kbit heater bus**, not the
   250 kbit Firefly bus:
   - CAN_H to CAN_H
   - CAN_L to CAN_L
   - isolated GND to bus ground
   - **Do not connect +5V.** The adapter is powered from USB.
3. Check termination. The heater bus needs two 120 ohm terminators total.
   The SH-C30G has a built-in 120 ohm switch (R120). With bus power off,
   measure across CAN_H and CAN_L:
   - about 60 ohm: bus already has two terminators. Turn R120 **off**.
   - about 120 ohm: only one terminator. Turn R120 **on**.
   Never connect to a bus without checking this.
4. Plug the SH-C30G straight into a USB port on the computer. Do not use an
   unpowered hub.
5. Turn off sleep, screen saver and automatic updates for the test. Close
   heavy programs. Keep the laptop on mains power.

Safety: the heater can start during tests. Keep the area safe and watch the
test. Never run the heater indoors without safe exhaust.

---

## 2. CANable / Cangaroo settings

1. Start your CANable software and select the SH-C30G candleLight interface
   (often shown as Candle0 or similar).
2. Set bit rate to **500000** (500 kbit/s).
3. Choose **Listen only** (or silent) mode if your version offers it.
4. If listen-only is not offered, you can still capture in normal mode, but
   understand one limit: the adapter may acknowledge frames on the bus. An
   extra acknowledgement does not change frame bytes or timing much on a bus
   that is already active. It does hide "no frame ACK" errors, and the bridge
   must not rely on that during the capture. Never send frames.
5. Turn off any periodic transmit list or transmit queue before recording.
6. Open the trace/frame view. A display filter does not change the recording,
   so leave it empty for the first captures.

Save each capture from your CANable software. A CSV with time, ID, length and
data is easiest, and the existing `EsparWebController/captures/oem/*.csv` files
use that format. A `.trc`, `.ctrace` or CANgaroo trace file is also fine.
Tell me the program and format, and I can parse it.

Optional backup: `EsparWebController/scripts/oem_capture.py` starts the adapter
in listen-only mode and writes a CSV. It needs Python and the `gs_usb`
package on the PC.

---

## 3. Capture rules

- Record **before** the action. Wait about 2 seconds, do the action, then
  record 5 to 20 seconds more. Stop.
- One event per file. Use the file names below.
- Capture at the **same tap point** (near the heater plug) for the OEM and the
  bridge, so wire delay is similar.
- Only one controller on the 500 kbit bus at a time. For OEM captures, power
  the bridge fully off or disconnect its MCP2515 from the 500 kbit bus. Do not
  rely on the bridge's "hold TX" state. For bridge captures, turn the
  EasyStart Pro off or disconnect it.
- After each file, export it from your CANable program in CSV, TRC or ctrace
  format. Put the files in the project folder under
  `EsparWebController/captures/shc30g/`.
- Write a short note for each file: date, heater state before, what button
  was pressed and when, room temperature, setpoint. A quick photo of the
  screen at the action time is enough.

---

## 4. Captures to make, in this order

### A. Bridge (new firmware, LIVE) — needed first

| File name | Before you record | Action during capture | Length |
|---|---|---|---|
| `bridge-golive` | Bridge powered, EasyStart Pro off, heater off/silent | Start recording, wait 2 s, press GO LIVE | 12 s |
| `bridge-idle` | LIVE running, Firefly says OFF, heater silent | No action, just idle traffic | 10 s |
| `bridge-wake` | LIVE running, Firefly says OFF, heater silent | Start recording, then set Firefly to HEAT | 25 s |
| `bridge-heat-off` | Heater heating from bridge at 85 F | Start recording, set Firefly to OFF | 15 s |
| `bridge-setpoint` | Heater at 80 F, bridge LIVE | Start recording, change setpoint to 85 F | 20 s |

Run `bridge-golive` first. It shows the new scheduler, the 4 init groups,
the heartbeat identity and the 0.62 settings message.

### B. OEM reference (EasyStart Pro only)

Use the same room, setpoint and heater state as in part A.

| File name | Before you record | Action during capture | Length |
|---|---|---|---|
| `oem-golive` | EasyStart Pro connected, bridge off/disconnected | Start recording at controller power-up | 12 s |
| `oem-idle` | Factory controller running, heater off/silent | No action | 10 s |
| `oem-wake` | Heater silent | Start recording, then press HEAT | 25 s |
| `oem-heat-off` | Heater heating at 85 F | Start recording, then press OFF | 15 s |
| `oem-setpoint` | Heater at 80 F | Start recording, then change to 85 F | 20 s |

### C. TODO 2 questions — OEM only first

Record these only after parts A and B if time allows. They answer the open
questions in `OEM_DIFFERENCES.md` section A.

| File name | Action | What to look for |
|---|---|---|
| `oem-0x62-powerup` | Capture from first power-up of EasyStart Pro for 15 s | Value of 0x62 (last two bytes) at start |
| `oem-0x62-change` | Change heat level, mode, fan, setpoint; note each action and time | When 0x62 changes, and to what |
| `oem-heartbeat-start` | Capture across power-up and first wake | Bytes after `0D 10`: 10/11 and 78/79 changes |
| `oem-flagbit` | Capture HEAT, OFF, fan and any mode changes | When 0x54 starts `09 05`/`08 00` vs `01 05`/`00 00` |

---

## 5. Check each capture before you stop testing

Open the exported CSV and check:

- The file has no time gap over 0.5 s while the action happened. A gap means
  the PC or USB paused; that stretch is not clean. Record that event again.
- Heartbeat `60D` appears about 10 times per second.
- `54` command groups appear about 5 times per second (each group has 054,
  055, 056, 057 in order).
- At GO LIVE or wake there should be 4 groups of 18 init frames, about
  150 ms apart. Check for 4 groups, not 3. A missing group may be a real
  logger gap.
- Status `65` appears as a burst of 4 frames 150 ms apart, about every 39 s.
- Heater frames `2C4` and `625` are present when expected.
- Note the time stamp decimal places. CANable software may give PC time or
  adapter time. Treat spacing smaller than about 2 ms as rough. Do not use
  it to judge the 0.5 ms frame gap.

If a file passes, keep it. If not, rename it `name-bad` and record again.
Do not edit CSV rows by hand.

---

## 6. What I will do with the files

Put the CSVs in `EsparWebController/captures/shc30g/` and tell me. I will:

1. Sort frames per capture, find gaps, and measure heartbeat, command group
   and burst intervals.
2. Compare bridge and OEM frame contents: 0x54 flags and room field, 0x65
   burst, init order, 0x62 and 0x63 values, heartbeat identity.
3. Update `OEM_DIFFERENCES.md` with what the new captures prove or disprove.
4. Answer what we can of TODO 2 in `BRIDGE_RULES.md`.
5. Say clearly what the SH-C30G timing cannot prove, so a scope test stays on
   the list if fine spacing matters.

---

## 7. Limits of this hardware (write these in the notes)

- The SH-C30G is a classic CAN adapter, 500 kbit/s only. It is right for this
  heater bus. It cannot listen to CAN FD.
- A Windows USB capture has host and driver delay. Small gaps between frames
  can be stretched or bunched. This is why the clean rule is short captures
  with no gap, and why averages over many frames are safer than single gaps.
- The adapter does not measure bus edges. A logic analyzer or scope on the
  CAN transceiver pins is still the only way to check the 0.55 ms and 0.85 ms
  targets in section B of `OEM_DIFFERENCES.md`.
- In listen-only the SH-C30G never sends and never acknowledges. Some
  CANable/candleLight versions do not enforce listen-only and still
  acknowledge frames. That is why the plan says: never use the transmit
  queue, and do not use the capture to judge missing-ACK errors.
