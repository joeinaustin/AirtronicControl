# Serial notes — AirtronicControl / Kilo-bridge-2ndtry

> Older Kilo-era notes (COM18). For current Buffy-bridge (ESP32-S3 on COM5), see `Buffy-bridge/SERIAL_TESTING.md` and `Buffy-bridge/SERIAL_BUS_TEST_PLAN.md`. Latest code includes Rule 21 (LIVE heater failure -> Firefly heat OFF), the fixed 500k heat tests, and unlimited `listen500`; S3 build `1b719dc` flashed to COM5 2026-12-25 (the working tree also has unflashed review fixes 2-5), C3 not flashed, not hardware-tested yet).

## Port & baud
- Board: ESP32 (CH340 USB), port **COM18**, baud **115200**, 8N1, no flow control.
- Arduino IDE board: ESP32 Dev Module / "NodeMCU-32S" style; upload speed 115200.

## Serial tools on this machine
- `verify_serial.ps1` — passive logger, prints everything to stdout. **No command sending, no reset.** Works when nothing else holds COM18.
- `serial_monitor.ps1` — same passive logger (copy). Run via background_process so it survives the tool call; it does capture real output (RX overflow warnings seen).
- **Why one-shot runs returned `RESP: []`:** those scripts opened the port but never sent a command and never waited long enough, and/or DTR/RTS were left in a state that cut the ESP32. A passive logger alone will not produce output until the ESP32 is reset or a command arrives.

## Reliable procedure (in order)
1. **Close every serial monitor / serial script** before flashing. Open COM18 → flash fails with `Access to the port 'COM18' is denied.`
2. **Flash**: Arduino IDE (or platformio) with COM18 closed in any other tool. Upload `Kilo-bridge-2ndtry.ino`, speed 115200.
3. **Open serial AFTER flash**, 115200. ESP32 auto-resets on open if DTR/RTS toggle is enabled (Arduino IDE does this). If you use a custom script, toggle DTR/RTS to force the reset.
4. Send `DEBUG ON` first (DEBUG is off by default). Then:
   - `STATUS` — frame counts, `roomF`, 500k state, last RX age.
   - `FRAMES 250K` / `FRAMES 500K` — bus frame counters.
   - `GO LIVE` / `PAUSE` — RX pipeline.
   - `HELLO` — echo/comms check.
   - `MCP TEST` — MCP2515 self test.
5. Expected healthy lines: `[MCP FILTER] Acceptance filter set for Firefly extended IDs (DGN 0x1FFxx)` at boot.
   - Bad: `WARN: MCP2515 RX overflow (flags=0x40); frames were lost.` (RX0OVR) repeated.
   - `roomF` should be a real number and change over time; if it is 0/stale the `0x1FFE0` frames are not reaching telemetry.

## Gotchas
- Never have COM18 open in two tools at once (Arduino monitor + PowerShell + my scripts). Pick one.
- `Access to the port 'COM18' is denied.` = another process holds the port. Stop it first.
- ESP32 auto-reset on serial open only works with DTR/RTS toggling; a plain open without reset shows nothing until you send a command or press EN/RST.
- If output is empty: wait 5–10 s (boot banner can be slow), then send a newline/command.

## My limitation
My serial automation has been unreliable (empty captures, port-denied when a monitor was open). The trustworthy path is: flash with monitors closed, then read with ONE tool. Prefer the Arduino IDE Serial Monitor or `background_process` running `serial_monitor.ps1` (this one has actually captured output).