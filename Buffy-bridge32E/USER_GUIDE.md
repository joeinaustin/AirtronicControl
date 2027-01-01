# Buffy Bridge — User Guide

Updated: 2026-12-31

This guide is for the person using the bridge. It explains the web pages and
the main controls. It does not cover building or wiring the board.

## What the bridge does

Buffy Bridge sits between two CAN buses:

- The **heater bus** connects to the Espar heater.
- The **Firefly bus** connects to the Firefly thermostat and room sensor.

In **LIVE** mode, the bridge reads the Firefly settings and sends the matching
heat commands to the heater. It also sends the room temperature to the heater
so the heater can control the cabin temperature.

The bridge also has test pages. Tests send commands by hand. Tests are not
LIVE mode.

## Safety first

- The bridge is not a safety device. Keep the heater area clear and keep a
  working carbon monoxide alarm.
- Do not block the heater air inlet or outlet.
- Use **GO LIVE** only when the heater is installed correctly and the area is
  safe for automatic heat.
- **Only one controller may be on the heater bus.** Turn off or disconnect the
  factory EasyStart Pro before GO LIVE. Two controllers can cause a heater
  fault.
- LIVE mode is saved. After a power cut or board reset, the bridge can go back
  to LIVE by itself. Press **STOP LIVE BRIDGE** before you work on the heater.
- If the heater runs when it should not, use **FORCE HEATER OFF** on the
  Bridge page. If it still runs, use the heater power or fuse. The bridge
  cannot prove the heater is off if the wiring or heater is faulty.

## Connect to the bridge

1. Turn on the bridge board.
2. On your phone or laptop, join the bridge Wi-Fi network. The default name is
   `EsparFireflyBridge`. Ask the installer for the Wi-Fi password.
3. Open a browser and go to **http://192.168.4.1/**.
4. No internet connection is needed.

If the page does not open, check that you are joined to the bridge network,
not your home Wi-Fi. You can change the Wi-Fi network name and the Wi-Fi
password on the Settings page. The password is saved on the bridge and is not
shown there after saving.

## The pages at a glance

| Page | What it is for |
|---|---|
| **Home** (`/`) | Status overview and links to every page |
| **Bridge** (`/bridge`) | Heater and Firefly status, bus details, **GO LIVE**, **STOP LIVE BRIDGE**, and **FORCE HEATER OFF** |
| **250k Test** (`/test-250k`) | Tests for the Firefly bus only. These tests do not send commands to the Firefly. |
| **500k Test** (`/test-500k`) | Tests for the heater bus, including manual heat tests |
| **MCP Safety** (`/mcp-safety`) | Details about the Firefly CAN chip and what to check if errors rise |
| **Settings** (`/settings`) | Wi-Fi network name and password, BLE pair code, Debug log ON/OFF, and Notify LED flash rate |
| **API** (`/api`) | Read-only page that shows 12 V battery voltage, DS18B20 temperature, Firefly ambient, Firefly setpoint, and five Lithionics DC values, with links to `/api/battery`, `/api/temperature`, and `/api/dc` |

## Read-only battery voltage API

Open `http://192.168.4.1/api` in the web app. The page shows the 12 V battery
voltage, the DS18B20 sensor temperature, the Firefly room temperature, the
Firefly setpoint, and five Lithionics DC values. It updates every 2 seconds.
The 12 V battery voltage comes from the 250k RV-C bus (DGN `1FFFD`,
DC_SOURCE_STATUS_1, bytes 2-3, value x 0.05 V) and is the 12 V chassis battery
reading. It is not used by the bridge logic. The `/api/temperature` path gives
the temperature values as JSON. The `/api/dc` path gives the house battery,
SOC, BMS charger, charger output, and inverter DC values as JSON, with source
address, raw frame, meaning, decode formula, confidence, and caveats.

To get only the value, request the JSON path:

`GET http://192.168.4.1/api/battery`

Example response: `{"ok":true,"batteryVoltage":12.60,"unit":"V","raw":252,"scale":0.05,"dgn":"1FFFD","sourceAddress":"AF","sourcePriority":120,"ageMs":340,"updates":12,"readOnly":true}`

If no battery frame has arrived yet, `ok` is `false` and `batteryVoltage` is
`null`.

## Setpoint range

The real OEM EasyStart Pro controller range is **41–100 °F**. The Firefly panel
range is **50–90 °F**, so a normal Firefly setpoint is inside the heater range.

The bridge does not clamp setpoints.

- A Firefly setpoint outside 41–100 °F is rejected and logged. The bridge keeps
  the last valid setpoint. If there is no valid setpoint yet, it ignores the bad
  value and does not start heat.
- A test setpoint outside 41–100 °F is rejected by serial commands with no
  heater message sent.
- On the 500k test page, the Setpoint box and the Fake ambient box both allow
  41–100 °F (the OEM controller range). If you type a value outside the range,
  the box resets to the minimum or maximum. A **Temperature adjusted** popup
  shows the old value and the new value.
- A serial test setpoint or fake ambient outside 41–100 °F is rejected with a
  plain message and no heater frame.
- The ▲/▼ buttons next to the two temperature boxes change the value by 1 °F.
  The buttons stay inside the same limits.

## Using LIVE mode

### Start LIVE

1. Check that the heater area is safe.
2. Check that the factory EasyStart Pro is off or disconnected.
3. Press **GO LIVE** on Home, Bridge, or a test page. The bridge opens the
   Bridge page and starts LIVE.

In LIVE mode, the bridge follows the Firefly:

- Firefly **HEAT** turns heater heat on.
- Firefly **OFF** turns heater heat off.
- Firefly **COOL** turns heater heat off at once.
- The bridge sends the Firefly room temperature to the heater.

### Delays you may notice

These delays are normal. They protect the heater and stop fast changes.

- **Setpoint change:** the bridge waits **30 seconds** before using the new
  setpoint. If heat is on, it turns heat off, sends OFF for **12 seconds**, then
  starts heat with the new setpoint.
- **Firefly OFF:** the bridge waits **15 seconds** before accepting OFF. If the
  Firefly goes back to HEAT inside 15 seconds, nothing changes.
- **Changes are limited:** at least **15 seconds** between heat starts, and at
  most **2 heat starts in 60 seconds**.
- **Cooling:** heat turns off at once. Cooling is not delayed.
- **Weak or missing Firefly data:** the bridge keeps the last room value for up
  to 60 seconds, then turns heat off. It keeps the last mode and setpoint for up
  to 2 minutes, then turns heat off.
- **Idle sleep:** when Firefly is OFF and the heater is idle, the bridge stops
  sending on the heater bus after 10 seconds. It wakes when the Firefly asks
  for heat again.

### If the heater will not start in LIVE

When Firefly asks for HEAT, the bridge watches the heater start.

- It waits up to **4 minutes** for the heater to report heating. This allows
  several start tries.
- A heater fault must last **15 seconds** before it counts.
- After the heater has been heating, normal setpoint idle is not a fault. A
  15 second fault or 4 minutes with no heater status ends the heat request.

If the request fails, the bridge:

1. Stops sending HEAT and sends OFF.
2. Turns the Firefly heat request off, like a Firefly panel button press.
3. Logs the error.
4. Stays in LIVE mode.
5. Waits **30 seconds** before it accepts a new Firefly HEAT request.

The new request after 30 seconds gets a full new 4 minute start window.

### Stop LIVE

Press **STOP LIVE BRIDGE**. If the heater may be running, a popup gives three
choices:

- **Cancel:** keep LIVE running. No frame is sent.
- **Stop silently (NO OFF):** stop all bridge sending at once. No OFF is sent.
  The heater may keep running. Use this only when sending OFF is not safe.
- **Stop + send OFF:** stop LIVE and send OFF until the heater reports idle, or
  7 minutes pass. This is the normal safe choice.

## Testing the heater (500k test page)

The 500k test page is for manual tests. Tests are disabled while LIVE. Stop
LIVE first.

While a test runs, other test buttons are disabled. **Stop all tests** stays
enabled. For a heat test, **Stop all tests** sends OFF until the heater reports
idle.

### Temperature boxes

- **Setpoint °F:** setpoint for the heat tests. Range 41–100 °F.
- **Fake ambient °F:** simulated room temperature for tests. Range 41–100 °F (the OEM controller range).
- Use ▲/▼ to change either value by 1 °F.
- If you type an out-of-range value, it resets to the nearest limit and a
  popup explains the change.

### Heat tests

There are three heat tests. They use the same safe start pattern:

1. Listen on the heater bus for 2 seconds.
2. If the bus is silent, send a short wake burst.
3. Send the same start rhythm as the factory OEM controller.
4. Keep sending heat and room temperature until you stop the test.

| Button | Setpoint | Room temperature used |
|---|---|---|
| **Test Live HEAT** | Setpoint box | Fake ambient box when started from the web page. Serial `TEST_HEAT` with no fake ambient uses live Firefly ambient. |
| **OEM start heat** | Setpoint box | Same as Test Live HEAT. On the web page these two buttons do the same test. |
| **OEM heat with FF ambient** | Setpoint box | Always live Firefly ambient. It ignores the Fake ambient box. |

Notes for all heat tests:

- **Test Live HEAT** and **OEM start heat** always use the Fake ambient box from
  the web page, even if a Firefly is connected.
- **OEM heat with FF ambient** needs a fresh Firefly room temperature. If none
  is available, it fails after the 2 second listen and sends no heater frames.
- A heat test stops with OFF if the heater reports a fault.
- A test that uses Firefly ambient stops if Firefly room data is lost for
  15 seconds.
- A test stops if the heater does not report heating within 90 seconds.
- A test starts sending 15 seconds of wake grace after the 2 second listen.
  This does not apply while the bridge is only listening.
- **Test Live HEAT** and **OEM start heat** are the same on the bus. They only
  have different names and result messages.

### Other 500k controls

- **Listen 500k only:** watch the heater bus and send nothing. It has no time
  limit. Press **Stop all tests** to end it. The result shows how long it ran
  and how many frames it heard.
  It reports how many heater status, heartbeat, and other frames it heard. Use
  **Stop all tests** to end it early.
- **Heat OFF:** sends one OFF command group to the heater. This is a command,
  not the full stop control. To stop a running heat test, use **Stop all
  tests** so the bridge keeps sending OFF until the heater is idle.
- **Send heartbeat wakeup:** sends one wake heartbeat frame. No OFF and no heat.
- **Send wake burst:** sends a short burst to wake a silent heater. No OFF and
  no heat. It checks for a heater reply and reports PASS or FAIL.
- **Temp-Only Bridge:** sends the Firefly room temperature to the heater in one
  message with no heat command. It fails if Firefly room data is stale.

### Test results

The **Last Test Result** box shows a plain PASS or FAIL sentence for every
test. The same result goes to serial when Debug is ON.

## Testing the Firefly (250k test page)

These tests listen only. They do not send commands to the Firefly.

- **Run MCP Test:** 15 second self-test of the Firefly CAN chip.
- **MCP Loopback:** internal chip test. No bus traffic.
- **Listen 250k Filtered (Firefly IDs only):** listen only to the Firefly
  message IDs.
- **Listen 250k (MCP2515 - RX Only):** listen to all traffic on the Firefly
  bus. Use this to check for any bus traffic.

**Stop all tests** ends a 250k test with no frame sent.

## Stopping heat and emergency controls

- **Stop all tests:** stops the running test. For a heat test, it sends OFF and
  heartbeat until the heater reports idle, or 7 minutes pass. For a non-heat
  test, it stops with no frame.
- **STOP LIVE BRIDGE:** stops LIVE mode. See the three choices above.
- **FORCE HEATER OFF:** emergency button on the Bridge page. It is always
  available, even during LIVE or a test. It sends OFF and heartbeat every
  200 ms until the heater reports idle, or 7 minutes pass. If LIVE is on, a
  popup lets you stop LIVE first or keep LIVE on while Force OFF runs. New heat
  starts are delayed 30 seconds after Force OFF.

If an OFF shutdown or FORCE OFF is already running, **Stop all tests** keeps
that shutdown running.

## Popups and messages

- **Test in progress:** lists the running test. Wait, or use **Stop all tests**.
- **No frame ACK:** a test frame was sent, but no device on the heater bus
  acknowledged it. The frame is still sent. Check heater power and the heater
  bus wiring.
- **Test stopped - warning:** a heat test stopped for a safety reason, such as
  lost Firefly room data. Read the sentence and check the heater.
- **Temperature adjusted:** a test temperature was outside its range. The box
  was reset to the limit.
- **GO LIVE during heat test:** asks whether to cancel or stop the heat test
  and then start LIVE. The second choice stops the test with OFF, then starts
  LIVE by itself.
- **LIVE PENDING – TEST STOP:** the bridge is stopping a heat test first. LIVE
  starts when the heater is idle. STOP LIVE, STOP ALL, Test OFF, or Force OFF
  cancels the pending LIVE.
- **500k issue / 250k issue:** the bridge shows the problem on the Bridge page.
  LIVE keeps checking and resumes when the problem clears. Press **Keep
  waiting** to hide a popup while the issue stays on the page.

## Notify LED

The ESP32-DevKit-32E board can drive a red LED on GPIO 33 (`D33`). The
firmware pin name is `notify_pin`. Wire it like this:

- GPIO 33 (`D33`) -> 330 Ω resistor -> LED long leg (anode).
- LED short leg (cathode, flat side) -> GND.
- Pin HIGH turns the LED on. Use the same GND as the board. Do not use 5 V.

The resistor is 330 Ω (4-band colors: orange-orange-brown-gold).

### Normal states (no error blink)

| LED | Meaning |
|---|---|
| **On solid** | LIVE is running and healthy. |
| **Short flash every 10 s** | Bridge is idle, passive, waiting, or closed after a heater fault lockout. |

### Error blink codes

When an error is logged, the LED blinks a code. Set the flash rate on the
Settings page in **Notify LED flash rate (seconds per blink)**. The default is
**0.5 s** for one blink (0.25 s on, 0.25 s off). The range is 0.1 to 5.0 s.
The setting is saved in the board. After the full count the LED waits 2 times
the flash rate (1 s at the default), then repeats.

If more than one error is current (logged since the last reset), the LED
flashes each code in the order the errors first happened, oldest first. It
waits 6 times the flash rate between codes (3 s at the default, which is
3 times the normal gap). The full sequence keeps repeating until you clear the
error log (`ERRLOG_CLEAR`) or the board resets. One exception: the RX overflow
code (12 blinks) stops after 5 minutes with no new RX overflow. The error log
entry stays. A new overflow starts the blinks again.

| Blinks | Meaning |
|---|---|
| 1 | Setpoint out of range (41–100 °F) |
| 2 | Other error |
| 3 | Heater fault, or heater failed to start in LIVE |
| 4 | 250k Firefly frames lost |
| 5 | 500k heater bus issue |
| 6 | Heat test stopped: Firefly room temperature lost |
| 7 | 250k bus silent / no frames |
| 8 | Room temperature timed out; heat off |
| 9 | Firefly mode/setpoint timed out; heat off |
| 10 | MCP2515 (250k chip) init failed |
| 11 | MCP2515 bus error flags seen |
| 12 | MCP2515 receive overflow (frames lost) |
| 13 | ESP32 500k CAN (TWAI) init failed |
| 14 | ESP32 500k CAN (TWAI) reset failed |
| 15 | ESP32 Wi-Fi access point failed |
| 16 | ESP32 free memory low (under 20 kB) |
| 17 | ESP32 abnormal reset (brownout, panic, or watchdog) |

These log entries do not blink: `250k filter-off test`, `250k frames but no
Firefly`, `250k Firefly frames back`, `Room ambient old, last value`, and
`Firefly heat set OFF (heater fail)`.

## Troubleshooting

**I cannot open the web page.**
Check that your device is joined to the bridge Wi-Fi network. The default
address is `http://192.168.4.1/`. No internet is needed.

**GO LIVE does nothing, or heat does not start.**
Check heater power, the heater bus wiring, and that the factory EasyStart Pro
is off or disconnected. Check that the Firefly is sending fresh data. In LIVE,
the bridge waits up to 4 minutes for the heater to report heating.

**The heater does not start in a test.**
The test needs either a fake ambient value or fresh Firefly ambient. Check the
setpoint is 41–100 °F. See the Last Test Result sentence for the reason. A
silent heater gets a wake burst first.

**A heat test stopped by itself.**
Read the warning sentence. Common causes are a heater fault, lost Firefly room
data, or no heating report within 90 seconds. The bridge sends OFF until the
heater is idle.

**The Firefly panel and bridge show different setpoints.**
The bridge rejects a Firefly setpoint outside 41–100 °F. The panel still shows
its own value. The bridge keeps the last valid value and logs the error.

**A No frame ACK popup appears.**
The heater did not acknowledge a test frame. Check heater power, the heater
bus wires, and the bus terminator. The test frame was still sent.

**The bridge says LIVE after a power cut.**
LIVE is saved. Open the page and press **STOP LIVE BRIDGE** before working on
the heater.

**The notify LED shows a blink code.**
Count the blinks and use the table in "Notify LED". Read the error log with
serial `ERRLOG` to see the full message. Clear the log only after you fix the
cause.

## Installer and advanced notes

- Detailed rules are in `BRIDGE_RULES.md`.
- Build, wiring, and board notes are in `README.md`, `WIRING_ESP32_32E.md`,
  and `BUILD_ESP32_32E.md`. Reference pictures are `esp32-s32e.png`,
  `TXS0108E.png`, and `MCP2515.png` in this folder.
- Serial commands and the guided bus test plan are in `SERIAL_TESTING.md` and
  `SERIAL_BUS_TEST_PLAN.md`. Dual-core, shared-file, battery, DS18B20, and TX
  serial tests are listed in `SERIAL_TESTING.md`; `TESTLIST` prints them on
  serial. Send `DS18B20` to read the temperature sensor on `D27`. It only
  prints on serial; the bridge does not use the reading yet.
- This guide describes the firmware as of 2026-12-31. The 32E build was
  flashed to COM9 on 2026-12-31 (boot 34). The 500k TWAI wiring is
  `D26 -> CTX` (TX = GPIO 26) and `D25 <- CRX` (RX = GPIO 25). The 32E board
  now runs CAN work on core 1 at priority 10 and the app/web work on core 0.
  MCP2515 SPI starts at 1 MHz, MCP2515 250k RX is read first, and TWAI TX does
  not block the CAN loop. This fixed the rare LED 12 (RX overflow) and LED 8
  (room temperature timeout) errors during heat. A heat run on 2026-12-31
  passed with `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, and
  `roomFresh=1`. Full notes: `CORE_FIX_2026-12-31_RX_OVERFLOW.md`. Web page
  layout checks are still pending. See `BUILD_ESP32_32E.md`,
  `WIRING_ESP32_32E.md`, and `DUAL_CORE_AND_BATTERY_VOLTAGE.md`.
- The van has a 12 V chassis battery and a 53 V house battery, plus solar. The
  bridge reads only the 12 V chassis battery for now. Tracking both batteries
  and solar will come later.
- Wireless switch on `D35` (added to firmware 2026-12-31, compiled only, not
  flashed yet): use an external 10 kΩ pull-up from `D35` to `3V3`, and connect
  the switch from `D35` to `GND`. Switch open (`D35` HIGH) turns BLE and Wi-Fi
  ON. Switch closed (`D35` LOW) turns both OFF. Logic reversed 2027-01-01. The firmware reads it at boot
  and every 5 seconds. See `WIRING_ESP32_32E.md` section 2e.

## BLE and phone app

The bridge has a BLE link (Bluetooth Low Energy) for the Android app. It works
while the `D35` switch is ON. The BLE pair code is 6 digits, default `222333`.
You can change it on the Settings page. The Wi-Fi network name, Wi-Fi password,
and BLE pair code are all saved on the bridge. Changing the Wi-Fi name or
password disconnects web clients; reconnect with the new values. Changing the
BLE pair code clears the old phone pairing, so pair again.

With the app you can read the live values and turn the Wi-Fi access point OFF
or ON while BLE stays on. BLE cannot start the heater or change the bridge.
When the `D35` switch is OFF, BLE and Wi-Fi are both off and `wifi on` is
refused until the switch is ON again. See `BUILD_ESP32_32E.md` for the BLE
service details.
