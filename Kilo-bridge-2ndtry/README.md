# Kilo-Bridge

ESP32-C3 + MCP2515 (250k Firefly, listen-only) + TWAI (500k heater, normal mode via SN65HVD230) bridge controller. The current hardware is an ESP32-S3 SuperMini; `Kilo-Bridge.ino` is still C3-targeted and has not been flashed/hardware-tested. Use the ESP32-S3 standalone tests in `mcp2515_txs0108e_test/` for bring-up.

## Directory Convention

**All Kilo/Arduino projects live in `C:\Users\temp\Documents\Arduino\`** — never outside this directory.  
Kilo-Bridge path: `C:\Users\temp\Documents\Arduino\EsparWebController\kilo-bridge\`

Arduino IDE standard layout: `Kilo-Bridge.ino` at project root, HTML pages alongside, static mockups in `mockups/` (ignored by Arduino IDE).

## Architecture

| Bus | Controller | Mode | Pins | Purpose |
|-----|-----------|------|------|---------|
| 250k | MCP2515 (SPI) | Listen-only | CS=10, INT=1, SCK=4, MISO=5, MOSI=6 | Firefly extended frames (ambient, mode, setpoint, cooling) |
| 500k | TWAI (internal) | Normal | TX=7, RX=3 via SN65HVD230 | Heater standard frames (0x2C4 status, 0x625 alive, 0x54/0x60D TX) |

## Build

- Kilo-Bridge target: `esp32-c3-devkitm-1` (the sketch is C3; not yet flashed).
- Standalone bring-up target: `esp32s3` (see `mcp2515_txs0108e_test/`).
- Library: `autowp/autowp-mcp2515@1.3.1`
- Kilo-Bridge C3 compile: `1,089,453` bytes flash (83%), `39,976` bytes globals (12%); not flashed/hardware-tested.

## Web Pages

- `/` — Home: status grid + nav to all sub-pages
- `/bridge` — Bridge UI: heater status, firefly status, telemetry, commissioning steps, recent frames; GO LIVE / STOP LIVE only
- `/test-250k` — 250k Firefly test (listen-only, no TX)
- `/test-500k` — 500k heater test: heartbeat, OFF probe, test heat, **temp-only-bridge**, listen 250k
- `/settings` — AP SSID/password (saved to NVS)
- `/debug` — Serial debug placeholder

## Serial Commands

`HELLO`, `HEAT`, `OFF`, `STOP`, `STATUS`, `FRAMES 250K`, `GO LIVE`, `PAUSE`, `DEBUG ON/OFF`, `hb500`, `wake500`, `test_off`, `test_heat`, `temp-only-bridge`, `listen250k`, `listen250kf`, `next`, `prev`, `clear`, `reset`, `help`, `KILOVER`

Debug mode defaults to OFF — serial commands blocked until `DEBUG ON`.

## temp-only-bridge

Forwards 250k Firefly ambient temp (from MCP2515) to 500k heater room bytes in a 0x54 OFF frame via TWAI. Does **not** start heat. Blocked if ambient stale/not fresh.

## 250k Listen Buttons (test-250k page + serial)

Two buttons on `/test-250k`, each with a serial equivalent:

| UI button | Serial command | Behavior |
|-----------|----------------|----------|
| Listen 250k Filtered (Firefly IDs Only) | `listen250kf` | Initializes MCP2515, applies acceptance filter (both masks + all 6 filters, exact Firefly IDs `0x1FFE0/0x1FFE2/0x1FF9C/0x1FFF9/0x1FFE3`), then listens. Frames that pass the filter are decoded; foreign frames are dropped by hardware. With `DEBUG ON` each received frame prints `[LISTEN250KF] id=... dgn=... sa=... dlc=...`. |
| Listen 250k (MCP2515 - RX Only) | `listen250k` | Initializes MCP2515 with **no** acceptance filter (accept-all), then listens. Every received frame prints `[LISTEN250K] id=... dgn=... sa=... dlc=...` with `DEBUG ON`. Use this to confirm what IDs are actually on the bus. |

Both commands are idle until the operator clicks a button or sends the serial command — the bridge does **not** listen at boot unless the saved NVS state was `LIVE`. `PAUSE`/`STOP` clears listening state.

Every test/button clears any prior operation or blocking state before running (except the live bridge state). When the bridge is LIVE, no test or other function is available until the bridge is stopped via `PAUSE`/`STOP`. GO LIVE stops any running test and clears any blocking/prior hardware setup first.

## Why the acceptance filter was not working (fixed in commit bfdf5b7)

Three independent bugs prevented the filter from blocking foreign frames:

1. **`mcpProbeComms()` clobbered filter register 0.** It wrote `0x00` to `RXF0SIDH` (register `0x00`), which is acceptance filter 0's SIDH high byte. With filter 0 destroyed, foreign frames passed. Fix: removed the `0x00` write; `rwOk` is now determined purely from CANSTAT entering CONFIG mode (`0x80`).

2. **`mcpInitOn()` → `reset()` clears all filter/mask registers.** `serviceMcpTest()` called `initFireflyMcp2515()` (which does `reset()`) on every OK attempt but never re-applied `setMcpAcceptanceFilter()`. Fix: re-apply the acceptance filter after each successful `mcpInitOn()`.

3. **`mcpRecoveryStep()` applied the filter before `mcpProbeComms()`.** Since probe clobbered filter 0, the filter was destroyed immediately after being set. Fix: call `mcpProbeComms()` first, then `setMcpAcceptanceFilter()`.

Live-mode gating (same commit): the MCP2515 is only initialized/probed/filter-applied at boot when the saved NVS state was `LIVE`, or when the operator explicitly clicks GO LIVE / sends `golive`. Otherwise the bridge stays silent (zero RX polling, zero TX) until the operator starts it.

## RX Overflow Fix
- `pollFireflyMcp2515()` drains both MCP2515 RX buffers via `checkReceive()` while-loop
- `checkErrorFlags()` runs every loop iteration, clears overflow immediately
- Extra `receiveHeaterFrames()` call after `server.handleClient()` to drain TWAI frames during web processing

## TXS0108E Bring-Up (250k MCP2515)

- MCP2515 is on the 250k Firefly bus, listen-only; TWAI/SN65HVD230 is on the 500k heater bus, normal mode.
- Tie TXS0108E OE high to VCCA/3.3V and measure ≥2.1V with the MCP2515 powered. OE low/floating = all channels Hi-Z. OE is referenced to VCCA, never 5V.
- The bridge defaults to 100kHz MCP SPI and auto-probes 500k/1M/10M if 100k fails. Open `/test-250k`; expect `Comms: rw@100000`. If only 100kHz works, keep it — the TXS one-shot accelerators can make 10MHz marginal with long wires/capacitance.
- Remove any external MISO divider; the TXS already shifts 5V -> 3.3V. Keep wires short and do not add unnecessary pull-ups.
- If `/test-250k` shows `zero@...` or the log shows `CANSTAT=0x00`, the MCP2515 is in normal/reset or writes are not accepted. Check RESET/5V/CS/MOSI-MISO order/TXS channels; the log now prints the failing init step and the raw config-mode readback (`CFG=0x..`).
- If the test PASSes but `250kRX` stays 0 while the Firefly is transmitting, verify the Firefly bus/frames and the MCP2515 crystal (the firmware assumes `MCP_8MHZ`); a 16MHz crystal would make the 250k setting actually 500k.
- If `/test-250k` shows `none` at all speeds, check 5V at MCP2515 VCC and TXS VCCB, 3.3V at VCCA, common GND, OE, CS idle high, RESET, and the SPI pin map.

## Current bring-up status (2026-12-20)

- B5/A5 (INT) verified: B5=0 -> GPIO1=0, B5=5V -> GPIO1=1. TXS OE, the B5-A5 channel, and the GPIO1 input path are good.
- All MCP2515 SPI reads return `0xFF` and the standalone test 18 reads `CS=0`. Prime suspect: CS (GPIO10 / TXS A4-B4) not reaching the MCP, or the MCP not driving MISO (5V rail, RESET, crystal). Next: meter B4 while GPIO10 toggles; if B4 does not follow, fix A4-B4/wiring; if it follows, check MCP 5V/RESET/crystal and B3/A3.
- Standalone tests: `mcp2515_txs0108e_test/MCP2515_TXS0108E_BasicTest/` (20 checks) and `mcp2515_txs0108e_test/PinReadTest/`. Build FQBN `esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc`.
- Kilo-Bridge.ino remains C3-targeted, not flashed/hardware-tested; C3-vs-S3 pin mapping is unresolved.

## Git

Committed to `EsparWebController/kilo-bridge/` at GitHub `joeinaustin/EsparWebController`, branch `main`.
Standalone copy also at `C:\Users\temp\Documents\Arduino\Kilo-Bridge\`.