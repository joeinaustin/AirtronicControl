# Buffy-Bridge

ESP32-S3 SuperMini + MCP2515 (250k Firefly, normal mode RX-only with hardware
filters) + TWAI (500k heater, normal mode via SN65HVD230) bridge controller.

`Buffy-bridge/` is a copy of `Kilo-bridge-2ndtry/`. `Kilo-bridge-2ndtry/` was
left untouched.

## Sketch layout

- Arduino IDE needs the sketch folder and `.ino` to share one name:
  `Buffy-bridge/Buffy-bridge.ino`.
- HTML pages are embedded in the `.ino`; `mockups/` holds static previews
  (ignored by Arduino IDE).
- Do not nest one sketch folder inside another (see `SKETCH_CONVENTIONS.md`).

## Build

- Board: **ESP32S3 Dev Module** (USB CDC On Boot **Enabled**, USB Mode
  Hardware CDC and JTAG, Flash 4MB, PSRAM QSPI PSRAM).
- Library: `autowp/autowp-mcp2515@1.3.1`.
- Upload speed 115200; close every serial monitor before flashing.
- Build marker (boot banner, serial `KILOVER`, web `/api/action?cmd=kilover`):
  `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`

Compiled for ESP32-C3 and ESP32-S3 on 2026-12-23. Flashed and serial-tested on
ESP32-C3 (COM3, bench, no CAN traffic): filter config PASS, NORMAL mode,
mcp_loopback PASS. Live CAN test on ESP32-S3 is still pending.

## Architecture

| Bus | Controller | Mode | Pins | Purpose |
|-----|-----------|------|------|---------|
| 250k | MCP2515 (SPI) | Normal (RX-only, ACKs; filters active) | CS=10, INT=1, SCK=4, MISO=5, MOSI=6 | Firefly extended frames (ambient, mode, setpoint, cooling) |
| 500k | TWAI (internal) | Normal | TX=7, RX=3 via SN65HVD230 | Heater standard frames (0x2C4 status, 0x625 alive, 0x54/0x60D TX) |

## Web Pages

- `/` — Home: status grid + nav to all sub-pages
- `/bridge` — Bridge UI: heater status, firefly status, telemetry, commissioning steps, recent frames; GO LIVE / STOP LIVE only
- `/test-250k` — 250k Firefly test (listen-only, no TX)
- `/test-500k` — 500k heater test: heartbeat, OFF probe, test heat, **temp-only-bridge**, listen 250k
- `/mcp-safety` — MCP2515 bus safety page: Normal vs Listen-Only mode, ACK
  behavior, error frames, counters, and what to check if errors rise
- `/settings` — AP SSID/password (saved to NVS); Debug ON/OFF stacked
  vertically, saved to NVS, default ON, `Cache-Control: no-store`
- `/debug` — Serial debug placeholder

## Serial Commands

`HELLO`, `HEAT`, `OFF`, `STOP`, `STATUS`, `FRAMES 250K`, `GO LIVE`, `PAUSE`,
`DEBUG ON/OFF`, `hb500`, `wake500`, `test_off`, `test_heat`, `temp-only-bridge`,
`listen250k`, `listen250kf`, `mcp_test`, `mcp_loopback`, `next`, `prev`, `clear`,
`reset`, `help`, `KILOVER`

Debug mode defaults **ON** and is saved in NVS (`PREFS_KEY_DEBUG`).

## temp-only-bridge

Forwards 250k Firefly ambient temp (from MCP2515) to 500k heater room bytes in
a 0x54 frame via TWAI. Does **not** start heat. Blocked if ambient is stale.

## 250k Listen Buttons (test-250k page + serial)

| UI button | Serial command | Behavior |
|-----------|----------------|----------|
| Listen 250k Filtered (Firefly IDs Only) | `listen250kf` | Full MCP2515 re-init in NORMAL mode, applies both masks and all 6 filters (DGNs `1FFE2/1FF9C/1FEF9/1FFE0/1FFE3/1FFF9`, mask `0x03FFFF00`), verifies registers by readback, then listens. Prints `[MCP FILTER] ... PASS` and `[MCP MODE] NORMAL`. Foreign frames are dropped by hardware. With `DEBUG ON` each frame prints `[LISTEN250KF] id=... dgn=... sa=... dlc=...`. |
| Listen 250k (MCP2515 - RX Only) | `listen250k` | Full re-init in NORMAL mode with accept-all masks=0 and RXF1 extended, prints `[MCP FILTER] ACCEPT-ALL masks=0 PASS`, then listens. Every frame prints `[LISTEN250K] id=... dgn=... sa=... dlc=...` with `DEBUG ON`. |

The bridge stays silent at boot (no MCP2515 polling, no TX) unless the saved NVS
state was `LIVE`, or the operator sends `listen250k`, `listen250kf`, or
`GO LIVE`. `PAUSE`/`STOP` clears listening state.

When the bridge is LIVE, tests are blocked until the bridge is stopped.

## Why the filters never worked (v6 root cause)

The MCP2515 datasheet (DS20001801K, section 10.3): **in Listen-Only mode the
chip receives all valid and invalid messages regardless of filters and masks.**
Every earlier sketch configured the filters and then called
`setListenOnlyMode()`. The filters were in the registers but had no effect.

Fix in v6: the 250k MCP2515 runs in **NORMAL mode** (filters active). It only
ACKs Firefly frames and sends no data frames there; TX happens only in the
explicit loopback test. Filters can be changed only in Configuration mode, so
`setMcpFilterConfig()` enters Config mode, writes both masks and all 6 filters,
reads every register back, then `setNormalMode()` verifies CANSTAT opmode 0x00.

### What v6 fixed (on top of v5)

1. **Listen-Only bypass:** replaced with Normal mode for every RX path (`setup`,
   `GO LIVE`, `listen250kf`, `listen250k`, `mcp_test`, recovery, probe).
2. **Real DGN set:** capture has `1FFE2` status, `1FF9C` ambient, `1FEF9`
   command. Filter list: `1FFE2, 1FF9C, 1FEF9, 1FFE0, 1FFE3, 1FFF9`, mask
   `0x03FFFF00`. Legacy `1FFE0` ambient decode kept as fallback.
3. **Correct decode:** `1FFE2` `data[1]&0x0F` = mode (2=HEAT), `data[3..4]` =
   heat setpoint; `1FF9C` `data[1..2]` = ambient (invalid sensor rejected);
   `1FEF9` diagnostic only. Sets `g_fireflyDesiredMode`.
4. **Heater setpoint scaling:** `0x54` HEAT setpoint = Celsius x10
   (80 F -> 267), via `fahrenheitToHeaterSetpointRaw()`.
5. **Room bytes:** `0x54` HEAT and `0x65` burst carry Firefly ambient
   (`0x65` = `roomLo, roomHi, burst`).
6. **LIVE follows Firefly:** HEAT only when thermostat fresh, opMode=HEAT, no
   cooling, ambient fresh, setpoint present and settled 30 s. OFF dwell 12 s
   before HEAT, rate limits from `canMakeControlChange()`. Manual HEAT test
   path unchanged (still uses `g_heatTestRunning`).
7. **Safety:** 90 s "no HEATING" stop applies to manual HEAT tests only, not
   LIVE. `listen250k`/`listen250kf` are blocked while LIVE.
8. **Loopback test:** uses extended ID `0x19FFE098` (passes the DGN filter) and
   restores Normal mode.

## Filter history (Kilo v4/v5)

- v4 fixed `mcpProbeComms()` clobbering register 0x00 and filter re-apply after
  init/recovery, but still used wrong IDs (`0x1FFE0000`... instead of
  `0x01FFE000`...) and still ended in Listen-Only mode.
- v5 fixed the listen polling condition (`g_liveMode || g_mcpListening`),
  accept-all reset, and capped the RX drain at 32 frames per pass.
- v6 fixes the mode (Normal), the real DGN list, the decode, and the heater
  payload scaling.

Register math check (real capture IDs): `0x19FFE29A`, `0x19FF9C9A`,
`0x19FEF99F`, `0x19FFE098` match; foreign `0x18FF968E` is rejected.
Expected readback: mask `1F E3 FF 00` (mask SIDL compared with `& 0xE3`),
filter `1FFE2` = `0F EB E2 00`, filter `1FF9C` = `0F EB 9C 00`.
The firmware prints `[MCP FILTER] ... PASS` or `FAIL` after reading every byte.

## MCP2515 bus errors (error frames)

Normal mode can send an ACK for each good frame and an error frame if it sees a
bad frame. The ACK does not make the real target miss a frame. An error frame
destroys the frame on the bus and the sender retries. Listen-Only mode sends no
ACK and no error frames, but it ignores the filters.

The sketch counts each new non-overflow MCP2515 error-flag episode in
`g_mcpErrEvents` (`MCP Bus Errors (EFLG)`), shown on `/test-250k` and `/bridge`
with a small clickable `!` flag that opens `/mcp-safety`. Hover the counter to
see the last raw EFLG byte. RX overflows are counted separately.

## RX overflow handling

- `pollFireflyMcp2515()` drains the MCP2515 RX buffers in a loop (capped at 32
  frames per pass).
- `checkErrorFlags()` runs every loop and clears the overflow flags.
- `receiveFireflyFrames()` is called again after `server.handleClient()`.

## TXS0108E bring-up (250k MCP2515)

- MCP2515 is on the 250k Firefly bus, listen-only; TWAI/SN65HVD230 is on the
  500k heater bus, normal mode.
- Tie TXS0108E OE high to VCCA/3.3V and measure >=2.1V with the MCP2515
  powered. OE low/floating = all channels Hi-Z. OE is referenced to VCCA, never
  5V.
- The bridge starts at 100kHz MCP SPI and auto-probes 500k/1M/10M if 100k
  fails. Open `/test-250k`; expect `Comms: rw@100000`.
- Remove any external MISO divider; the TXS already shifts 5V -> 3.3V. Keep
  wires short.
- If `/test-250k` shows `zero@...` or `CANSTAT=0x00`, the MCP2515 is in
  normal/reset or writes are not accepted. Check RESET/5V/CS/MOSI-MISO
  order/TXS channels.
- If the test PASSes but `250kRX` stays 0 while the Firefly is transmitting,
  verify the Firefly bus/frames and the MCP2515 crystal (the firmware assumes
  `MCP_8MHZ`); a 16MHz crystal would make the 250k setting actually 500k.
- If `/test-250k` shows `none` at all speeds, check 5V at MCP2515 VCC and TXS
  VCCB, 3.3V at VCCA, common GND, OE, CS idle high, RESET, and the SPI pins.

## Current verification status (2026-12-23)

- Earlier bring-up (2026-12-20): B5/A5 (INT) verified; MCP2515 SPI reads
  returned `0xFF`. See `mcp2515_txs0108e_test/MCP2515_TXS0108E_BasicTest/`.
- Kilo v4/v5 filter fixes were never confirmed on the device.
- Buffy v6 changes: compiled for C3 and S3. On ESP32-C3 (COM3) the sketch was
  flashed and serial-tested: `KILOVER v6 ...` marker, `listen250kf` printed
  `[MCP FILTER] DGNS ... PASS` and `[MCP MODE] NORMAL`, `listen250k` printed
  `ACCEPT-ALL masks=0 PASS`, and `mcp_loopback` PASS. Live CAN traffic, real
  DGN decode, and LIVE follow behavior are not tested yet; test them on the
  ESP32-S3 with the live bus.

## Git

Repository: `https://github.com/joeinaustin/AirtronicControl`. Buffy-Bridge
v6 is committed on branch `buffy-v6` (merged to `main` later if the user wants).
The build notes in `BUILD_ESP32S3.md` name the S3; the sketch also builds and
runs on ESP32-C3. Transfer between computers with Git only; see
`COMPUTER_TRANSFER_BUFFY.md`.
