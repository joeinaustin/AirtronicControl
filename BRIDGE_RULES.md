# Bridge rules — plain English

This file explains what the bridge must do and why. It is written in simple
words on purpose. The codes (like `0x54`) are the CAN message names that the
heater and Firefly use. They are kept so the rules can be checked against the
code.

Last updated: 2026-12-24.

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
- The bridge only listens on the Firefly bus. It never sends data there.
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
  setpoint is in whole degrees Fahrenheit and is kept between 45 and 99 °F.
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
- For OFF, the number bytes are left as "don't care" (`0xFE`/`0xFF`).
- A short "I am here" heartbeat (`0x60D`) goes out every 100 ms.
- The command group repeats every 200 ms while the bridge is sending.
- Every 10 seconds the bridge sends a small status burst of three messages
  (`0x65`), 150 ms apart.
- At the start of a run the bridge sends a wake-up burst: 18 short
  configuration messages that wake the heater.
- The heater answers with a status message (`0x2C4`) and a heartbeat
  (`0x625`). The status says the heater state, a sub-state, and a fault code.

## Rule 5 — Wait 30 seconds after a setpoint change

When the user changes the setpoint on the Firefly, the bridge waits until the
new setpoint has been steady for 30 seconds. During that time it does not
start heat. It sends OFF instead. This lets the user finish pressing buttons
before the heater acts.

## Rule 6 — Always turn the heater off before a new setpoint

The heater must first get an OFF command before it gets a new HEAT command
with a different setpoint. The old controller waited at least 7 seconds after
the OFF message went out. The bridge notes use a 12 second wait. The bridge
sends OFF again and again during the whole wait, so OFF always comes at least
12 seconds before HEAT.

## Rule 7 — Cooling turns the heater off

If any Firefly zone is in COOL, the bridge sends OFF and does not allow heat.
The same happens when the test "simulated cooling" switch is on, or when an
external cooling message was seen in the last 15 seconds.

## Rule 8 — Do not change the heater too often

- At least 15 seconds between one change and the next.
- No more than 2 changes in any 60 seconds.
- An OFF caused by safety or by the user is never delayed by this limit.

A "change" means the heater going from OFF to HEAT.

## Rule 9 — Old or missing data turns the heat off

- Room temperature from the Firefly older than 20 seconds: heat goes off.
- Thermostat mode or setpoint older than 30 seconds: heat goes off.
- Heater status or heartbeat missing for 5 seconds: see Rule 18 (LIVE wait).

## Rule 10 — How the heater is started and woken

The first controller waited for the heater to be fully idle before it sent
HEAT. The factory recordings show the factory controller also sends HEAT while
the heater is still cooling down, after the OFF gap. The bridge keeps the
12 second wait and then sends HEAT. A heater fault always stops it.

## Rule 11 — Check that the heater really started heating (manual test)

In a manual HEAT test (`Test Live HEAT` or serial `HEAT`), the heater must
report "heating" within 90 seconds. If not, the bridge stops the test and
sends OFF.

This check is not used in LIVE mode. In LIVE the heater turns itself off when
the room reaches the setpoint, while the Firefly still says HEAT. A 90 second
check would stop a normal, working heater.

## Rule 12 — A heater fault means stop

If the heater reports fault state or a fault code, the bridge stops heating
and sends OFF. This applies in LIVE and in tests.

## Rule 13 — Stopping means OFF until the heater says it is idle

When stopping, the bridge keeps sending OFF and the heartbeat. It stops when
the heater reports that it is plain idle: state `0x03`, sub-state `0x00`,
fault `0x00`. The wait limit is 420 seconds (7 minutes). Then the bridge goes
quiet and resets the CAN hardware.

## Rule 14 — The test buttons

- **Test Live HEAT** / `test_heat`: sends HEAT and keeps sending until OFF or
  stop. Needs a fresh heater status, heater plain idle, and fresh room
  temperature.
- **Test OFF** / `test_off`: cancels running tests and sends an OFF probe.
- **Heat OFF** / `send_off`: sends the OFF command group.
- **Send heartbeat wakeup** / `wake500`: sends one heartbeat message.
- **Temp-Only Bridge**: sends the Firefly room temperature to the heater in a
  `0x54` message with "don't care" command bytes. It does not start heat.
- **HELLO**: sends the wake burst, heartbeat and OFF for 20 seconds.
- **MCP Test**: 15 second self-test of the Firefly CAN chip.
- **MCP Loopback**: internal self-test of the Firefly CAN chip, no bus traffic.
- **Listen 250k Filtered / Listen 250k**: listen-only on the Firefly bus. No
  sending.

## Rule 15 — Stop and cancel never send a message

Pressing Stop, Cancel or Stop All never sends a CAN message. Only buttons
labelled as sending may send. One exception: while live heat is running, Stop
All asks "send a stop frame too?" If the user says yes, the OFF group is sent.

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

## Rule 18 — GO LIVE waits and warns when a bus has a problem

When the user presses GO LIVE:

- All tests are disabled.
- The browser goes to the Bridge page. That page shows bridge status and any
  bus problems.
- If either bus has a problem (no Firefly frames for 5 seconds, or no heater
  status for 5 seconds), the bridge sends nothing. It shows the problem in a
  popup with two choices: **Keep waiting** or **STOP LIVE**.
- The bridge stays LIVE and keeps checking. When the problem clears, it starts
  bridging by itself.
- Only **STOP LIVE** ends LIVE.
- LIVE stays on across power cycles.

---

## What the code does now

Checked against the rules on 2026-12-24. Both ESP32-S3 and ESP32-C3 builds pass.
Nothing has been flashed since this check. It was checked by reading the code
and compiling, not by running it on a real Firefly and heater.

**Matches the rules:**

- Rules 1, 2, 3, 4, 5, 7, 8, 13, 14, 15, 16, 17, 18 are in the code.
- Rule 6: OFF repeats every 200 ms during the 12 second wait.
- Rule 9: old room or thermostat data turns heat off.
- Rule 12: heater fault stops and sends OFF.

**Fixed during this check:**

- Panel button message `1FEF9` no longer changes the cooling state. Before, it
  could wrongly clear a zone that was cooling.
- Stopping now waits for plain idle: state `0x03`, sub-state `0x00`, fault
  `0x00`. Before, a fault was ignored.
- The stop timeout message said 120 seconds. The real limit is 420 seconds
  (7 minutes). The message is fixed.
- `HEAT` and `test_heat` now require plain idle (sub-state `0x00`).
- LIVE gives the Firefly bus 5 seconds after GO LIVE for its first frames. It
  no longer shows a false 250k issue at the very start.

**Decisions to confirm:**

- Rule 9 vs Rule 18: when the heater is lost in LIVE, the bridge waits and
  sends nothing. It does not try to send OFF. This comes from the user's
  answer on 2026-12-24.
- Rule 10: GO LIVE sends the wake burst once, not again and again, because
  Rule 18 says send nothing while the 500k bus has a problem.

**Still to check on the real bus (after the user says flash):**

- Firefly decode on live traffic (mode, setpoint, room temperature, cooling).
- LIVE follow timing with a real heater.
- Wait-state popup and automatic resume.
- Heater that does acknowledge messages on the 500k bus.
- 7 minute stop timeout.
