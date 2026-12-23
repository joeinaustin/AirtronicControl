# Computer transfer — Buffy-Bridge (AirtronicControl)

**Purpose:** Move the Buffy-Bridge work between computers using **GitHub only**.
If it is not on `main`, it does not exist on the other machine.

- Repository: `https://github.com/joeinaustin/AirtronicControl`
- Branch: `main`
- Last updated: 2026-12-23
- Active sketch for this work: `Buffy-bridge/Buffy-bridge.ino`
  (copy of `Kilo-bridge-2ndtry/`, which was left untouched).
- Board: ESP32-S3 SuperMini, USB CDC on boot, 115200 baud.

> **IMPORTANT — GitHub-only transfer.** Transfer **ALL** project directories with
> `git push` / `git pull`. Do **not** copy via USB, email, chat, or any
> out-of-band method. If it is not on GitHub, treat it as nonexistent.

> **NOTE (2026-12-23):** The Buffy-Bridge edits below are in this chat's working
> tree only. They were **not committed or pushed** (the user did not ask to
> commit). Before switching computers, review `git status`, then commit and push
> `Buffy-bridge/` and `COMPUTER_TRANSFER_BUFFY.md`.

## 1. First time on a new computer

Prerequisites: Git for Windows, VS Code, Arduino IDE with the ESP32 Arduino
core, and the `autowp/autowp-mcp2515@1.3.1` library.

```powershell
git clone https://github.com/joeinaustin/AirtronicControl.git
```

Open the cloned `AirtronicControl` folder in VS Code. If it already exists,
inspect it first and do not overwrite it.

## 2. Updating from GitHub (every session)

One computer at a time. Before editing on a PC:

```powershell
git status --short --branch
git fetch origin
git switch main
git pull --ff-only origin main
```

Before switching away: commit and push everything:

```powershell
git add -A
git commit -m "Describe the completed work"
git push origin main
```

Use **Joe <0415joeinaustin@austinlakes.com>** as the commit author identity if
Git complains about a missing user. Never store credentials in the repo.

## 3. What Buffy-Bridge changed (v6)

Buffy-Bridge is a copy of `Kilo-bridge-2ndtry/` (which already contained the
v4 acceptance-filter fixes). The marker was bumped so you can prove the new
build is running:

- Boot banner and `KILOVER` (serial) and `/api/action?cmd=kilover` (web) now
  print:
  `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`

### Root cause of all earlier filter failures (v6)

The MCP2515 datasheet (DS20001801K, section 10.3) is explicit: **in Listen-Only
mode the chip receives every valid and invalid message regardless of filters
and masks.** Every older sketch wrote filters and then ended with
`setListenOnlyMode()`. The filters were stored correctly but never used. That
is why `listen250kf` showed foreign IDs such as `0x18FF968E`.

Fix: the 250k MCP2515 now runs in **NORMAL mode**. Filters only work there.
The bridge sends no data frames on the 250k bus in normal mode; it only
acknowledges frames. TX on 250k happens only in the explicit loopback test.

### Other real bugs fixed in v6

1. **Wrong DGN list.** Real `firefly250k...asc` capture contains DGNs
   `0x1FFE2` THERMOSTAT_STATUS_1, `0x1FF9C` THERMOSTAT_AMBIENT_STATUS and
   `0x1FEF9` THERMOSTAT_COMMAND_1. It does not contain `0x1FFE0`, `0x1FFF9`
   or `0x1FFE3`. The filter now covers 6 DGNs:
   `1FFE2, 1FF9C, 1FEF9, 1FFE0, 1FFE3, 1FFF9` with mask `0x03FFFF00`
   (18 DGN bits only; priority and SA ignored).
2. **Wrong decode.** Old code read ambient from `0x1FFE0` and setpoint from
   `0x1FFE2` only when `data[0]==0`. Real frames are:
   - `0x1FFE2` status: `data[1]&0x0F` = opMode (2=HEAT), `data[3..4]` = heat
     setpoint (e.g. `84 24` = 66 F).
   - `0x1FF9C` ambient: `data[1..2]` = ambient temp (e.g. `BB 22` = ~41 F;
     second sensor `45 18` is invalid and rejected).
   - `0x1FEF9` command: diagnostic only (no mode/setpoint).
   Legacy `0x1FFE0` ambient decode is kept as fallback.
3. **Wrong heater setpoint scaling.** `0x54` HEAT setpoint word must be
   Celsius x10 (80 F -> 267), as in `heater_control_core.h`. v5 sent
   `(C+50)*10` (767). Fixed with `fahrenheitToHeaterSetpointRaw()`.
4. **Room temp source.** `0x54` HEAT and `0x65` burst now carry the Firefly
   ambient word in the room bytes (`0x65` sends `roomLo, roomHi, burst`).
5. **LIVE bridge ignored the Firefly.** v5 sent `queueCommandGroup(true, 0)`
   every second, so setpoint was 0 and HEAT never followed the Firefly.
   v6 follows Firefly mode: HEAT only when thermostat is fresh, opMode=HEAT,
   no cooling, ambient fresh, setpoint present and settled 30 s; OFF for 12 s
   before every OFF->HEAT edge; rate limits kept. HEAT tests still work when
   not LIVE.
6. **Safety stop in LIVE.** The 90 s "heater did not report HEATING" stop is
   now only for manual HEAT tests, not for LIVE (Firefly may be OFF).
7. **Mode checks on start.** `listen250k` and `listen250kf` are blocked while
   LIVE; each always re-inits the chip with the right config.
8. **Filter readback.** Init now prints `[MCP FILTER] PASS` or `FAIL` plus
   `[MCP MODE] NORMAL ...`. Both masks and all 6 filters are read back in
   Configuration mode.
9. **Bus error counter + safety page.** New counter `MCP Bus Errors (EFLG)`
   counts each new non-overflow MCP2515 error-flag episode (EWARN, RXWAR,
   TXWAR, RXEP, TXEP, TXBO). It appears on `/test-250k` and `/bridge` with a
   small clickable `!` flag that opens `/mcp-safety`. That page explains
   Normal vs Listen-Only mode, ACK behavior, error frames, the counters, and
   what to check if errors rise. Serial prints `WARN: MCP2515 bus error
   flags=...` when a new error episode starts.
10. **Test blocking and clearing.** LIVE now blocks `mcp_test` and
    `mcp_loopback` too (in addition to OFF/HEAT/listen tests). GO LIVE clears
    simulated cooling, listen state, and any running MCP test. Test OFF clears
    simulated cooling and cancels a running MCP test. `checkErrorFlags()` runs
    only when the MCP2515 is active, so idle chips do not add false counts.

### Bugs found and fixed in `Buffy-bridge/Buffy-bridge.ino`

1. **Listen 250k buttons did nothing (main bug).**
   `listen250k` and `listen250kf` set `g_mcpListening = true`, but `loop()`
   only called `pollFireflyMcp2515()` when `g_liveMode` was true. So in passive
   mode no MCP2515 frame was ever read, `rx250` stayed 0, and `roomF` stayed
   `-1.0`. Fix: poll when `g_liveMode || g_mcpListening`.
2. **Unfiltered listen did not clear an old filter.**
   Switching from filtered listen to unfiltered listen skipped re-init, so the
   acceptance filter stayed active. Fix: `listen250k` now always re-inits the
   MCP2515 (reset clears masks/filters to accept-all).
3. **Unbounded RX drain loop.**
   `pollFireflyMcp2515()` drained with no cap, so a busy 250k bus could starve
   the web server and the rest of `loop()`. Fix: cap at 32 frames per pass
   (still far faster than the bus).

### Filter register math (checked against capture)

- Mask `0x03FFFF00`, filter IDs `DGN << 8`. Real IDs `0x19FFE29A`,
  `0x19FF9C9A`, `0x19FEF99F`, `0x19FFE098` match. Foreign `0x18FF968E` does not.
- Readback expected bytes: mask `E3 FF FF 00` (SIDL bits 4:2 read 0), filter
  for `1FFE2` = `E3 FF E2 00`, for `1FF9C` = `E3 FF 9C 00`.
- `autowp` `setFilterMask()` / `setFilter()` enter Configuration mode and
  write the registers; `mcpInitOn()` calls `setConfigMode()` first and reads
  back before switching to normal mode.

### NOT verified yet (no hardware or ESP32 toolchain in this environment)

- The sketch has **not** been compiled or flashed here. No ESP32 toolchain is
  installed in this environment.
- The filter blocking and live decode must be confirmed on the device.

## 4. Flash and verify on the device (Arduino IDE)

1. Close every serial monitor / serial script first (an open COM port blocks
   flashing: `Access to the port 'COMx' is denied`).
2. Open `Buffy-bridge/Buffy-bridge.ino` in Arduino IDE.
3. Board **ESP32S3 Dev Module**, **USB CDC On Boot: Enabled**, USB Mode
   Hardware CDC and JTAG, upload speed 115200.
4. Flash, then open **one** serial monitor at 115200.
5. Confirm the build marker (boot banner, or type `KILOVER`):
   `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`
6. Test the 250k listen path on `/test-250k` (or serial):
   - `listen250kf` then wait: `[MCP FILTER] DGNS ... PASS`, `[MCP MODE] NORMAL`
     and `[LISTEN250KF] id=... dgn=...` lines should appear ONLY for Firefly
     DGNs (`1FFE2`, `1FF9C`, `1FEF9`, `1FFE0`, `1FFE3`, `1FFF9`).
   - If `[MCP FILTER] ... FAIL` or `[MCP INIT] ... filter config FAILED`
     appears, copy the `MASK/RXF byte got/expected` lines.
   - `STATUS` should show `rx250` rising, `roomF` a real changing number
     (about 41 F on the bench capture), and no foreign `last250kId` such as
     `0x18FF968E`.
   - `listen250k` should show all bus IDs (`[LISTEN250K]`), to compare; it
     should print `[MCP FILTER] ACCEPT-ALL masks=0 PASS`.
7. If a foreign ID still passes `listen250kf`, copy the exact serial output
   (including the `[MCP FILTER] ...` readback and CANSTAT/CANCTRL values) into
   this file.

## 5. Serial commands (same as Kilo-Bridge)

`DEBUG ON/OFF`, `STATUS`, `FRAMES 250K`, `GO LIVE`, `PAUSE/STOP`, `MCP TEST`,
`mcp_loopback`, `HELLO`, `HEAT`, `OFF`, `test_off`, `test_heat`, `hb500`,
`wake500`, `temp-only-bridge`, `listen250k`, `listen250kf`, `KILOVER`.

Debug mode defaults ON and persists in NVS (`PREFS_KEY_DEBUG`).

## 6. Gotchas

- Never have the same COM port open in two tools at once.
- `Access to the port is denied` = another process holds the port; stop it.
- Open serial AFTER flashing; ESP32 auto-resets on port open (DTR/RTS).
- Firefly frames are extended IDs. `listen250kf` uses hardware filtering; the
  firmware assumes an 8 MHz MCP2515 crystal (`MCP_8MHZ`).
- MCP2515 normal mode ACKs Firefly frames but sends no data frames. Do not
  use listen-only mode for the filtered path; filters are ignored there.
- Commit and push before switching computers; pull before continuing.

## 7. Quick checklist on a new PC

1. `git clone` / `git pull --ff-only origin main`.
2. Read this file and `SKETCH_CONVENTIONS.md`.
3. Open `Buffy-bridge/Buffy-bridge.ino` in Arduino IDE (keep the folder name).
4. Close serial tools, flash, open one serial tool at 115200.
5. Confirm `KILOVER v6 ...`, then run `listen250kf` and `STATUS`.
6. Record results (good or bad) in this file.

## 8. Confirmed UI notes (latest, 2026-12-23)

- Settings page: Debug ON/OFF stacked vertically, saved to NVS, default ON,
  `Cache-Control: no-store`.
- Bridge page: GO LIVE button is below Home/Back.
- 500k page: Test OFF at the top. Listen 250k moved to the 250k page.
- 250k page: two buttons, `listen250kf` (filtered) and `listen250k`
  (accept-all).
- Tests clear the prior blocking state. LIVE blocks tests. GO LIVE stops tests.
