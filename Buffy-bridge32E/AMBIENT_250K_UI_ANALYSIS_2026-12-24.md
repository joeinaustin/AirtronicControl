# Buffy v6 — 250k Filtered Listen: "No Ambient Updates" on /test-250k — test results & analysis (2026-12-24)

History note (2026-12-29): copied from the old S3 project. This is a record of the old S3 board tests. It does not describe the 32E board pins, channel map, or dual-core build. See `README.md` and `SERIAL_TESTING.md` for the current 32E state.

Purpose: hand off everything needed for another computer/AI to understand the serial test results and the analysis, so it can generate and build a fix if the UI page really is not updating. **No code was modified. I did not connect to the web UI (per instruction); serial is the ground truth.** Device was manually reset and re-verified before this run.

## Bottom line

- Serial `listen250kf` (filtered) **works**: filter/mode/init PASS, ambient frames (`0x1FF9C`) are received and decoded, `rx250` increments continuously, `roomFresh=1`, `roomF=62.2`.
- The ambient **temperature is stable (62.2 °F) across the ~8 s window**, so the "Ambient Temp" number not changing is **normal** (a steady room temp), not a failure. The proof of liveness is the RX count climbing / `1FF9C` frames in the log and recent list / last-updated ticking — not the temp value flickering.
- `last250kId=0x19FFE29A` (the `1FFE2` status frame), not `1FF9C`, because the status frame was the **last** frame to arrive. That is correct (it is the newest frame); ambient is still in the recent-frames list.
- The /test-250k page **does** display Ambient Temp, Ambient Last Updated, Last 250k Frame, 250k RX Count, and the recent-frames list, all from the same globals serial STATUS shows (it polls every 2 s). So the device side is healthy; a "no ambient updates" impression is most likely a stable-temp misread, a page refresh/throttle/cache issue, or (only if counters are actually frozen while serial advances) a display bug. The exact page values are needed to confirm which.
- Open item: I could not see the actual /test-250k page (no web access from this side). Need the page's exact readings to confirm display vs stable-reading.

## What was run (after manual reset)

Sequence (serial, COM18 @ 115200, DEBUG ON): `STATUS` → `listen250kf` → `STATUS` → `FRAMES 250K` → wait 4 s → `STATUS` → wait 4 s → `STATUS` → `stop_all`. Device reset manually first (it had gone silent; now responding).

## Serial evidence (key output, condensed)

```
0 baseline:
STATUS phase=Passive Listen mcpPhase=MONITOR live=0 ... rx250=0 ... roomFresh=0 roomF=-1.0 last250kId=0x00000

1 filtered listen:
[MCP FILTER] DGNS mask=0x03FFFF00 dgns=1FFE2,1FF9C,1FEF9,1FFE0,1FFE3,1FFF9 PASS
[MCP MODE] NORMAL (RX-only, filters active) at 100000 Hz SPI
[MCP init-OK] CANSTAT=0x00 ... EFLG=0x00
[LISTEN250KF] OK: listening on 250k for Firefly IDs only (rx250=0)
[LISTEN250KF] id=0x19FF9C9A dgn=0x1FF9C sa=9A dlc=8
[LISTEN250KF] id=0x19FFE29A dgn=0x1FFE2 sa=9A dlc=8
[FIREFLY] Setpoint -> 72 F
... (repeats of 1FF9C and 1FFE2) ...

3 FRAMES 250K:
[FRAMES] RX 19FF9C9A (DGN 1FF9C): 02 2D 18 FF FF FF FF FF
[FRAMES] RX 19FFE29A (DGN 1FFE2): 91 00 00 E0 24 E0 24 FF

2/4/5 STATUS (filtered listen active):
rx250=8  roomFresh=1 roomF=62.2 last250kId=0x19FFE29A
rx250=28 roomFresh=1 roomF=62.2 last250kId=0x19FFE29A
rx250=40 roomFresh=1 roomF=62.2 last250kId=0x19FFE29A
(rx250 progression across the run: 6 -> 8 -> 16 -> 26 -> 28 -> 40 -> 46)

6 stop_all:
[STOP ALL] OK: stopped all tests and listening.
```

## Frame decode (code-accurate)

`processFireflyMcpMessage()` (per received 250k frame) does, in order:
- `g_250kRxCount++`, `g_250kLastRxMs=now`, `g_250kLastId=canId`, `g_lastCanRxMs=now`, `recordRecent250(...)` — so **every** frame advances the RX count, last-frame age, last ID, and the recent list.
- Dispatches by DGN:
  - `0x1FF9C` THERMOSTAT_AMBIENT_STATUS: `raw = data[1] | (data[2]<<8)`; if `rvcTempValid(raw)` → `updateFireflyRoomRaw(raw, now)` (sets `g_fireflyRoomRaw`, `g_fireflyRoomValid=true`, room Rx time). Observed ambient frame `19FF9C9A` data `02 2D 18 FF FF FF FF FF` → raw `0x182D` → decoded `roomF=62.2`, fresh.
  - `0x1FFE2` THERMOSTAT_STATUS_1 / `0x1FEF9`: `processThermostatFrame` (mode/setpoint).
- Therefore `last250kId` is the **most recent any-frame** ID (`0x19FFE29A` = `1FFE2` here because the status frame arrived last) — correct, not a failure. Ambient `1FF9C` is in the recent list and updates the room value.

## What the /test-250k page shows (and how it updates)

`TEST_250K_HTML` polls `/api/status` every **2000 ms** (`setInterval(refresh, 2000)`) and renders, from the same status JSON serial STATUS uses:

- Ambient Temp (`roomF250k`) = `s.roomFresh==='true' ? s.roomF : 'STALE'`
- Ambient Last Updated (`lastRoomMs250k`) = `fmtMs(s.lastRoomMs)` (last valid ambient Rx time)
- Last 250k Frame (`last250RxMs250k`) = `s.last250RxMs ? (secs ago) : 'never'`
- 250k RX Count (`rx250250k`) = `s.rx250`
- RX Overflows (`ovf250k`), MCP Bus Errors (`errEv250k`)
- Recent 250k Firefly Frames (`recent250250k`) = `s.frames` list (should include the `1FF9C` ambient frame)
- Also ffMode / lastModeMs / ffSpF / lastSetpointMs.

Status JSON includes `roomFresh`, `roomF`, `lastRoomMs`, `last250RxMs`, `rx250`, `frames`, etc. So if the device is receiving ambient (as serial shows), these page fields should update every 2 s (subject to the browser tab being active — see below).

## Why it may look like "no ambient updates" (ranked)

1. **Stable-temperature misread (most likely).** The Ambient Temp number is 62.2 °F and did not change over ~8 s because the room is steady. Watching only that number looks "frozen," but the RX count, recent list (`1FF9C`), and last-updated are the live indicators.
2. **Browser tab throttling.** `setInterval(refresh, 2000)` is throttled in a background/hidden tab (to ~1/min or worse). If the tab wasn't focused, the page under-refreshes and looks frozen. Keep the tab focused / hard-refresh.
3. **Stale / cached / preview page.** The page contains a "Preview mode — click between pages to simulate navigation... Flash the sketch and open http://192.168.4.1/ for live data" note. If the user is viewing a cached/preview/mock HTML instead of the live device page, stats won't reflect the device. Hard-refresh / open the live URL.
4. **Genuine display bug — only if counters are actually frozen.** If, with filtered listen active, serial shows `rx250` climbing and `1FF9C` in the recent buffer, but the page's RX count / Last 250k Frame / Ambient Last Updated / recent list are all frozen or STALE, that would be a real refresh/status bug. This requires the exact page values to confirm (I could not see the page). The status uses the same globals serial uses, so a true freeze would be unusual.
5. **Listen not actually started via UI (unlikely).** The /test-250k "Listen 250k Filtered" button calls `act('listen250kf')` (same command). Serial confirms `listen250kf` works and the init lines PASS, so the command itself is fine.

## Confirmed vs OPEN

CONFIRMED (serial):
- Filtered listen passes; filter/mode/init OK; NORMAL mode.
- Ambient `0x19FF9C9A` / `0x1FF9C` received repeatedly and decoded (roomF=62.2, roomFresh=1).
- `rx250` climbing 6→46; recent buffer contains the `1FF9C` frame; `last250kId` is the latest frame (`1FFE2`).
- (From the earlier full suite) filter blocks foreign frames; accept-all shows them; loopback/mcp_test pass.

OPEN (need the actual page):
- Exact /test-250k values while filtered listen is active: Ambient Temp, Ambient Last Updated, Last 250k Frame, 250k RX Count, and whether the Recent list shows `1FF9C`. Whether those tick every ~2 s or are frozen/STALE.
- Whether the "no ambient updates" was just the stable temp number or a genuine frozen/STALE page.

## Plan for the next computer (verify / build fix if needed)

1. With "Listen 250k Filtered" active on the live device, read the /test-250k page and record: Ambient Temp, Ambient Last Updated, Last 250k Frame, 250k RX Count, and the Recent 250k Frames list (does it show `1FF9C`?).
2. In parallel (serial), confirm `rx250` climbing and `1FF9C` present and `roomFresh=1`/roomF value (e.g., via a short `STATUS` sample or the logger). Compare page vs serial.
   - If serial live but page counters frozen/STALE → refresh/throttle/cache issue: hard-refresh, keep tab focused, ensure the live device URL (not the preview/mock), disable cache. Check `setInterval(refresh,2000)` actually firing (tab active).
   - If page Ambient Temp is stable but RX count / recent list / last-updated tick → NOT a bug; document that stable temp is expected.
   - If page shows STALE while serial roomFresh=1 → investigate the web status path/field mapping (same globals, so unlikely) or the poll target; capture `/api/status` JSON while listening (from a device on the bridge AP) to confirm `roomFresh/roomF/lastRoomMs/last250RxMs/rx250/frames` are correct.
3. If a real bug is found (e.g., `lastRoomMs`/`last250RxMs` not advancing in the JSON, or `frames` missing the ambient, or refresh not firing), the fix is in the status/refresh code — next computer builds it. (I did not modify code.) Re-run the full serial suite after any firmware change.
4. Optional hardening: add a serial/web correlation log or a debug line that prints `rx250/last250RxMs/lastRoomMs/roomFresh/roomF` on a timer, to make page-vs-device divergence obvious on serial.

## Files / context

- This note: `Buffy-bridge/AMBIENT_250K_UI_ANALYSIS_2026-12-24.md`
- Serial suite results: `Buffy-bridge/SERIAL_TEST_RESULTS_2026-12-24.md`
- UI loopback-fail analysis: `Buffy-bridge/LOOPBACK_UI_FAIL_ANALYSIS_2026-12-24.md`
- Serial log (if logger re-run): `C:\Users\temp.11E\AppData\Local\Temp\kilo\buffy_serial.log` (logger currently stopped; COM18 free)
- Device state after this run: stopped (post `stop_all`), not LIVE, no active listen, last seen `rx250=46`, `roomF=62.2`, `last250kId=0x19FFE29A`.
- No code modified; no web/HTTP access attempted from this side.

## Code NOT modified; web not attempted.