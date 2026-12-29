# Buffy-Bridge v6 — Serial Test Results (2026-12-24)

History note (2026-12-29): copied from the old S3 project. This is a record of the old S3 board tests. It does not describe the 32E board pins, channel map, or dual-core build. The 32E board is not flashed or tested yet. See `README.md` and `SERIAL_TESTING.md` for the current 32E state.

- Firmware: `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode` (Buffy-bridge/Buffy-bridge.ino)
- Port: COM18 @ 115200, 8N1, USB CDC (ESP32-S3). Note: the board is now on COM5; COM18 is the old port from these 2026-12-24 tests.
- Method: PowerShell serial capture, single driver (serial only; UI not used concurrently)
- Note: serial commands are gated on `DEBUG ON` (default ON, saved in NVS). With DEBUG OFF, `STATUS`/tests are rejected ("Debug mode is disabled").
- Why COM18 is still shown here: this file is the record of the 2026-12-24 tests on the old port. The board is now on COM5. Keep the old record as history and use COM5 for new tests. These results do not cover review items 1-20, Rule 21 (LIVE heater failure -> Firefly heat OFF), or the fixed 500k heat tests. The current S3 build `1b719dc` was flashed to COM5 on 2026-12-25 and is not live-tested yet (the working tree also has unflashed review fixes 2-5).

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

## Ambient / 250k filtered-listen re-verify (after manual reset)

Device had gone silent on serial; manually reset, then re-ran `listen250kf` + `STATUS` + `FRAMES 250K`. Filter PASS, ambient received/decoded. See `AMBIENT_250K_UI_ANALYSIS_2026-12-24.md` for the full UI-page analysis.

Key serial data (filtered listen active):
- `[LISTEN250KF]` sees `0x19FF9C9A` DGN `0x1FF9C` (ambient) and `0x19FFE29A` DGN `0x1FFE2` (status) repeatedly.
- `FRAMES 250K` recent buffer:
  - `19FF9C9A (DGN 1FF9C): 02 2D 18 FF FF FF FF FF`
  - `19FFE29A (DGN 1FFE2): 91 00 00 E0 24 E0 24 FF`
- `rx250` climbs: 6 → 8 → 16 → 26 → 28 → 40 → 46 (continuous reception).
- `roomFresh=1`, `roomF=62.2` (stable across the ~8 s window — a steady room temp; the temp number not moving is normal).
- `last250kId=0x19FFE29A` (the `1FFE2` status frame) because it was the **last** frame to arrive — correct, not a failure; the `1FF9C` ambient frame is in the recent list.

Why the /test-250k page can look like "no ambient updates": the page polls every 2 s and shows Ambient Temp, Ambient Last Updated, Last 250k Frame, 250k RX Count, and the recent-frames list (from the same globals serial STATUS uses). The ambient *temperature* is stable (62.2 °F) so the temp number not changing is expected; the live indicators are the RX count climbing, the recent list showing `1FF9C`, and the last-updated/frame timestamps ticking. If those page counters are frozen while serial shows them advancing, that is a page refresh/throttle/cache issue (or, only if truly frozen, a display bug) — not the filter. Exact page values were not captured (no web access from this side).