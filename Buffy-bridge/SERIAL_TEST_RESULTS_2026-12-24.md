# Buffy-Bridge v6 — Serial Test Results (2026-12-24)

- Firmware: `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode` (Buffy-bridge/Buffy-bridge.ino)
- Port: COM18 @ 115200, 8N1, USB CDC (ESP32-S3)
- Method: PowerShell serial capture, single driver (serial only; UI not used concurrently)
- Note: serial commands are gated on `DEBUG ON` (default ON, saved in NVS). With DEBUG OFF, `STATUS`/tests are rejected ("Debug mode is disabled").

## Summary: all non-energizing tests PASS

| # | Test | Command | Result |
|---|------|---------|--------|
| 0 | Idle baseline | STATUS | Passive Listen, no active listen, rx250=0, roomFresh=0, roomF=-1.0 |
| 1 | Filtered listen | `listen250kf` | `[MCP FILTER] ... PASS`, `[MCP MODE] NORMAL`, `[MCP init-OK]` |
| 1b | Decode | STATUS | roomFresh=1, roomF=65.5, last250kId=0x19FF9C9A, ffMode=OFF, ffSpF=72 |
| 2 | MCP loopback | `mcp_loopback` | `[MCP LOOPBACK] PASS (id=0x99FFE098 data=DEADBEEF)` |
| 3 | MCP self-test | `mcp_test` | `[MCP TEST] PASS attempts=59 recoveries=0 lastComms=rw@100000` (15 s) |
| 3b | Loopback blocked during mcp_test | `mcp_loopback` | `[MCP LOOPBACK] Blocked: MCP test is running.` ok=0 |
| 4 | Accept-all | `listen250k` | `[MCP FILTER] ACCEPT-ALL masks=0 PASS`; foreign IDs seen |
| 4b | Stop after accept-all | `stop_all` | `[STOP ALL] OK: stopped all tests and listening.` |
| 5 | Re-filter | `listen250kf` | PASS; only Firefly DGNs (1FFE2/1FF9C) |
| 5b | Re-filter decode | STATUS | roomFresh=1, roomF=65.5, last250kId=0x19FF9C9A |
| 5c | Stop after re-filter | `stop_all` | OK |
| 6 | Heartbeat TX (safe) | `wake500` | queued 0x60D; `[NO ACK]` (no 500k ACK/heater present) |
| 7 | OFF probe TX (safe) | `test_off` | queued OFF; `[NO ACK]` for 0x054 |
| 8 | Final STATUS | STATUS | Passive Listen, stopped, tx500=5, rx250=302, roomFresh=1, roomF=65.5 |

## Filter evidence (the key check)

Filtered (`listen250kf`) — only Firefly DGNs observed:
- `0x19FFE29A` DGN `0x1FFE2` (THERMOSTAT_STATUS_1)
- `0x19FF9C9A` DGN `0x1FF9C` (THERMOSTAT_AMBIENT_STATUS)
- No foreign IDs. `last250kId` is always Firefly.

Accept-all (`listen250k`) — 3.5 s window:
- 212 frames seen, 124 with foreign `0x18…` IDs (e.g. `0x18FF968E`, `0x18FF918E`, `0x19FFD485`, `0x18EA8EE3`), 23 `WARN: MCP2515 RX overflow` (expected flooding on a busy bus with accept-all).
- `stop_all` after accept-all cleanly stopped.

This proves the Normal-mode filter set (mask `0x03FFFF00`, DGNs `1FFE2/1FF9C/1FEF9/1FFE0/1FFE3/1FFF9`) blocks foreign frames while accept-all shows them.

## MCP loopback / test gating

- `mcp_loopback` PASS when idle.
- While `mcp_test` was running, `mcp_loopback` returned `[MCP LOOPBACK] Blocked: MCP test is running.` ok=0 — gating works.
- `mcp_test` ran 59 attempts, 0 recoveries, all PASS (comms rw@100000).

## 500k TX / ACK (no heater attached)

- `wake500` queued 0x60D; `[NO ACK] Frame 0x60D ... sent but NOT acknowledged` — expected with no heater/ACK on the 500k bus.
- `test_off` queued OFF group; `[NO ACK] Frame 0x054 (0x54 OFF) ... NOT acknowledged` — expected (no ACK).
- These confirm frames are sent and the ACK detector reports missing ACK. A real heater ACK-present case is NOT verified here.

## Not run (intentionally — energizing / real-TX)

- `test_heat` (Test Live HEAT) — not run; could energize the heater. Requires heater IDLE + fresh ambient + 90 s safety.
- `GO LIVE` / `GOLIVE` — not run; starts continuous 500k bridge TX and follows Firefly. Requires real heater/thermostat validation.
- Browser pass (`/test-250k`, `/test-500k`, `/settings`, `/mcp-safety`) — not run here (needs a device joined to the bridge AP; UI testing was concurrent earlier and collided with serial).

## Device state after this run

Passive Listen, listening stopped, not LIVE. `tx500=5` (OFF probe frames already sent, unacknowledged), `rx250=302`, `roomFresh=1`, `roomF=65.5`, `last250kId=0x19FF9C9A`. No test/mcp_listening active. Safe idle; `stop_all`/reset available if needed.

## Notes / observations

- Filter works end-to-end on this board: foreign frames dropped, Firefly decode correct (`roomF` updates, correct `last250kId`).
- Accept-all floods the MCP RX buffers (overflow warnings) — expected; this is why the filtered path is used for normal operation.
- `mcp_loopback` uses extended ID `0x19FFE098` (passes the Firefly filter) and restores Normal mode.
- Code was NOT modified for these tests (read-only per instruction).