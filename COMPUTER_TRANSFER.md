# Computer transfer — AirtronicControl

**Purpose:** Move this project and its work between computers using **GitHub only**.
If it is not on `main`, it does not exist on the other machine.

- Repository: `https://github.com/joeinaustin/AirtronicControl`
- Branch: `main`
- Last updated: 2026-12-23

## Current status (2026-12-23)

Active sketch: `Kilo-bridge-2ndtry/Kilo-bridge-2ndtry.ino` (ESP32-S3 SuperMini, COM18 @ 115200).

- **v4 build confirmed on device via `KILOVER v4 library-API-filter+both-masks+all-6-filters+last250kId`.**
- **Filter was NOT blocking foreign frames** (last250kId showed non-Firefly ID `0x18FF968E`; RX overflow still flooding; `roomF=-1.0`). Root cause: three bugs, all fixed in commit `bfdf5b7`:
  1. `mcpProbeComms()` wrote `0x00` to `RXF0SIDH` (register `0x00` = filter 0 SIDH high byte), clobbering filter 0 → removed the write.
  2. `mcpInitOn()` → `reset()` clears all filter/mask registers; `serviceMcpTest()` never re-applied `setMcpAcceptanceFilter()` → now re-applies after each successful init.
  3. `mcpRecoveryStep()` set filter before `mcpProbeComms()`, so probe clobbered it → now calls probe first, then filter.
- **Live-mode gating:** MCP2515 init/probe/filter only runs at boot when saved NVS state was `LIVE`, or when operator clicks GO LIVE/sends `golive`. Otherwise bridge is silent (zero RX polling, zero TX).
- **New 250k listen buttons + serial commands:** `listen250kf` (filtered, exact Firefly IDs) and `listen250k` (unfiltered accept-all). Both print per-frame debug output with `DEBUG ON`. Every button/test clears prior blocking state; LIVE blocks all tests until stopped.

Sketch not yet re-flashed after commit `bfdf5b7` — user flashes externally in Arduino IDE.

> **CRITICAL — GitHub-only transfer.** Transfer **ALL** project directories with
> `git push` / `git pull`. Do **not** copy via USB, email, chat, or any
> out-of-band method. Every changed `.ino`, `.cpp`, `.h`, `.md`, `.ps1`, sketch,
> test, wiring guide, and anything created in any chat/session must be committed
> and pushed before switching computers, and pulled before working. If it is
> not on GitHub, treat it as nonexistent.

---

## 1. First time on a new computer

Prerequisites: Git for Windows, VS Code, and the ESP32 Arduino core (or
PlatformIO). Sign in to GitHub through VS Code / Git Credential Manager when
prompted. Never paste tokens or passwords into a chat or the repo.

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

If the working tree is not clean, commit or stash first; do not discard local
work. If `git pull` refuses, stop and resolve the reason rather than forcing.

Before switching away: commit and push everything:

```powershell
git add -A
git commit -m "Describe the completed work"
git push origin main
```

Use **Joe <0415joeinaustin@austinlakes.com>** as the commit author identity if
Git complains about a missing user. That is attribution only; authenticate
GitHub pushes through Git Credential Manager / VS Code. Never store credentials
in the repo.

## 3. Layout rules (why folders matter)

- Each `.ino` lives in **its own folder named after the file**: `X/X.ino`.
  No nesting inside sketch folders.
- `AmbientOnly/AmbientOnly.ino` is a top-level sibling of
  `Kilo-bridge-2ndtry/Kilo-bridge-2ndtry.ino`.
- `Kilo-bridge-2ndtry/` is the active bridge; see its `README.md` and
  `BUILD_ESP32S3.md`.

See `SKETCH_CONVENTIONS.md`.

## 4. Build and flash on another PC

The device is an **ESP32-S3** (not classic ESP32), USB CDC on boot.

### Arduino IDE (recommended for the user)
1. Close every serial monitor/serial script first — an open COM port blocks
   flashing with `Access to the port 'COMx' is denied.`
2. Select board **ESP32S3** (e.g. "ESP32 S3 Dev Module"), correct USB CDC mode,
   upload speed 115200.
3. Flash the sketch, then open the serial monitor **after** flashing.

Build/flash via `arduino-cli` is possible but was rejected by the user for this
workflow; the user flashes externally in the Arduino IDE.

### Flash and verify serial
- Board COM port varies per PC — find it in Device Manager, do not assume COM18.
- Baud **115200**, 8N1, no flow control.
- ESP32 auto-resets when the serial port opens (DTR/RTS toggle). If using a
  custom script, force the reset by toggling DTR/RTS.

## 5. Serial tools and procedure

Tools live in the main directory:

| File | Use |
| --- | --- |
| `serial_monitor.ps1` | passive 115200 logger (no reset/commands) |
| `serial_capture.ps1` | resets via DTR/RTS, sends commands, prints output |
| `check_marker.ps1` | sends one command, filters out FOREIGN spam, prints the rest |
| `verify_serial.ps1` | passive verification helper |
| `read_serial.ps1` | passive read |

Reliable sequence:

1. Close all serial tools/monitors before flash; keep the port free.
2. Flash in Arduino IDE.
3. Open one serial tool at 115200 (or Serial Monitor) after flash.
4. Send `DEBUG ON` first (DEBUG is off by default), then:
   - `STATUS` — frame counts, `roomF`, 500k state, last RX age
   - `FRAMES 250K` / `FRAMES 500K`
   - `GO LIVE` / `PAUSE`
   - `HELLO`, `HEAT`, `OFF`, `MCP TEST`
   - `KILOVER` — prints the build marker
5. Healthy: `[MCP FILTER] ... OK` at boot and `STATUS` showing a real,
   changing `roomF`. Bad: repeated `WARN: MCP2515 RX overflow (flags=0x40)`.

See `SERIAL_NOTES.md` for the full notes and gotchas.

## 6. Build markers and why they have not been working

Each build prints a marker so the running firmware can be identified:

- `KILOVER` → `KILOVER v4 library-API-filter+both-masks+all-6-filters+last250kId`
  (`Kilo-bridge-2ndtry.ino`, command handler ~line 1683)
- Boot readback: `[MCP FILTER] f0=... m0=... OK`
- `AmbientOnly` banner: `AmbientOnly v2 (library-API exact ambient filter)`

**Known problem: the markers have NOT been observed on the device.** Despite
flashing the latest code every time, serial capture shows the OLD build
behavior — continuous `FOREIGN(!filter?)` frames and no `KILOVER`/FILTER readback
response. This means either the flash did not land on the running firmware, the
serial command is not reaching the parser, or the marker output is buried in the
FOREIGN spam. Do not assume the marker proves the build until you see it.

### Root cause found (2026-12-22) + fix applied in this checkout

Two silent-failure paths, both now patched in `Kilo-bridge-2ndtry/Kilo-bridge-2ndtry.ino`:

1. **Serial debug gate:** `g_debugMode` defaults to `false` (the comment says "ON
   by default" — the code disagreed) and every serial command except `DEBUG`/
   `HELP` is rejected unless `DEBUG ON` was sent in the current session. `KILOVER`
   therefore never reached its handler. `kilover` is now allowed through that gate
   (it is read-only, no side effects). Note `g_debugMode` is RAM-only and resets on
   reboot, so re-send `DEBUG ON` after any reset before other commands.
2. **Web/API silent no-op:** `/api/action` returned a bare `OK`, and command output
   only went to USB serial when the source was serial. A web-issued `KILOVER` looked
   like a no-op. `/api/action?cmd=kilover` now returns the marker string directly.

Not verified: no ESP32 toolchain/board in this environment, so this has NOT been
compiled or hardware-tested. Flash and re-run the on-device check (one serial tool,
`DEBUG ON` then `KILOVER`, or web `/api/action?cmd=kilover`) before trusting it.

### How markers are marked / checked
1. Source markers: file header comment and the `KILOVER` handler in
   `Kilo-bridge-2ndtry.ino` (and the banner in `AmbientOnly.ino`).
2. On-device check: open one serial tool at 115200, send `KILOVER`, and look for
   the exact `KILOVER v4 ...` line. Also boot and look for `[MCP FILTER] ... OK`.
3. `check_marker.ps1` sends one command and prints only non-FOREIGN lines, so
   the FOREIGN spam does not hide the marker.

### Verified serial behavior so far
- Old build (accept-all filters) prints repeated `FOREIGN(!filter?)` lines.
- Current device serial capture (COM18, 115200) shows `FOREIGN(!filter?)`
  spam and **no** `KILOVER v4` line — consistent with the old build or with the
  marker not being emitted/captured.
- A passive logger alone produces nothing until the ESP32 resets or a command
  arrives; always reset/toggle DTR-RTS or send a command.

## 7. Gotchas

- Never have the same COM port open in two tools at once.
- `Access to the port is denied` = another process holds it; stop it first.
- `arduino-cli` on PATH may false-flag busy because the Arduino IDE language
  server is running; that does not mean the port is busy.
- If serial output is empty: wait 5–10 s, then send a newline/command or force
  reset.
- No compile/flash via `arduino-cli` in this workflow (user rejected it).
- Commit and push before switching computers; pull before continuing.

## 8. Quick checklist on a new PC

1. `git clone` (or `git pull --ff-only origin main`).
2. Read this doc, `SKETCH_CONVENTIONS.md`, and `SERIAL_NOTES.md`.
3. Create local secrets/secrets.h only if a project requires them (never commit).
4. Close serial tools, flash the correct sketch in Arduino IDE.
5. Open one serial tool at 115200, `DEBUG ON`, `KILOVER`, `STATUS`.
6. Confirm the marker/roomF before trusting the build; record any failure here.

## 9. Verifying your code is actually running (serial marker method)

### Problem
Build markers (`KILOVER`) were never observed on the device, so it was unclear whether the flashed firmware was actually the latest code. Compiling alone does not prove the marker works at runtime.

### Root cause (found 2026-12-22)
1. **Serial debug gate:** `g_debugMode` defaults to `false` (the comment said "ON by default" — the code disagreed). Every serial command except `DEBUG`/`HELP` is rejected unless `DEBUG ON` was sent in the current session, so `KILOVER` never reached its handler. (`Kilo-bridge-2ndtry.ino:281`, `:1363`)
2. **Web/API silent no-op:** `/api/action` returned a bare `OK`, and command output only went to USB serial when the source was serial, so a web-issued `KILOVER` produced no visible result. (`:1793-1794`, `:1348-1356`)

### Fix applied (in `Kilo-bridge-2ndtry/Kilo-bridge-2ndtry.ino`)
- Allow `kilover` through the serial debug gate (read-only, no side effects).
- `/api/action?cmd=kilover` now returns the marker string instead of a bare `OK`.

### Verification method (demonstrated on ESP32-C3, COM3, 115200)
1. Flash the sketch.
2. Open one serial tool at 115200 (avoid resetting the board — set DTR/RTS off).
3. Send `KILOVER` (or `VERSION` on the test sketch) + newline.
4. Confirm the response contains the expected marker string.
5. Also available via HTTP: `GET /version` (or `/api/action?cmd=kilover`) returns the marker.

A test sketch `VersionTest/VersionTest.ino` was created to prove the method end-to-end (boot banner + serial command + HTTP endpoint). Verified on ESP32-C3 (chip revision v0.4, MAC 38:44:be:43:f0:50): boot printed `VERTEST-2026-12-22-A` and the `VERSION` command returned the same string.

### Key lesson
Compile success is not runtime proof. To verify firmware identity, issue a known command over serial and confirm the expected response string. Debug-gated commands must either be allowed through the gate or preceded by `DEBUG ON` in the same session (debug state is RAM-only and resets on reboot).

## 2026-12-23 Update
- Filter fix: mask changed from 0x1FFFFFFF (exact) to 0x1FFFFF00 (accept any SA); IDs changed to DGN<<8 (0x1FFE0000, 0x1FFE2000, 0x1FF9C000, 0x1FFF9000, 0x1FFE3000). Fixes rejection of real Firefly frames with nonzero source address.
- CDC on boot: enabled via CDCOnBoot=cdc so Serial maps to USB CDC (COM3).
- MCP2515 internal loopback test added to bridge (serial: mcp_loopback, web: /api/action?cmd=mcp_loopback). PASS verified.
- Web UI: handleAction now dispatches commands via processBridgeCmd. Added missing DOM elements. Null-guarded getElementById. MCP test and loopback buttons on 250k page.
- Settings page: Debug ON/OFF buttons, persisted via NVS (PREFS_KEY_DEBUG), defaults ON. Buttons stacked vertically. Cache-Control: no-store on all pages.
- Bridge page: Go Live button below Home/Back.
- 500k page: Test OFF button at top; Listen 250k moved to 250k page.
- Debug mode persists across power loss via NVS.
- Standalone projects: MCP_Loopback_Test (500k normal mode, loopback PASS), SerialTest.
