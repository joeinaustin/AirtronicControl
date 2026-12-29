# Buffy v6 — UI "MCP Loopback" FAIL: investigation & analysis (2026-12-24)

History note (2026-12-29): copied from the old S3 project. This is a record of the old S3 board tests. It does not describe the 32E board pins, channel map, or dual-core build. See `README.md` and `SERIAL_TESTING.md` for the current 32E state.

Purpose: hand off everything needed for another computer/AI to understand the serial test results and WHY the UI loopback shows FAIL (while serial loopback PASSES), so it can generate and build a fix. **No code was modified. I did not connect to the web UI (per instruction).**

## Bottom line / key finding

- Serial `mcp_loopback` **PASSES reliably** on this board (idle and after `listen250kf`).
- The **web-triggered loopback prints NOTHING to serial**. `handleAction` for `mcp_loopback` (line 2272) calls `mcpRunLoopback()` and returns the result as JSON via `sendActionJson(ok, lb)` — it does **not** `Serial.println` the result. The running serial logger (file below) captured only periodic `[STATUS]` lines during the UI attempt window, no loopback output.
- Therefore **watching serial alone cannot reveal why the UI loopback FAILs.** The reason is inside the HTTP JSON `/api/action?cmd=mcp_loopback` → `{ok, msg}` (the UI result box shows it as "LOOPBACK FAIL — <msg>"). That msg is the missing evidence.
- Because serial and web call the **same** `mcpRunLoopback()`, if the device state were identical, web would also PASS. A web FAIL therefore means either (a) the device state at click differed (LIVE or MCP test active), or (b) a genuine loopback failure in that state, or (c) UI-side display/gating. The exact `msg` discriminates these.

## Environment / constraints

- Firmware: `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode` (`Buffy-bridge/Buffy-bridge.ino`).
- Device: ESP32-S3 on COM18 @ 115200. Serial tests run from this PC via PowerShell; **no web/HTTP access from this PC** (confirmed: cannot reach 192.168.4.1). Do not try web from this side.
- Serial logger running in background (`bgp_2a5e9ae53001CGwq5MK3vMPRC3`) appending timestamped lines to:
  `C:\Users\temp.11E\AppData\Local\Temp\kilo\buffy_serial.log` (unbounded; read from the file, not via truncated tool output).
- Current device state at time of writing: Passive Listen, stopped, not LIVE, no active listen/mcp_test, `tx500=5` (OFF probe already sent, unacked), `rx250=302`, `roomFresh=1`, `roomF=65.5`, `last250kId=0x19FF9C9A`.
- Note: serial commands are gated on `DEBUG ON` (default ON). With DEBUG OFF, `STATUS`/tests are rejected ("Debug mode is disabled").

## Serial test results (already passing) — summary

Full log: `Buffy-bridge/SERIAL_TEST_RESULTS_2026-12-24.md`. Key points:

| Test | Result |
|------|--------|
| `listen250kf` (filtered) | `[MCP FILTER] ... PASS`, `[MCP MODE] NORMAL`, only Firefly DGNs `0x1FFE2`/`0x1FF9C`, `last250kId=0x19FF9C9A`, `roomF` updates |
| `listen250k` (accept-all) | `[MCP FILTER] ACCEPT-ALL masks=0 PASS`; 212 frames/3.5 s, 124 foreign `0x18…` IDs, 23 RX-overflow warnings (expected flooding) |
| `mcp_loopback` (idle, after listen) | `[MCP LOOPBACK] PASS (id=0x99FFE098 data=DEADBEEF)` ok=1 |
| `mcp_test` | `[MCP TEST] PASS attempts=59 recoveries=0 lastComms=rw@100000` |
| `mcp_loopback` during `mcp_test` | `[MCP LOOPBACK] Blocked: MCP test is running.` ok=0 (gating works) |
| `wake500` / `test_off` | frames sent; `[NO ACK]` expected (no 500k heater/ACK) |
| `stop_all` | `[STOP ALL] OK: stopped all tests and listening.` (no TX) |

Filter proof: filtered = only Firefly DGNs; accept-all = foreign IDs present. Normal-mode filter set works.

## Code path: serial vs web loopback

Both end in the same function `mcpRunLoopback()` (line 1570–1618):

- Serial: `processBridgeCmd` `"mcp_loopback"` (line 1873) → `mcpRunLoopback(lb,...)` → prints `lb` and `[SERIAL] ok=1/0` **only when `serialSource`**.
- Web: `handleAction` `cmd=="mcp_loopback"` (line 2272) → `mcpRunLoopback(lb,...)` → `sendActionJson(ok, lb)`. **No serial print.** (All other web commands go through `processBridgeCmd(cmd,"web")`, where `serialPrint` is a no-op because `serialSource==false`.)

`mcpRunLoopback` returns false with these exact messages (lines 1570–1617):

1. `[MCP LOOPBACK] Blocked: bridge is LIVE.` — if `g_liveMode`.
2. `[MCP LOOPBACK] Blocked: MCP test is running. Wait for it to finish.` — if `g_mcpTestActive`.
3. `[MCP LOOPBACK] FAIL: MCP2515 init failed (comms=%s, CANSTAT=0x%02X, EFLG=0x%02X)` — if `!g_mcpConfigured` and `mcpInitAny(true)` fails.
4. `[MCP LOOPBACK] FAIL: MCP not ready.` — if `!can`.
5. `[MCP LOOPBACK] FAIL setLoopbackMode=%s` — if `can->setLoopbackMode()` != OK (then restores Normal).
6. `[MCP LOOPBACK] FAIL: frame did not come back (send=%s recv=%s id=0x%03X dlc=%d data=%02X%02X%02X%02X)` — if send/recv/id/dlc/data mismatch (then restores Normal).

Flow (1591–1608): `setNormalMode()` → delay 5 → `setLoopbackMode()` → send `0x19FFE098` ext, DLC4, DEADBEEF → delay 10 → `readMessage()` → `setNormalMode()` (restore). It does **not** call `mcpInitAny` or re-apply filters unless `!g_mcpConfigured`. Filter registers normally survive mode changes (only `reset()` clears them), but if a prior error left the MCP in a weird state, re-init/re-apply may be needed.

UI side (`runMcpLoopback`, lines 3049–3061): `postCmd('mcp_loopback')`, then `res.textContent = (j.ok ? 'LOOPBACK PASS' : 'LOOPBACK FAIL') + ' — ' + txt`, where `txt = cleanMsg(j.msg)` with leading PASS/FAIL stripped. So the visible text after the em-dash **is the firmware `msg`** (one of the strings above). Gating `updateTestButtons` (3062+) disables the loopback button when LIVE or when `running = mcpTestActive || mcpListening || heatTestRunning || stopping` (title "A test is in progress..."). If disabled, clicking should do nothing; a FAIL means it fired and the device returned ok=false.

## Ranked hypotheses for the UI FAIL (each → exact msg to look for)

1. **Device state at click = LIVE** → msg `[MCP LOOPBACK] Blocked: bridge is LIVE.` (UI shows FAIL). Cause: a prior GO LIVE in UI, or NVS restored LIVE. Confirm: `STATUS` shows `live=1`/phase LIVE at click; or the msg text.
2. **Device state at click = MCP test running** → msg `Blocked: MCP test is running...`. Cause: a prior UI "MCP Test" still within its 15 s, or a stuck `g_mcpTestActive`. Confirm: `STATUS mcpTestActive`/`lastTestCmd`; wait/stop_all then retry.
3. **`!g_mcpConfigured` + init fail** → `FAIL: MCP2515 init failed (comms=..., CANSTAT=..., EFLG=...)`. Cause: MCP not responding at that moment (SPI/CSB/reset), or a prior mode left it unconfigured. Confirm: the comms/CANSTAT/EFLG in msg; try `listen250kf` then loopback (serial) — if that passes, init works when configured.
4. **`setLoopbackMode` fail** → `FAIL setLoopbackMode=...` (e.g., ERROR_FAIL). Cause: transient/SPI/mode conflict. Confirm msg.
5. **Frame not returned** → `FAIL: frame did not come back (send=OK recv=... id=... data=...)`. Confirm recv/id/data in msg; could be transient loopback or filter/mode interference. Retry serial in the same state.
6. **UI-side**: button disabled (no fire) or stale result box; or `cleanMsg`/JSON parse. Less likely if a clear FAIL text appeared.
7. **Genuine intermittent loopback failure not reproduced serially** (serial passed in idle and after listen250kf). Needs the msg / a state matrix.

## What is CONFIRMED vs OPEN

- CONFIRMED: serial loopback PASS (idle and after filtered listen); filter works; mcp_test 59/59; loopback correctly blocked during mcp_test; web loopback is silent on serial (code + log evidence).
- OPEN / MISSING EVIDENCE: the exact `msg` the UI showed for the FAIL, and whether the device was LIVE / mcpTestActive / g_mcpConfigured at that moment.

## Recommended plan for the next computer (to build the fix)

1. **Get the exact reason (highest value, do first):**
   - Easiest: read the UI result box text on /test-250k after a failing click: it reads `LOOPBACK FAIL — <msg>`. Paste the full `<msg>`.
   - Or add a serial echo in the web path (code change, the actual fix/enabler): in `handleAction` `mcp_loopback`, add `Serial.println(lb); Serial.printf("[WEB LOOPBACK] ok=%d\n", ok);` (and/or inside `mcpRunLoopback` when source==web). Then serial capture shows the reason. This also makes future serial-watching work for web loopback.
   - Note: this PC cannot reach the web UI/HTTP, so the msg must come from the UI box or a device serial echo.

2. **Serial state matrix (does loopback ever fail via serial?)** — run with DEBUG ON, between each `stop_all`:
   - `RESET` then `mcp_loopback` (fresh, `g_mcpConfigured` false → exercises `mcpInitAny(true)`).
   - `listen250kf` then `mcp_loopback` (filtered listen active).
   - `listen250k` (accept-all) then `mcp_loopback`.
   - `mcp_test` (let it finish) then `mcp_loopback`.
   - `listen250kf` then `mcp_test` then (after finish) `mcp_loopback`.
   - Record PASS/FAIL and exact msg each time. If any FAILs, that state is the bug; if all PASS, the UI fail is state/UI-related and the msg is still needed.

3. **Likely fixes depending on msg:**
   - If LIVE/test-blocked: ensure UI prevents loopback in those states (it disables buttons) and that a stale LIVE/test can't persist; maybe allow/force `stop_all`/reset before loopback.
   - If init fail: strengthen pre-loopback init (always `mcpInitAny(true)` + re-apply filters/mask before loopback, not only when `!g_mcpConfigured`), and re-apply filters after restoring Normal.
   - If `setLoopbackMode`/frame-not-returned: add retry; re-init MCP before loopback; verify mode restore and filter re-apply after loopback (loopback changes config mode; ensure filters/masks intact and Normal restored; optionally re-run `setMcpFilterConfig` after restoring Normal to be certain).
   - Consider a "robust loopback" helper: `mcpInitAny(true)` → verify filters → setNormal → loopback → setNormal → re-apply filters, with retry, and serial-print every stage.

4. **Also verify** the UI button isn't disabled/stale and that `j.ok`/`j.msg` parse as expected (add a temporary serial/HTTP log of the JSON if needed).

## Files

- This note: `Buffy-bridge/LOOPBACK_UI_FAIL_ANALYSIS_2026-12-24.md`
- Serial suite results: `Buffy-bridge/SERIAL_TEST_RESULTS_2026-12-24.md`
- Serial log (live, unbounded): `C:\Users\temp.11E\AppData\Local\Temp\kilo\buffy_serial.log` (logger bgp_2a5e9ae53001CGwq5MK3vMPRC3; stop it if the port is needed elsewhere)

## Code NOT modified; web not attempted.