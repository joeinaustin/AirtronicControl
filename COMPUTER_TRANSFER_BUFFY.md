# Computer transfer — Buffy-Bridge (AirtronicControl)

**Purpose:** Full handoff for the Buffy-Bridge work. A new chat, another computer, or the desktop app must be able to continue from this file alone, using GitHub.

- Repository: `https://github.com/joeinaustin/AirtronicControl`
- Working branches: `main`, `buffy-v6`, and `freebuff/31b9e05d17e70916e3848f19` — all point to the same commits and are pushed.
- Latest code commit: see `git log --oneline -1` (doc commits follow each code change).
- `main` now contains the Buffy-Bridge v6 work (fast-forward merge of `buffy-v6`, approved by the user on 2026-12-24).
- Last updated: 2026-12-24
- Active sketch: `Buffy-bridge/Buffy-bridge.ino` (copy of `Kilo-bridge-2ndtry/`, which was left untouched)
- Do not edit `Kilo-bridge-2ndtry/` or `COMPUTER_TRANSFER.md` for Buffy work. Edit only `Buffy-bridge/` and this file.
- Boards: ESP32-S3 SuperMini (target for live bus tests), ESP32-C3 (bench board on COM3). USB CDC on boot, 115200 baud. Arduino IDE + `autowp/autowp-mcp2515@1.3.1`. Arduino CLI / IDE `esp32:esp32` core 3.3.12.

> **FLASH RULE — always ask the user before flashing any board.** Only compile and push until the user says to flash.

> **TX RULE — a stop/cancel/stop-all/test-check command must never send a CAN frame.** Only tests designed and labelled to transmit may TX: Heat OFF, Test HEAT, heartbeat wakeup (`wake500`), Temp-Only Bridge, MCP Loopback (250k). `stop_all` on tests that did not turn on heat never transmits: it clears the TX queue, ends listening, cancels the MCP test and simulated cooling, and resets the manual-test state. Exception (user decision 2026-12-24): while a heat test runs (`heatTestRunning`, from `test_heat` or serial `HEAT`), `stop_all` stops like a normal OEM shutdown: `beginStopping("operator stop all")` sends OFF + heartbeat until the heater reports plain IDLE (7 min limit). The old Yes/No `stopModal` popup is removed. `stop_all_and_off` stays as an API alias; for a heat test it does the same OFF shutdown. On the 500k page the Heat OFF button also stays enabled while live heat runs. Status JSON has `stopping` (`phase == Phase::Stopping`); during a safe stop sequence only Stop all stays enabled, and the server blocks every test and stop command with "a stop (OFF) sequence is in progress" until the heater reports IDLE. `test_off` (serial) still queues the 500k OFF probe.

> **ACK RULE — every 500k test frame must report a missing ACK but must still be sent.** After a 500k test/control frame is transmitted outside LIVE, `pumpTx()` waits 4 ms and checks `twai_status_info_t`: a rising `tx_error_counter` or `tx_failed_count`, or a pending `msgs_to_tx`, means no ACK. The frame is not cancelled and the test continues. One event per command (`g_noAckLatched` resets at the start of `processBridgeCmd`, `g_noAckSeq` increments once). Serial prints `[NO ACK] Frame 0xXXX (label) was sent but NOT acknowledged on the 500k bus.` Status JSON has `noAckSeq`. The `/test-500k` page shows a common modal `#noAckModal` titled "No frame ACK" with an OK button. LIVE traffic is not ACK-checked. `mcp_loopback` is internal MCP2515 loopback and has no ACK.

> **HANDOFF RULE — always update this file before any push or update.** The user requires this on every push or update. Write the current branch, the last commit, what is done, what is not verified, and exact next steps. Then commit and push `Buffy-bridge/` and this file.

> **GitHub-only transfer.** Transfer all project files with `git push` / `git pull`. Do not copy via USB, email, or chat. If it is not on GitHub, treat it as nonexistent.

## 1. Current state (read this first)

### Done and in this branch

1. `Buffy-bridge/` is a copy of `Kilo-bridge-2ndtry/` with all v5 and v6 changes.
2. **Filter root cause fixed.** MCP2515 Listen-Only mode receives all valid and invalid frames **regardless of filters and masks** (datasheet DS20001801K, section 10.3). Old code always called `setListenOnlyMode()` after writing filters, so filters never had an effect. v6 uses **Normal mode** for all RX paths. Filters only work in Normal mode.
3. **Filter config is verified by readback.** `setMcpFilterConfig()` enters Configuration mode, writes both masks and all 6 filters, reads every byte back, prints `[MCP FILTER] PASS` or `FAIL`. `mcpInitOn()` then calls `setNormalMode()` and checks CANSTAT opmode `0x00`.
4. **Filter values corrected against the real capture** (`EsparWebController/captures/firefly250kheat70heat75offheat.asc`, same bus as the user's device):
   - Mask `0x03FFFF00` (18 DGN bits only; priority and source address ignored).
   - Filter word = `DGN << 8`.
   - 6 DGNs: `1FFE2, 1FF9C, 1FEF9, 1FFE0, 1FFE3, 1FFF9`.
   - Real IDs `0x19FFE29A`, `0x19FF9C9A`, `0x19FEF99F`, `0x19FFE098` match. Foreign `0x18FF968E` is rejected.
   - Register readback expected: mask `1F E3 FF 00` (mask SIDL bits 4:2 are unimplemented; compare masks SIDL with `& 0xE3`), filter `1FFE2` = `0F EB E2 00`, filter `1FF9C` = `0F EB 9C 00`.
5. **Real decode implemented** (legacy layout kept as fallback):
   - `0x1FFE2` THERMOSTAT_STATUS_1: `data[0]` = `0x81`/`0x91`, `data[1] & 0x0F` = opMode (`0` OFF, `1` COOL, `2` HEAT), `data[3..4]` = heat setpoint (RV-C temp). Sets `g_fireflyDesiredMode` (HEAT only when opMode==2) and setpoint in F.
   - `0x1FF9C` THERMOSTAT_AMBIENT_STATUS: `data[1..2]` = ambient temp. `data[0]=1` is the valid zone sensor; invalid sensor (`data[0]=2`, raw ~`0x1845`) fails `rvcTempValid()`.
   - `0x1FEF9` THERMOSTAT_COMMAND_1: timestamp/diagnostic only. Do not take mode or setpoint from it (`data[1]=0xFF`).
   - `0x1FFE0` legacy ambient (when `data[0]==0`) is kept as fallback.
   - Capture check: valid ambient ≈ `0x22BB` → ~41 F; status setpoints `0x2484` ≈ 66 F, etc.
6. **Heater payload fixed.** `0x54` HEAT setpoint is Celsius×10 (`fahrenheitToHeaterSetpointRaw()`, 80 F → 267, matching `fireflybridge_twai_web/heater_control_core.h`). Room word is `(C+50)*10` from Firefly ambient. `0x65` status burst sends `roomLo, roomHi, burst index`.
7. **LIVE bridge follows the Firefly** (`servicePeriodic` + `liveBridgeWantsHeat`): HEAT only when thermostat is fresh (30 s), `g_fireflyDesiredMode == HEAT`, no cooling, ambient fresh, setpoint present and settled 30 s; OFF for 12 s before each OFF→HEAT edge; `canMakeControlChange()` rate limits (15 s min interval, 2 changes/min). Manual `test_heat`/`HEAT` path uses `g_heatTestRunning` and still works when not LIVE.
8. **Safety:** the 90 s "heater did not report HEATING" stop applies to manual HEAT tests only, not LIVE. `listen250k`, `listen250kf`, `test_off`, `test_heat`, `mcp_test`, `mcp_loopback` are blocked while LIVE. GO LIVE clears sim cooling, listen state, and any running MCP test; Test OFF clears sim cooling and cancels a running MCP test.
9. **Earlier v5 fixes kept:** poll MCP2515 when `g_liveMode || g_mcpListening`; `listen250k` and `listen250kf` always full re-init; RX drain capped at 32 frames/pass; no filter register clobber in `mcpProbeComms`; recovery re-applies filter.
10. **MCP bus error counter + safety page:** `g_mcpErrEvents` counts each new non-overflow MCP2515 EFLG error episode (EWARN `0x01`, RXWAR `0x02`, TXWAR `0x04`, RXEP `0x08`, TXEP `0x10`, TXBO `0x20`). `g_mcpLastErrFlags` stores the raw EFLG byte. Shown as **MCP Bus Errors (EFLG)** on `/test-250k` and `/bridge`, with a small clickable `!` flag that opens `/mcp-safety`. `/mcp-safety` explains Normal vs Listen-Only, why filters failed before, CAN ACK behavior, error frames, counters, and what to check if errors rise. `checkErrorFlags()` runs only when the MCP2515 is active (`g_liveMode || g_mcpListening || g_mcpTestActive`). RX overflows stay in the separate `rx_overflows` counter. Status JSON has `mcpErrEvents`, `mcpLastEflg`.
11. **Build marker:** boot banner, serial `KILOVER`, web `/api/action?cmd=kilover` all print `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`.
12. **UI button feedback and test gating (2026-12-23/24):**
    - `/api/action` returns JSON `{"ok":true|false,"msg":"..."}` for every command. `processBridgeCmd` records the result (`g_webReplyOk`, `g_webReplyMsg`); on failure the reason is copied into `g_lastActionMsg`.
    - Every page shows `PASS: ...` (green) or `FAIL: ...` (red) in a result box after a button press: Home/Bridge (`cmdResult`), 250k (`cmdResult250k`), 500k (`cmdResult500k`), Settings (`msg`, Debug state, reset message), Debug page (`dbgOut`; Send posts to `/api/action`).
    - 250k test page: test buttons and `Stop all` (`stopAllBtn`, top of the test stack). While any test or stop sequence runs (`mcpTestActive`, `mcpListening`, `heatTestRunning`, `stopping`), only Stop all stays enabled on the 250k and 500k pages; other buttons are disabled and greyed. While LIVE, all test buttons including Stop all are disabled. A status line (`testButtonsDesc250k`, `testButtonsDesc500k`) says why.
    - 500k page: one stop button (`stopAllBtn500k`, "Stop all (no TX)"). While live heat runs, Stop all shows the Yes/No popup (`stopModal`) and `Heat OFF` (`heatOffBtn500k`) stays enabled to send the stop frame directly. TX buttons are labelled with what they send: `send_off` ("Heat OFF (send OFF frame, 500k TWAI)", directly below Test Live HEAT): queues 0x54 OFF + 0x55/0x56/0x57; `test_heat` ("Test Live HEAT (500k TWAI)"): HEAT; `wake500` ("Send heartbeat wakeup"): one 0x60D heartbeat wake frame (no OFF, no init burst); `temp-only-bridge` ("Temp-Only Bridge ... TX"): temp-only 0x54. Serial `hello` / GO LIVE still use the init burst. Serial `TEST COOL` is blocked while LIVE.
    - Stop all result text on the 500k page: `stop_all` shows "all tests stopped. No frame was sent."; `stop_all_and_off` shows "the 500k OFF stop frame was queued".
    - Status JSON flags are quoted strings (`"true"`/`"false"`), not JSON booleans: `bussesOk`, `roomFresh`, `liveMode`, `debugMode`, `mcpListening`, `mcpFiltered`, `heatTestRunning`, `stopping`, `mcpTestActive`, `mcpTestOk`, `lastTestOk`, `cool`, `coolSim`. The pages compare `=== 'true'`. (Fixed in `57f46bf`; before that, gating, LIVE badge, fresh/STALE display and the Debug button state were broken.)
    - 250k page "Last 250k Frame" shows `<n>s ago` or `never` (`last250RxMs` is an age in ms; fixed in `ea5fc3f`).
    - Settings page: one Debug toggle (`#dbgToggle`). Yellow "Turn debug off" when ON, green "Turn debug on" when OFF, state from `debugMode`.
13. **"No frame ACK" (2026-12-24, commit `c6199f8`):** see the ACK RULE above. Implementation: `pumpTx()` ACK check, `g_noAckSeq`, `g_noAckLatched`, status field `noAckSeq`, serial line `[NO ACK] ...`, 500k page modal `#noAckModal`. Serial test on C3 bench (no heater): `wake500` → `[TEST WAKE500] OK: queued 0x60D wakeup frame (heartbeat).` then `[NO ACK] Frame 0x60D (0x60D) was sent but NOT acknowledged on the 500k bus.` once, `stop_all` OK. The browser popup was confirmed by the user ("looks good") on 2026-12-24.

### Checked older UI notes — already implemented (v5, identical to Kilo)

- Settings page: Debug toggle on `/settings` is in NVS (`PREFS_KEY_DEBUG`), default ON, page sends `Cache-Control: no-store`.
- Bridge page: GO LIVE is after Home/Back in the markup and wraps below them in the sticky header.
- 250k page: both `listen250kf` (filtered) and `listen250k` (accept-all) buttons are present.

### Compile and bench results (local PC)

Latest builds (2026-12-24, after 250k loss/timeout rules): S3 PASS 1055699 bytes (80%), RAM 62324 (19%); C3 PASS 1157053 bytes (88%), RAM 53632 (16%). NOT flashed. Old sizes from earlier commits are kept below.

**Rule review changes in `Buffy-bridge.ino` (2026-12-24, user decisions from rule review; not flashed, not tested on hardware):**
- Persistent error log: NVS namespace `elog`, one blob key `log`, up to 100 entries (`ErrorLogEntry`: id, count, boot, firstUpS, lastUpS, 24-byte detail). `errorLogBegin()` runs in `setup()` after `loadLiveState()`, loads the old log, increments the persisted boot number, saves. `logError(id, detail)` rate-limits each id to 60 s; same id later bumps count + last timestamp on the same entry; FIFO drops oldest when full. Serial `errlog`, `errclear`; HTTP `GET /api/errlog`. Hooks: setpoint out of range (`ERR_SETPOINT_RANGE`), heater fault stop (`ERR_HEATER_FAULT`), 250k loss (`ERR_250K_LOST`), 500k issue (`ERR_500K_ISSUE`), `addError()` (`ERR_OTHER`). Boot line `[ERRLOG] Ready: ...`.
- Setpoint range: EasyStart Pro air heat range 57-97 F / raw 140-360. `fahrenheitToHeaterSetpointRaw()` clamps raw to 140..360. `updateFireflySetpoint()` compares against the raw Firefly value (`g_fireflyRequestedSetpointF`), clamps out-of-range to 57/97 F, logs `Firefly XF, using YF`, and keeps the clamped value as valid (`g_fireflySetpointF`). `test_heat` arg clamps and logs `Test XF, using YF`; 500k page input min/max = 57/97.
- Setpoint 30 s hold (`serviceFireflyHolds()`, called in `loop()` before `serviceLiveIssues()`): only when LIVE, thermostat fresh, Firefly mode HEAT. Old setpoint `g_activeSetpointF` stays in use; heating continues with old setpoint; if not heating yet it stays OFF. On steady 30 s, adopt `g_pendingSetpointF`; if HEAT was on, force `g_liveHeatOn=false` and start the 12 s OFF gap, then HEAT with new value. Setpoint changes while Firefly OFF/cooling/not LIVE only update values; no timer.
- Firefly OFF 15 s settle (`OFF_SETTLE_MS`): on HEAT -> OFF transition in LIVE, keep old frame behavior for 15 s (`g_offHoldActive`, effective mode HEAT in `liveBridgeWantsHeat()`). Return to HEAT inside 15 s cancels it. Cooling/stale still turn heat off at once. `settleRemS` uses off/setpoint hold timers.
- Heat-test stop: `stop_all` when `phase == Running && g_heatTestRunning && !g_liveMode` calls `beginStopping("operator stop all")` instead of clearing TX. No-heat tests still stop with no frame. Removed `stopModal` and `stopAllAnswer` from 250k and 500k pages; `stopAll()` just sends `stop_all`.
- Heat test room ambient check (point 5, 2026-12-24): test already ignores Firefly mode and setpoint (uses `g_heatSetpointRaw` from the test window/command and `g_fireflyRoomRaw`). Added `TEST_HEAT_ROOM_LOST_MS = 15000UL` (about 3 missed ambient frames at the ~5 s Firefly ambient rate). In `serviceSafety()` while `phase == Running && !g_liveMode && g_heatTestRunning`, if room is invalid or older than 15 s: `beginStopping("Firefly room ambient missing (about 3 frames in a row)")` (OFF until idle), sets `g_testWarnMsg`, increments `g_testWarnSeq`, logs `ERR_TEST_ROOM_LOST`. `/api/status` adds `testWarnSeq` and `testWarn` (JSON buffer raised to 4608). `/test-500k` adds `#testWarnModal` with `#testWarnText` and shows it when `testWarnSeq` changes.
- GO LIVE during heat test (point 7, 2026-12-24): new `g_pendingLiveAfterTestStop`. In `golive`, if `!g_liveMode && phase == Running && g_heatTestRunning`, set the flag, call `beginStopping("GO LIVE request: stop heat test first")` (normal OFF-until-idle), leave serial `ok=1`, return without touching MCP/TWAI. In `serviceSafety()` Stopping completion (idle or 7 min timeout), if flag set call `startPendingLive()`: re-init MCP2515 + TWAI, clear tests, `startLiveRun(false)`, save LIVE, log `[LIVE] Pending LIVE started after heat test stop.` Flag is cleared by pause/stop, stop_all, test_off, startForceOff, and startLiveRun. Status JSON adds `livePending`. UI: `goLiveModal` on Home, Bridge, 250k and 500k pages; GO LIVE buttons call `requestGoLive()`, which opens the popup if `heatTestRunning` is true (Cancel / Stop heat test, then LIVE pending); `goLiveTestStop()` sends `golive`. Bridge page shows `LIVE PENDING - TEST STOP` / `LIVE PENDING` badges and disables the GO LIVE button while pending.
- Heat-test OEM start traffic (point 8, 2026-12-24): `test_heat` and serial `HEAT` (`mcpStartHeat`) now clear the queue via `startTestHeaterTraffic(now)`. If the 500k bus is quiet (`g_500kBusLastMs` 2 s ago, no fresh 0x2C4 in 2 s, no test burst in 2 s), it starts the same 87 ms 0x60D burst (`serviceTestWakeBurst()` in `servicePeriodic`, using `sendLiveWakeBurstFrame()`). The config set is sent as 4 groups (5, 5, 4, 4 frames) 150 ms apart from `LIVE_INIT_DELAY_MS` (2 s) after test start via `g_testInitGroupIdx` / `queueTestInitGroup()`; `mcpStartHeat` no longer dumps all 18 frames at once. Logs `[TEST] Quiet bus: start 87 ms 0x60D wake burst like OEM.` and `[TEST] Wake burst done: N frames in M ms.`
- 250k LIVE supervision rewrite (2026-12-24, user decision): `g_fireflyDgnLastMs` set in `processFireflyMcpMessage` for any of the 6 Firefly DGNs; `g_any250LastMs` set in `pollFireflyMcp2515` for any frame read (even standard/foreign). 250k loss no longer holds 500k TX (`holdNow = hold500` only; `canTx = !hold500`). Wait before acting: `LIVE_250K_START_WAIT_MS` 60 s if no Firefly since GO LIVE, `LIVE_250K_LOSS_WAIT_MS` 30 s if frames stopped. Then `serviceLiveIssues()` switches MCP2515 with `mcpInitOn(*can, false)` (accept-all, filters off) for `LIVE_250K_ACCEPT_ALL_MS` 12 s; restores with `mcpInitOn(*can, true)`. Any frame in window (`g_any250LastMs >= test start`) -> log `ERR_250K_ANY_FRAMES`, wait `LIVE_250K_ANY_WAIT_MS` 60 s before retest. No frames -> log `ERR_250K_NO_FRAMES`, set `g_250StopHeat = true` (forces `liveBridgeWantsHeat()` false so LIVE sends OFF until idle), retest every 60 s. Firefly frame returns -> restore filter, log `ERR_250K_RESTORED`, clear stop, 30 s HEAT delay. MCP not ready retries every 5 s; after the same 60/30 s wait sets issue and `g_250StopHeat`. Ambient: `ROOM_TIMEOUT_MS` 60 s; `controlRoomUsable()` lets LIVE use last known room value up to 60 s (heat command, `liveRoomWord`), logs `ERR_ROOM_GRACE` then `ERR_ROOM_TIMEOUT`. `THERMOSTAT_STALE_MS` raised 30 s -> 120 s; logs `ERR_THERMOSTAT_TIMEOUT`. New error-log ids 7..13 (names in `errorLogName()`). Sleep treats `g_250StopHeat` as no heat request.
- Docs updated: `BRIDGE_RULES.md` Rules 3, 5, 6, 9, 14, 15, 18, new Rule 20, status/decisions; this file.
- 2026-12-25 serial test update (built OK: S3 1059035 bytes 80%, RAM 62516 19%; C3 1160357 bytes 88%, RAM 53824 16%; NOT flashed yet, needs user OK): firmware `help` now lists all current commands (DEBUG, SELFTEST, ERRLOG/ERRCLEAR, LISTEN250KF/250K, MCP LOOPBACK, STOP_ALL, STOP_ALL_AND_OFF, HB500/WAKE500, TEST_OFF, SEND_OFF, FORCE_OFF, FORCE_OFF_STOP, TEST_HEAT, TEMP-ONLY-BRIDGE, TEST COOL, GO LIVE, PAUSE, OFF, HELLO/HEAT, NEXT/PREV, CLEAR, RESET). New `SELFTEST` command checks clamp limits and rule timer constants (no TX, no state change). `STATUS` adds `ffSpReq`, `ffSpOor`, `livePending`, `liveSleep`, `testWarnSeq`, `mcpListening`, `mcpFiltered`. New `Buffy-bridge/test_serial.ps1` automates serial tests on COM5: version, DEBUG ON/OFF gate (restores ON), help list, SELFTEST, status fields, ERRLOG read (/optional ERRCLEAR), FRAMES/CLEAR, TEST COOL on/off + status, NEXT/PREV/RESET, unknown command, TEST HEAT blocked with no heater, MCP loopback, LISTEN250KF -> LISTEN250K accept-all -> STOP_ALL no frame. Optional `-IncludeMcpTest` (15 s), `-IncludeTx` (hb500/wake500/test_off), `-ClearErrLog`. Default run sends no CAN frames.
- 2026-12-25 UI change (built OK: S3 1056379 bytes 80%, RAM 62516 19%; C3 1157677 bytes 88%, RAM 53824 16%; flashed to ESP32-S3 on COM5 2026-12-25 (upload ok, hash verified; boot serial answers); UI not viewed): Bridge page and 250k page Setpoint stat fields (existing fields, no new row) now show `Firefly <value> °F -> using <used> °F` with the out-of-range Firefly value in red. In-range values show as before. Status JSON adds `ffSpFireflyF` and `ffSpOor`; `ffSpF` is still the used value. JSON buffer raised to 4800. TODO 3 note added: check my own OEM EasyStart Pro min/max setpoint, because user thought it goes below 57 F; capture 0x54 if so before changing the clamp.
- TODO notes expanded in `BRIDGE_RULES.md` (2026-12-24, docs only): TODO 1 heater cold power-up/fault 4 with power-wiring limit (heater powers controller; no test without bench supply or rewiring; captures show no fault 4 on normal power-up/hot-plug; keep show-issue, no fan). TODO 2 0x62/0x63 setting test steps (unplug/replug EasyStart Pro while heater stays powered per file 1305; settings order: F/C units, preset run time/timer, temperature offset, sensor/zone, heat level/fan/mode; compare with round 1 `0x62=12 00 00 00 00 00 01 F1`, `0x63=32 01 01`; fixed values stay if no setting changes them). New TODO 3: tell Firefly when setpoint is clamped (no 250k TX path yet; web warning idea; not a safety issue).
- Rules doc refactor (2026-12-24, docs only, no code change): `BRIDGE_RULES.md` is now the single rules doc. Fixed stale conflicts: wake burst vs "no burst" in Rule 10, Test OFF sends OFF probe (Rule 15), stale data grace vs 15 s OFF settle (Rule 5), room last-value use 20-60 s in Rule 4, 250k loss no longer holds TX immediately (Rule 18 and old decision marked superseded), OFF safety vs settle (Rule 8), HELLO sends config set, LIVE first-frame wait 60 s, TODO 2 heartbeat identity/change 8 status.

**Round 1 OEM changes in `Buffy-bridge.ino` (2026-12-24, user approved 1 to 5; not flashed):**
- Heartbeat: LIVE + queued heartbeat now `0D 10 79 AC 0A 20 70 00`. After GO LIVE into a silent heater, LIVE sends the cold-start handshake `10 78` 4.0 s -> `11 78` 6.1 s -> `11 79` 1.8 s -> `10 79` (if heater heard in last 5 s, starts `10 79`).
- Command flags: shared `heaterFlag0/1()`: HEAT `09 05`; OFF `08 00` after the first HEAT, else `00 00`. Latch `g_cmdRunLatch` clears at GO LIVE. Used by LIVE and queued paths.
- Config set `kInitBurst`: round 1 order `062,063,066,06D,10A,05C,05D,05E,05F,060,061,064,067..06C`; 0x62 = `12 00 00 00 00 00 01 F1`; 0x63 = `32 01 01 00 00 00 00 00`.
- Config set timing: 4 groups 150 ms apart starting `LIVE_INIT_DELAY_MS` (2000 ms) after GO LIVE / restored LIVE only. Wake attempts no longer send init groups; wake is normal heartbeat + OFF; 60 s wake issue timer kept. Removed unused wake burst vars/constants (`WAKE_GROUPS`, `WAKE_RETRY_MS`).
- Idle sleep `serviceLiveSleep()`: in LIVE, when not asking for HEAT and heater is plain idle or silent/unknown, config set done, no hold/wake/force-off, 10 s (`LIVE_IDLE_SLEEP_MS`) -> `g_liveSleeping = true`, `serviceLiveTx()` sends nothing; 250k listening stays on; TX resumes at once when Firefly asks HEAT (scheduler re-inits). Heater-lost does not fire in sleep. Status JSON has `liveSleep`. Serial logs `[LIVE] Idle sleep: ...` / `[LIVE] Idle sleep ended. ...`.
- Change 6 (applied): wake answer and cold-start heartbeat check need fresh 0x2C4 status; 0x625-only boot flood ignored (`heaterStatusHeard()`, used in `serviceLiveIssues()` and `startLiveRun()`). `heaterHeard()` removed.
- Change 7 (applied, best guess to match OEM): status burst first at 0.1 s (`STATUS_FIRST_BURST_US`), period 38.5 s (`STATUS_BURST_MS`), room word latched at burst start in `g_latchedRoomRaw` and used for 054 and 065 via `liveRoomWord()`; stale Firefly room still sends `FE FF`.
- Change 8 (applied, user approved: time based, not frame count): after the 500k bus was quiet for 2 s (`BUS_QUIET_MS`, no RX or TX) and no fresh 0x2C4 in 2 s, LIVE sends 0x60D flat out for 87 ms (`LIVE_WAKE_BURST_US`) whenever it starts to send on a quiet bus: GO LIVE, wake from idle sleep, or after a 250k bus hold clears (2 s anti-repeat guard on `g_wakeBurstStartMs`). The heater knows nothing about the 250k side; it only sees the 500k bus. OEM shape: 327 frames in 86.5 to 86.9 ms at wire speed, then 054-057 + 065 at once, heartbeat 10 ms later, next group +120 ms (matches OEM tail). Implementation: `sendLiveWakeBurstFrame()` (non-blocking `twai_transmit(...,0)`, max 16 per loop pass, no failure count), `g_wakeBurstActive` handled in `serviceLiveTx()`; at 87 ms drop un-ACKed frames with `twai_clear_transmit_queue()` and log `[LIVE] Wake burst done: N frames in M ms`. No burst when heater awake (1324). Not flashed, not tested on hardware. Still not copied: the one 313-frame 065 flood (looks like a controller glitch).
- Fan-only `09 02` left out on purpose.
- Docs updated: `BRIDGE_RULES.md` Rules 4, 10, 18, TODO 2 note; `OEM_DIFFERENCES.md` A1, A2, A4, A5, A8, F1-F5, new section G; `CAPTURE_ANALYSIS_ROUND1.md` status.
- Still to do: user review of 6-8 and round 2 capture plan; then ask before flashing S3 and run live captures.

Earlier builds (2026-12-24, branch tip code):
- **ESP32-C3 compile PASSED:** FQBN `esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashSize=4M,UploadSpeed=115200`. Size 1119441 bytes (85% flash), RAM 40416 bytes (12%). Flashed on the C3 bench board (COM3) after user approval at commit `c6199f8`; serial checks passed (`KILOVER`, `listen250kf`, `stop_all`, `mcp_test`, `mcp_loopback`, `wake500` with `[NO ACK]`).
- **ESP32-S3 compile PASSED:** FQBN `esp32:esp32:esp32s3:CDCOnBoot=cdc,USBMode=hwcdc,FlashSize=4M,PSRAM=enabled,UploadSpeed=115200`. Size 1021535 bytes (77% flash), RAM 49084 bytes (14%). **Not flashed** — no S3 board on this PC (COM3 board is an ESP32-C3; an S3 image fails with "This chip is ESP32-C3, not ESP32-S3").

Older bench history (C3, no CAN traffic):
- `listen250kf` → `[MCP FILTER] DGNS mask=0x03FFFF00 dgns=1FFE2,1FF9C,1FEF9,1FFE0,1FFE3,1FFF9 PASS`, `[MCP MODE] NORMAL (RX-only, filters active) at 100000 Hz SPI`, `[MCP init-OK] CANSTAT=0x00 ... EFLG=0x00`, `ok=1`; `[LISTEN250KF] OK: listening on 250k for Firefly IDs only (rx250=0)`.
- `listen250k` → `[MCP FILTER] ACCEPT-ALL masks=0 PASS`, NORMAL at 100000 Hz SPI, `ok=1`.
- `mcp_loopback` → `[MCP LOOPBACK] PASS: frame sent and received back (id=0x99FFE098 data=DEADBEEF)`, `ok=1`.
- `mcp_test` (15 s) → `[MCP DIAG] comms=rw@100000`, repeated `[MCP TEST] OK` with filter PASS and NORMAL mode. During `mcp_test`, `mcp_loopback` replies `[MCP LOOPBACK] Blocked: MCP test is running. Wait for it to finish.`; `stop_all` cancels it (`Stopped by user.`).
- `stop_all` → `[STOP ALL] OK: stopped all tests and listening.` (or "nothing was running").
- UI fixes (commit `4a37f81`) serial check: `KILOVER`, `listen250kf`, `stop_all`, `mcp_test` start + `stop_all`, `mcp_loopback` PASS.
- Boolean/status fixes + 250k Last Frame fix (`57f46bf`, `ea5fc3f`): serial re-check passed (one serial command in the script had a typo `nnstop_all` → Unknown command; not a firmware fault).

### NOT verified yet

- Everything on the **ESP32-S3** and on a **live CAN bus**: real Firefly traffic decode in the UI (ambient ~41 F, setpoint ~66 F, mode OFF/HEAT, no invalid sensor reading), filter blocking of foreign IDs on a live bus, `MCP Bus Errors (EFLG)` and the `!` flag → `/mcp-safety`.
- LIVE follow behavior on the real heater/thermostat (HEAT only on Firefly HEAT, 12 s OFF dwell, 30 s setpoint settle, cooling override, rate limits).
- Any **500k TX ACK-present case** on a real heater (bench has no heater, so ACK pops always). What a real heater replies to `wake500`/`send_off`/`test_heat` is not yet seen.
- Browser pass over all pages from the user's phone/PC while connected to the bridge AP: button gating during MCP test, Stop all popup Yes/No while live heat runs, stopped-sequence blocking, Heat OFF during live heat, Settings Debug toggle colors, `/mcp-safety` rendering.
- **Safety stop path:** the 90 s no-HEATING stop and the "stop sequence in progress" guard need a real heater/status feed (untested).
- S3-specific: USB CDC serial port behavior, PSRAM setting, AP start, pin mapping on the actual S3 board.

**LIVE Force OFF popup (2026-12-24, not flashed):** On the Bridge page, FORCE HEATER OFF while LIVE opens `forceOffLiveModal` with three choices: **Stop LIVE and then send OFF** (new command `force_off_stop`: clears LIVE state, saves live off, resets 250k to passive, then `startForceOff()`), **Continue LIVE - send OFF** (`force_off`: keeps LIVE; normal bridging resumes after idle, HEAT delayed 30 s), **Cancel** (no frame). Not LIVE keeps the old warning popup (`forceOffModal`, Cancel / Yes - FORCE OFF). `openForceOffConfirm()` reads `/api/status` to pick the popup. UI not viewed in a browser yet.

## 2. Get this on a new PC / desktop app

```powershell
git fetch origin
git switch -c buffy-v6 --track origin/buffy-v6
# or: git switch -c buffy-v6 --track origin/freebuff/31b9e05d17e70916e3848f19
```

If the repo already exists locally:

```powershell
git status --short --branch
git fetch origin
git switch buffy-v6
git pull --ff-only origin buffy-v6
```

Then install/open the Arduino toolchain on that PC:
- Arduino IDE with board package **esp32 by Espressif** (core 3.3.12 or newer; board list shows `esp32:esp32`).
- Library **autowp/autowp-mcp2515@1.3.1**.
- Open `Buffy-bridge/Buffy-bridge.ino` (keep folder and sketch name).
- Arduino CLI path on this PC: `C:\Program Files\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe`.

Before pushing from a PC: commit and push, and **update this file first**. Use **Joe <0415joeinaustin@austinlakes.com>** only if Git complains about a missing identity. Never store credentials in the repo.

## 3. Files that matter

- `Buffy-bridge/Buffy-bridge.ino` — active sketch (all web pages embedded as `PROGMEM` raw literals: `HOME_HTML`, `BRIDGE_HTML`, `TEST_250K_HTML`, `TEST_500K_HTML`, `SETTINGS_HTML`, `MCP_SAFETY_HTML`, `DEBUG_HTML`).
- `Buffy-bridge/README.md` — build, architecture, filter history, v6 changes, safety page notes.
- `Buffy-bridge/BUILD_ESP32S3.md`, `Buffy-bridge/.gitignore`, `Buffy-bridge/mockups/*.html`, `Buffy-bridge/CHATGPT-Bridge-ESP32S3-stability.v1` — copied from Kilo; mockups are static previews, not served by the device.
- `COMPUTER_TRANSFER_BUFFY.md` — this handoff file.
- `BRIDGE_RULES.md` — compiled bridge rules and operating notes from the earlier projects, with the Buffy v6 status table and open gaps (see section 5b, added 2026-12-24).
- `OEM_DIFFERENCES.md` — every known difference between the OEM captures and the bridge now, grouped as possible problems (frame contents, timing, intentional rules, test modes, bridge internals). Created 2026-12-24.
- `CAPTURE_PLAN.md` — clean 500k capture plan for the DSD SH-C30G adapter with diCAN as the main path (wiring, termination, listen-only, capture list for bridge/OEM/TODO 2, checks, and USB timing limits). Plain text copy: `CAPTURE_PLAN.txt`. Last updated 2026-12-24 (diCAN settings: New session, 500000, Listen only if offered, Stream with empty filter, Record, Stop, Export CSV/TRC; one 10 s test capture first).
- `CAPTURE_ANALYSIS_ROUND1.md` — file-by-file analysis of the 5 OEM-only captures in `EsparWebController/captures/shc30g/` (2026-12-24, SH-C30G + diCAN). No code changed yet.
- `CAPTURE_PLAN_ROUND2.md` / `CAPTURE_PLAN_ROUND2.txt` — round 2 OEM capture plan from the open questions (startup 0x62/0x63 repeatability, idle sleep/tap wake, heat/fan OFF, setpoint change, heater power-up + plug-in).

### Round 1 OEM captures: proposed code changes (NOT applied yet, waiting for user decision)

1. Heartbeat identity `0D 10 79 AC 0A 20 70 00` (steady OEM) instead of `...82 B6 09...`; optional cold-start `10 78` 4 s, `11 78` 6.1 s, `11 79` 1.8 s, `10 79`.
2. HEAT flags `09 05`; OFF flags `08 00` after first HEAT, else `00 00`.
3. Config set: 0x62 `12 00 00 00 00 00 01 F1`, 0x63 `32 01 01 ...`, 01 order (`062,063,066,06D,10A,05C...`), sent 4 groups 150 ms apart about 2 s after GO LIVE.
4. Do not send config set on wake attempts; normal 60D + 054 OFF wakes the heater in 0.1-0.2 s.
5. OEM controller sleeps when idle (stops all 500k TX); bridge LIVE never sleeps. Decision needed: keep always-on or add idle sleep.
6. Small fix: do not let the heater 625-only cold-boot flood clear wake state (require fresh 0x2C4).
7. Optional: first 0x65 burst 0.1 s after GO LIVE, period 38.5 s, latch room word at burst.
8. Do not copy OEM 328-frame 60D wake burst or 313-frame 065 flood unless live test shows a need.

Captures are committed under `EsparWebController/captures/shc30g/`. Only doc changes; no build needed; board still not flashed.
- Reference only (do not edit for Buffy): `Kilo-bridge-2ndtry/`, `COMPUTER_TRANSFER.md`, `EsparWebController/captures/firefly250kheat70heat75offheat.asc`, `fireflybridge_twai_web/heater_control_core.h`, `fireflybridge/capturesandanalysis/Claudeheatframesummary.txt`.
- `serial_capture.ps1`, `check_marker.ps1` (repo root, this PC) — PowerShell serial helpers at COM3 115200. `serial_capture.ps1 -Port COM3 -WaitMs <ms> -Commands "cmd1`ncmd2"`; `check_marker.ps1` resets the board via DTR.

## 4. Hardware facts

- 250k Firefly bus: MCP2515 on SPI, pins CS=10, INT=1, SCK=4, MISO=5, MOSI=6, through a TXS0108E level shifter. Crystal assumed 8 MHz (`CAN_CRYSTAL` / `MCP_8MHZ`); a 16 MHz crystal would make the bitrate wrong.
- 500k heater bus: ESP32 TWAI internal, TX=7, RX=3 via SN65HVD230, normal mode, accept-all.
- MCP2515 Normal mode on 250k: ACKs valid frames and can send error frames if it sees a bad frame. It sends no data frames. Listen-Only mode is fully silent (no ACK, no error frames) but bypasses filters; it is not used for the filtered path because unfiltered listening floods RX buffers.
- CAN ACK: every receiver ACKs every error-free frame on the same bit; multiple ACKs do not conflict. Our ACK cannot make the real target miss a frame. It can hide that a missing/failed target did not receive the frame, so the sender may not retry. On a live bus the 500k ACK check expects the heater (or another node) to ACK; if nothing answers, the "No frame ACK" popup appears while the frame is still sent.
- Pin mapping is the same in the sketch for C3 and S3; verify it matches the S3 board wiring in use.
- NVS: Live state is saved (`PREFS_KEY_LIVE`). If an S3 was left LIVE before flashing/reset, it boots back into LIVE. Check status and press STOP LIVE before tests.

## 5. Flash and verify on the device (Arduino IDE or CLI)

1. Close every serial monitor/script first (open COM port gives `Access to the port 'COMx' is denied`).
2. Open `Buffy-bridge/Buffy-bridge.ino` in Arduino IDE.
3. Board **ESP32S3 Dev Module**, **USB CDC On Boot: Enabled**, USB Mode Hardware CDC and JTAG, Flash 4MB, PSRAM QSPI PSRAM, upload speed 115200. (CLI FQBN: `esp32:esp32:esp32s3:CDCOnBoot=cdc,USBMode=hwcdc,FlashSize=4M,PSRAM=enabled,UploadSpeed=115200`.)
4. Compile first. Latest compile passed for S3 (77% flash) and C3 (85% flash). If errors appear on the new PC (different core version), report the exact errors.
5. **Ask the user before flashing.** After approval: flash, then open one serial monitor at 115200.
6. Confirm the marker: `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`.
7. Test `/test-250k` (or serial):
   - `listen250kf`: expect `[MCP FILTER] DGNS mask=0x03FFFF00 dgns=1FFE2,1FF9C,1FEF9,1FFE0,1FFE3,1FFF9 PASS`, `[MCP MODE] NORMAL (RX-only, filters active) at <n> Hz SPI`, and `[LISTEN250KF] id=... dgn=...` lines only for Firefly DGNs.
   - If `[MCP FILTER] ... FAIL` or `[MCP INIT] ... filter config FAILED`: copy the `MASK/RXF byte got/expected` lines and CANSTAT values.
   - `STATUS`: `rx250` rises; `roomF` is real (about 41 F on the bench capture); `last250kId` is never a foreign ID such as `0x18FF968E`; `MCP Bus Errors (EFLG)` stays 0 on a clean bus; RX overflows stay low/0.
   - `listen250k`: expect `[MCP FILTER] ACCEPT-ALL masks=0 PASS` and all bus IDs (`[LISTEN250K]`), to compare. Then `stop_all`.
   - `mcp_loopback`: uses extended ID `0x19FFE098` (passes the filter) and should PASS; it is blocked when LIVE.
   - `mcp_test`: 15 s init/recovery test; blocked when LIVE. While it runs, check `/test-250k` buttons grey out; `stop_all` cancels it.
8. Live test on the S3: see the S3 live bus test plan below.
9. Check web pages from a device joined to the bridge AP (`http://192.168.4.1`): `/`, `/bridge`, `/test-250k`, `/test-500k`, `/settings`, `/mcp-safety`, and the `!` flag next to MCP Bus Errors opening `/mcp-safety`.
10. If a foreign ID passes `listen250kf`, or compile fails, copy exact serial/IDE output into this file.

### S3 live bus test plan (next session)

Do these in order, and stop if any check fails. Record results in this file, then commit and push.

1. **Setup:** pull the branch on the new PC; compile for S3; ask before flashing. Board wiring: 250k MCP2515 (CS10, INT1, SCK4, MISO5, MOSI6, TXS0108E, 8 MHz crystal), 500k TWAI (TX7, RX3, SN65HVD230), common ground, proper bus termination, short stub.
2. **Boot check (heater OFF first):** after flash/reset, serial shows `KILOVER v6 ...`. Check `STATUS` / Home page: if it booted LIVE from saved NVS, press **STOP LIVE** first. Bridge must be IDLE before tests.
3. **250k filter test on live Firefly bus:** `listen250kf` → `[MCP FILTER] ... PASS`, `NORMAL` mode. Watch lines: only Firefly DGNs (`1FFE2, 1FF9C, 1FEF9, 1FFE0, 1FFE3, 1FFF9`); no foreign IDs. `stop_all`.
4. **250k accept-all compare:** `listen250k` for 10–20 s; note foreign IDs (e.g. `0x18FF968E`) appear; `stop_all`. `listen250kf` again and confirm those IDs are gone.
5. **Decode check:** with `listen250kf` / `GO LIVE` not running heat, read `/bridge` or `/test-250k`: ambient (Firefly ambient ~41 F in the reference capture), setpoint (~66 F), mode matches the real thermostat (OFF/HEAT), no invalid sensor value; `MCP Bus Errors (EFLG)` stays 0; RX overflows low.
6. **Loopback and self-test:** `mcp_loopback` → PASS. `mcp_test` → OK attempts; while running, `/test-250k` other buttons grey out; press Stop all → test says stopped. Check loopback is blocked while `mcp_test` runs (serial or UI).
7. **Browser pass:** join the bridge AP and open every page. Check result boxes show PASS/FAIL for every button; Settings Debug toggle is yellow "Turn debug off" when ON and green "Turn debug on" when OFF; `/mcp-safety` renders; `!` flag opens it.
8. **500k with heater connected (heater may be powered, use tests only):**
   - `Send heartbeat wakeup` (`wake500`): frame 0x60D sent. With the heater bus powered and ACK present, no "No frame ACK" popup should appear and `[NO ACK]` must not print. If the heater is disconnected, the popup must appear and the frame must still be sent.
   - `Heat OFF` (`send_off`): 0x54 OFF + config group. Heater should go to OFF/IDLE. Watch the heater response frames in `/test-500k` sent/received lists.
   - `Test Live HEAT`: only when heater is plain IDLE and ambient is fresh (90 s no-HEATING safety stop applies). While running, only Stop all and Heat OFF are enabled; Heat OFF sends the stop frame and enters the stop sequence (only Stop all stays enabled; other commands blocked with "a stop (OFF) sequence is in progress" until IDLE).
   - `Stop all` while live heat runs: popup "Do you want to send a stop (OFF) frame too?" Yes → sends OFF and stops; No → stops without a frame (heater may keep its state). Then check the last result text ("No frame was sent" vs "stop frame was queued").
   - `Temp-Only Bridge`: forwards ambient only (0x54 temp bytes); no heat starts.
9. **LIVE bridge test with the real thermostat:** GO LIVE. Verify: HEAT only when the Firefly thermostat mode is HEAT; OFF dwell 12 s before HEAT; setpoint settle 30 s; cooling overrides; rate limits (15 s min, 2 changes/min). Change the thermostat mode OFF ↔ HEAT and watch the heater follow. STOP LIVE/PAUSE returns to passive listen; after STOP LIVE, test buttons must work again (until LIVE, all test buttons disabled).
10. **Record** every result (PASS/FAIL, serial lines, anything odd) in this file before pushing.

Safety reminders on a live bus: keep Stop all / STOP LIVE within reach; never leave `test_heat` running unattended; the TX RULE and ACK RULE stay in force; `stop_all` never sends a frame. If an agent runs the next session, it must still ask the user before flashing.

## 6. Web and serial reference

- `/` Home; `/bridge` Bridge UI; `/test-250k` 250k test + listen + MCP test/loopback + Stop all; `/test-500k` 500k tests + Stop all + Heat OFF; `/settings` AP + Debug toggle; `/mcp-safety` bus safety page; `/debug` debug page.
- `/api/status` JSON includes `phase`, `phaseName`, `bussesOk`, `rx250`, `rx500`, `tx500`, `txFailed`, `twaiMiss`, `twaiErr`, `rxOverflows`, `ffMode`, `ffSpF`, `hasSetpoint`, `roomF`, `roomFresh`, `hasRoom`, `hasThermostat`, `liveMode`, `debugMode`, `mcpListening`, `mcpFiltered`, `heatTestRunning`, `stopping`, `mcpTest*`, `lastTestCmd`, `lastTestOk`, `ageTestMs`, `settleRemS`, `cool`, `coolSim`, `noAckSeq`, `frames`, `txFrames`, `rxFrames`, `msg`, etc. Flag fields are `"true"`/`"false"` strings.
- Stats ages (2026-12-24 audit fix): every timestamp is now sent as an age in ms, computed on the device: `ageThermostatMs`, `ageSetpointMs`, `ageRoomMs`, `age250Ms`, `last250Id`, `ageHeaterStatusMs`, `ageHeaterAliveMs`, `age500RxMs`, `age500TxMs`, `ageTestMs`. Value `-1` means "never seen since boot". Pages must NOT use `Date.now() - deviceMs`; device `millis()` is not a wall-clock time (old bug gave huge ages). Pages show value always plus age (e.g. `62.2 °F (3 s ago)`); `FRESH`/`STALE` is only an extra tag, and `STALE` no longer hides the value. `no data yet` is shown when a value was never received. `ffMode`/`ffSpF` are only valid when `hasThermostat`/`hasSetpoint` are `true`. `rx500` counts heater frames only (0x2C4 status, 0x625 alive); `twaiMiss`/`twaiErr` are 500k TWAI counters and are shown under the 500k side only. `test_heat` uses its own `g_heatSetpointF` and no longer overwrites the Firefly setpoint. Zone cooling expires after 30 s without thermostat frames. Serial `STATUS` adds an `agesMs ...` line.
- S3 250k bus diagnostic (2026-12-24): kept OUT of the bridge ino. Separate project `S3_250k_Bus_Test/S3_250k_Bus_Test.ino` (ESP32-S3, same pins/crystal as the bridge, RX only on the bus). Serial commands at 115200: `LISTEN [kbps]`, `LO [kbps]` (listen-only), `STAT` (counters + MCP registers), `MON` (6 s CANINTF/EFLG/TEC/REC watch), `SCAN` (try 125k/250k/500k/1M, 2 s each), `ALLSCAN` (every MCP2515 bitrate 5k..1M, 1 s each), `PINS` (6 s edge check on TWAI RX/TX GPIO3/GPIO7), `LOOP` (internal loopback), `VERBOSE ON/OFF`, `QUIET`. Test note: opening the COM port with DTR resets the S3, so keep one serial session open for listen/status.
- S3 test-system check (2026-12-24, COM5, trace generator on the 250k bus): bridge MCP self-test PASS (59/59), loopback PASS, filter PASS. With listen active in one open session: `rx250=0`, all ages `-1`. Raw monitor over 6 s: CANINTF=0x00, EFLG=0x00, TEC=0, REC=0 — the MCP2515 sees a completely silent bus (no frames, no error frames, no noise). So no signal reaches the S3's 250k transceiver; check generator TX, CANH/CANL + GND wiring, transceiver power and the second 120 ohm terminator. Use `S3_250k_Bus_Test` for all further 250k bus tests. Extra results from the test sketch: `SCAN` and `ALLSCAN` found 0 frames at every supported bitrate (83.3k/95k are not supported with an 8 MHz crystal); `PINS` saw 0 edges on GPIO3 (TWAI RX, idle high 6000/6000) and GPIO7 high; `LOOP` PASS. So the generator signal is not reaching the S3 on the MCP 250k bus or on the heater-bus pins.
- `/api/action?cmd=<cmd>` (POST) dispatches to `processBridgeCmd(cmd, "web")`; `mcp_loopback` and `kilover` are handled directly. Reply JSON `{ok, msg}`. Commands include `golive`, `pause`, `stop_all`, `stop_all_and_off`, `mcp_test`, `mcp_loopback`, `listen250k`, `listen250kf`, `send_off`, `wake500`, `test_heat [F]`, `temp-only-bridge`, `debug on/off`.
- Serial commands: `DEBUG ON/OFF`, `STATUS`, `FRAMES 250K`, `FRAMES RX`, `GO LIVE`/`GOLIVE`, `PAUSE`/`STOP`, `MCP TEST`/`mcp_test`, `mcp_loopback`, `HELLO`, `HEAT`, `OFF`, `test_off`, `test_heat`, `TEST COOL ON/OFF`, `hb500`, `wake500`, `stop_all`/`stop_all_and_off`, `temp-only-bridge`, `listen250k`, `listen250kf`, `NEXT`, `PREV`, `CLEAR`, `RESET`, `KILOVER`.
- Debug mode default ON, saved in NVS (`PREFS_KEY_DEBUG`). Settings Debug toggle calls `/api/action?cmd=debug+on` / `debug+off`.
- `test_off` = Test OFF (cancels sim cooling and MCP test; queues 500k OFF). `test_heat [F]` = manual continuous HEAT (needs fresh ambient, IDLE heater, not LIVE). `temp-only-bridge` forwards ambient only, no heat. `mcpStartHeat` (`HEAT`) uses `fahrenheitToHeaterSetpointRaw(g_fireflySetpointF)`.
- `stop_all` never sends a frame. `stop_all_and_off` stops all and queues the 500k OFF group. While `phase == Phase::Stopping` (safe stop sequence in progress), all test/stop commands are blocked with "a stop (OFF) sequence is in progress" until the heater reports IDLE.

## 7. Open items / risks for the next session

1. S3 not yet flashed or run: flash the S3 and run the live bus test plan above.
2. Live-bus checks still open: filter PASS and no foreign IDs, real decode in UI, LIVE follow rules, `MCP Bus Errors (EFLG)` + `!` flag/`/mcp-safety`, browser render of all pages and popups.
3. 500k ACK-present case and the 90 s no-HEATING safety stop are untested on a real heater.
4. Test TX RULE / ACK RULE / flash rule stay in force.
5. Decide on GO LIVE during a running test: it stays enabled and cancels the test. User has not asked to change it.
5a. UI lockup / pages that stop responding was seen during live tests; the cause is not found yet. The 4096-byte status buffer is static now, but HTTP blocking is not proven to be the cause. Investigate next.
    - 2026-12-24 note: one "Failed to fetch" on the UI was a network drop (phone left the bridge AP). The board serial showed no request reached it. Retry worked after the UI device rejoined the AP.
    - Known-state reset for both CAN controllers (2026-12-24):
      - 250k MCP2515: `mcpResetToIdle()` does a hardware reset -> Configuration mode, filters/masks/TX/RX/flags cleared, `g_mcpConfigured=false`. It does not receive, ACK or transmit until the next command re-initializes it (`listen250k[f]`, `mcp_test`, `mcp_loopback`, GO LIVE all re-init). Serial: `[MCP] Reset to idle (Configuration mode, no RX/ACK/TX).`
      - 500k TWAI: `twaiResetToIdle()` does `twai_stop()` + `twai_driver_uninstall()` + `initFireflyTwai()` -> NORMAL, 500k, accept-all, empty TX/RX queues, zero error counters, out of bus-off (also kills un-ACKed frames that keep retrying). Serial: `[TWAI] Reset to idle (500k normal, queues clear).`
      - When the resets run (any pass, fail or stop): `stop_all`/`stop_all_and_off` and `reset` (both chips); `pause`/`stop` (MCP always; TWAI when not in a stopping sequence); `test_off` and `stop_all` (MCP); end of 15 s `mcp_test` (MCP, pass or fail; starting `mcp_test` clears listen state); end of `mcp_loopback` including init-fail (MCP reset unless LIVE/listening/test is active); failed `listen250k`/`listen250kf`/GO LIVE MCP init (MCP reset); end of one-shot 500k tests when the software TX queue drains while idle (`wake500`, `hb500`, `test_off` probe, `send_off`, `temp-only-bridge`, `stop_all_and_off` OFF group) in `pumpTx`; TX-failure abort to Monitor; serial `off`/`stop` of HELLO; end of HELLO (20 s); end of Stopping (heater IDLE or 120 s timeout). GO LIVE resets TWAI and re-inits MCP before it starts. Tests blocked by safety checks change nothing.
    - Loopback-after-MCP-test failure (repro: Run MCP Test → PASS → Stop all → Run MCP Loopback → FAIL): root cause found. After Stop all the bridge stops polling the MCP2515, but the MCP stays in NORMAL mode and keeps receiving/ACKing real bus frames. The two RX buffers fill with stale bus frames (or overflow). Old `mcpRunLoopback()` switched to loopback and read once, so it got a stale frame (ID mismatch) or no frame. Fix: `mcpRunLoopback()` now drains stale RX frames and clears RX overflow flags before loopback (again after the mode switch), sends the test frame, waits up to 40 ms reading until the matching frame arrives, then restores NORMAL and clears overflow flags. The FAIL text now shows `stale=<n>`. Web `mcp_loopback` also prints `[WEB LOOPBACK] ok=.. <msg>` to serial so serial watch can see web attempts.
5b. Web `mcp_loopback` FAIL (serial PASS): the web path still prints no serial line, and the exact UI message is still needed. See `Buffy-bridge/LOOPBACK_UI_FAIL_ANALYSIS_2026-12-24.md`.
    - 2026-12-24: web loopback now works after the stale-frame drain fix (UI PASS, serial `[WEB LOOPBACK] ok=1 ...`).
    - 2026-12-24: ALL test buttons pass on the S3 bench (MCP Test 59/59 PASS, Stop all, Loopback PASS). GO LIVE starts, then old safety stopped it in the same second because the 500k heater bus is silent on the bench. User answer: on GO LIVE, disable tests, open the Bridge page, show/pop issues, send nothing while a bus has an issue, stay LIVE and keep checking until it clears or the user presses STOP LIVE, and keep LIVE across power cycles. Implemented in the working tree: serviceLiveIssues, liveWait/issue250/issue500 status fields, Bridge page issue card + popup, GO LIVE disables tests and redirects to /bridge, STOP LIVE during wait skips the OFF sequence. Audit against BRIDGE_RULES.md fixed: 1FEF9 no longer clears cooling zone state; stopping end check is plain IDLE (state 0x03, substate 0x00, fault 0x00); stop timeout text 420 s; HEAT/test_heat require plain IDLE; 5 s grace for first 250k frames after GO LIVE. Compiled for S3 and C3; NOT flashed yet. User rule: do not flash until all rules are reviewed together.
    - 2026-12-24: rules from prior projects compiled into `BRIDGE_RULES.md`. Rewritten in plain English (Rule 1 to Rule 18, one short idea per line, codes explained). Status and the two decisions (LIVE waits on bus loss; GO LIVE sends wake burst once) are in the file. Code commit `ba7ba9c` added the LIVE wait state and the audit fixes; not flashed yet.
    - 2026-12-24: rule review finished after studying TrooperDuper/espar-airtronic-esphome and the OEM traces. Answers: 250k loss -> stop sending on 500k, show error; 250k return -> delay HEAT 30 s; quiet heater when off -> OEM traffic (100 ms heartbeat, 200 ms OFF group), no wake burst, no issue; silent heater + Firefly HEAT -> wake burst every 150 ms with heartbeat, 15 s on / 15 s off, issue after 60 s; heater lost while awake/heating -> 30 s then issue + wake tries; idle + fault value 4 -> show issue only (not a fault), real-heater power-up test still TODO 1 in BRIDGE_RULES.md; two controllers -> detect other controller frames in LIVE, hold TX, show issue; FORCE HEATER OFF button always on Bridge page with warning popup + confirm, works during hold, sends OFF until plain idle or 7 min, then delays HEAT 30 s. Implemented in Buffy-bridge.ino (`serviceLiveIssues`, `serviceForceOff`, `startForceOff`, `force_off` command, `forceOff` status field, Bridge page button/modal). S3 + C3 compile PASS; NOT flashed.
    - 2026-12-24: added `OEM_DIFFERENCES.md` with all remaining differences from OEM traces as a possible-problem list (A: frame contents, B: timing, C: intentional rules, D: test-only paths, E: bridge internals). Linked from BRIDGE_RULES.md.
    - 2026-12-24: OEM comparison and item review, one item at a time. Changes: OFF command carries fresh Firefly room temp (FE FF when stale); status burst 4 identical frames 150 ms apart, sequence 1..3 constant inside burst, next number next burst, every 39 s; wake attempts 4 groups 150 ms apart then retry every 15 s, heartbeat + OFF command keep running during wake; full 18-message config set now uses the 09 OEM capture order and bytes (`32 00 01` in 0x63; 0x62 `... 00 F0`), sent at GO LIVE and each wake as 4 groups 150 ms apart; setpoint conversion rounds up to next 0.1 C (ceil); heartbeat identity kept from other project (`0D 10 82 B6...`), note added to switch to OEM if it fails; command flags kept `01 05`/`00 00`, unknown 0x08 bit noted; LIVE transmitter replaced with a microsecond scheduler (`serviceLiveTx`, `sendLiveInitGroup`, `sendLiveCommandGroup`) matching OEM timing: heartbeat 100 ms, command group every 200 ms ~10 ms after heartbeat, frames inside group ~0.55 ms apart, burst frames ~0.85 ms apart, heartbeat/commands inserted during bursts. 0x62 differs between OEM captures (01 vs 09 vs 10 single 0x62 only) and is not understood: test/capture plan added as TODO 2 in BRIDGE_RULES.md. S3 + C3 compile PASS; NOT flashed; timing not measured on hardware yet.
5c. The new stats display needs a check on a real device: value + age for each field, `no data yet` before frames arrive, Home 500k TWAI counters, 250k/500k/bridge pages.
6. When done, update this file first, commit, push `main`, and keep `buffy-v6` and `freebuff/31b9e05d17e70916e3848f19` in step with `main` (or push them if they are the working branches).

## 8. Quick checklist on a new PC / desktop app

1. `git fetch` and switch to `main` (or `buffy-v6` / `freebuff/31b9e05d17e70916e3848f19`; all three are the same); confirm `git log --oneline -1` shows the tip from this file.
2. Read this file, then `Buffy-bridge/README.md`.
3. Install/open Arduino IDE with `esp32:esp32` core and `autowp/autowp-mcp2515@1.3.1`; open `Buffy-bridge/Buffy-bridge.ino`.
4. Select ESP32S3 Dev Module (USB CDC On Boot: Enabled, Hardware CDC and JTAG, Flash 4MB, PSRAM QSPI PSRAM, 115200). Compile; fix errors if any.
5. **Ask the user before flashing.** Flash the S3. Open one serial monitor at 115200.
6. Confirm `KILOVER v6 ...`, then run the S3 live bus test plan in section 5. Check `/mcp-safety` and the pages.
7. Record results (good or bad) in this file, then commit and push.
