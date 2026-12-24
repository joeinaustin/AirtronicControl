# Computer transfer — Buffy-Bridge (AirtronicControl)

**Purpose:** Full handoff for the Buffy-Bridge work. A new chat, another computer, or the desktop app must be able to continue from this file alone, using GitHub.

- Repository: `https://github.com/joeinaustin/AirtronicControl`
- Working branch for this work: `freebuff/31b9e05d17e70916e3848f19`
- Last pushed code commit on that branch: `e99aa8a` (this doc edit is the next commit; check `git log -1` for the tip)
- `main` is unchanged. Merge or open a pull request when the user wants it on `main`.
- Last updated: 2026-12-23
- Active sketch: `Buffy-bridge/Buffy-bridge.ino` (copy of `Kilo-bridge-2ndtry/`, which was left untouched)
- Do not edit `Kilo-bridge-2ndtry/` or `COMPUTER_TRANSFER.md` for Buffy work. Edit only `Buffy-bridge/` and this file.
- Board: ESP32-S3 SuperMini, USB CDC on boot, 115200 baud. Arduino IDE + `autowp/autowp-mcp2515@1.3.1`.

> **FLASH RULE — always ask the user before flashing any board.** Only compile and push until the user says to flash.

> **TX RULE — a stop/cancel/stop-all/test-check command must never send a CAN frame.** Only tests designed and labelled to transmit may TX: Heat OFF, Test HEAT, heartbeat wakeup, Temp-Only Bridge, MCP Loopback (250k). `stop_all` never transmits: it clears the TX queue, ends listening, cancels the MCP test and simulated cooling, and resets the manual-test state. While live heat is running (`heatTestRunning`), the 250k and 500k pages show a Yes/No popup (`stopModal`): Yes calls `stop_all_and_off` (stop all + queue the 500k OFF group), No calls `stop_all` (no frame, heater state unchanged). On the 500k page the Heat OFF button also stays enabled while live heat runs. Status JSON has `stopping` (`phase == Phase::Stopping`); during a safe stop sequence only Stop all stays enabled, and the server blocks every test and stop command with "a stop (OFF) sequence is in progress" until the heater reports IDLE. `test_off` (serial) still queues the 500k OFF probe.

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
10. **MCP bus error counter + safety page (new):**
    - `g_mcpErrEvents` counts each new non-overflow MCP2515 EFLG error episode (EWARN `0x01`, RXWAR `0x02`, TXWAR `0x04`, RXEP `0x08`, TXEP `0x10`, TXBO `0x20`). `g_mcpLastErrFlags` stores the raw EFLG byte.
    - Shown as **MCP Bus Errors (EFLG)** on `/test-250k` and `/bridge`, with a small clickable `!` flag that opens `/mcp-safety`. Hover shows the last EFLG.
    - `/mcp-safety` explains Normal vs Listen-Only, why filters failed before, CAN ACK behavior, error frames, counters, and what to check if errors rise. It also shows live counters.
    - `checkErrorFlags()` runs only when the MCP2515 is active (`g_liveMode || g_mcpListening || g_mcpTestActive`), so an idle chip cannot add false counts. RX overflows stay in the separate `rx_overflows` counter.
    - Status JSON has `mcpErrEvents`, `mcpLastEflg`; buffer increased to 2700.
11. **Build marker:** boot banner, serial `KILOVER`, web `/api/action?cmd=kilover` all print `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`.

### Checked older UI notes — already implemented (v5, identical to Kilo)

- Settings page: Debug ON/OFF stacked vertically in a flex column, saved in NVS (`PREFS_KEY_DEBUG`), default ON, page sends `Cache-Control: no-store`. Note: Debug buttons share the column with Save/Cancel/Reset.
- Bridge page: GO LIVE is after Home/Back in the markup and wraps below them in the sticky header. It shares the flex row, not a separate row.
- 500k page: Test OFF is the first button in the Test Buttons card. No Listen 250k buttons on this page.
- 250k page: both `listen250kf` (filtered) and `listen250k` (accept-all) buttons are present.
- Tests clear prior blocking state (now also mcp test/loopback blocked in LIVE; GO LIVE/test OFF clear test state).

12. **UI button feedback (new, 2026-12-23):**
    - `/api/action` now returns JSON `{"ok":true|false,"msg":"..."}` for every command (including `kilover`, `mcp_loopback`, and `processBridgeCmd` commands). `processBridgeCmd` records the result of each command for web replies (`g_webReplyOk`, `g_webReplyMsg`), and on a failure the message is copied into `g_lastActionMsg` so the status message shows the reason.
    - Every page has a result box that shows `PASS: ...` (green) or `FAIL: ...` (red) after a button press, with the technical detail kept after a plain result: Home and Bridge (`cmdResult`), 250k test (`cmdResult250k`), 500k test (`cmdResult500k`), Settings (`msg`, Debug state line, reset message), Debug page (`dbgOut`, and Send now posts the command to `/api/action`).
    - 250k test page: test buttons (`mcpTestBtn`, `mcpLoopbackBtn`, `listen250kfBtn`, `listen250kBtn`) and the new `Stop all` button (`stopAllBtn`, top of the stack) are disabled and greyed (`button:disabled` opacity + grayscale) while `liveMode`, `mcpTestActive`, or `mcpListening` is true. Status JSON now has `mcpListening`, `mcpFiltered`, and `heatTestRunning`. While any test is running (`mcpTestActive`, `mcpListening`, or `heatTestRunning`), only the Stop all button stays enabled on both the 250k and 500k pages; the other test buttons are disabled and greyed until the test completes or Stop all is pressed. While LIVE, all test buttons including Stop all are disabled. A status line (`testButtonsDesc250k`) says why they are disabled. New command `stop_all` cancels the MCP test (sets `g_mcpTestMsg` to "Stopped by user."), stops listening, clears simulated cooling, and stops a running manual test; it is blocked while LIVE. The MCP test poll shows `STOPPED — Stopped by user.` in that case. The 500k test page has one stop button (`stopAllBtn500k`, "Stop all (no TX)") that calls `stop_all` (with the Test Live HEAT Yes/No popup), plus these TX buttons, each labelled with what it sends: `send_off` ("Heat OFF (send OFF frame, 500k TWAI)", directly below the Test Live HEAT button, `heatOffBtn500k`): queues the 0x54 OFF + 0x55/0x56/0x57 config group; `test_heat` ("Test Live HEAT (500k TWAI)"): HEAT; `wake500` ("Send heartbeat wakeup"): sends one 0x60D heartbeat-style wakeup frame (`queueHeartbeat`). It does not send OFF and does not send the init burst. The old "Send 1x Safe OFF Probe" label was a mistake and is removed; serial `hello` / GO LIVE still use the init burst; `temp-only-bridge` ("Temp-Only Bridge ... TX"): temp-only 0x54. All test buttons on the 500k page are disabled while LIVE. Serial `TEST COOL` is also blocked while LIVE.
    - Settings page: the two Debug buttons are now one button (`#dbgToggle`). It reads `Turn debug off` and is yellow when debug is ON, and reads `Turn debug on` and is green when debug is OFF. State comes from `/api/status` (`debugMode`).
    - `runMcpTest()` shows FAIL right away if the server refuses to start the test. `runMcpLoopback()` shows `LOOPBACK PASS — ...` or `LOOPBACK FAIL — ...`.
    - `mcpRunLoopback()` is shared by serial and web. It refuses while the MCP test is running, and runs `mcpInitAny(true)` first if the sketch has not configured the chip yet (`g_mcpConfigured`).
    - Messages were made human readable: `listen250kf`/`listen250k` start lines, `mcp_test` start line, loopback PASS/FAIL detail, and the 500k Last Test Result names.

### Compile and bench test result (local PC, 2026-12-23)

- **Compile PASSED (ESP32-S3)** with Arduino CLI 1.6.0 (bundled with Arduino IDE) and `esp32:esp32` core 3.3.12. FQBN: `esp32:esp32:esp32s3:CDCOnBoot=cdc,USBMode=hwcdc,FlashSize=4M,PSRAM=enabled,UploadSpeed=115200`. Size: 1006359 bytes (76%) flash, 48884 bytes (14%) RAM. No warnings or errors.
- **Compile PASSED (ESP32-C3)** with FQBN `esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashSize=4M,UploadSpeed=115200`. Size: 1103811 bytes (84%) flash, 40208 bytes (12%) RAM.
- **Flashed and serial-tested on ESP32-C3 (COM3).** The board on COM3 is an ESP32-C3 (the S3 target fails with "This chip is ESP32-C3, not ESP32-S3"). The sketch header says it supports both C3 and S3.
- Serial results on the C3 (no CAN traffic on the bench):
  - `KILOVER` → `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`
  - `STATUS` → `phase=Passive Listen ... rx250=0 ...`
  - `listen250kf` → `[MCP FILTER] DGNS mask=0x03FFFF00 dgns=1FFE2,1FF9C,1FEF9,1FFE0,1FFE3,1FFF9 PASS`, `[MCP MODE] NORMAL (RX-only, filters active) at 100000 Hz SPI`, `[MCP init-OK] CANSTAT=0x00 ... EFLG=0x00`, `ok=1`
  - `listen250k` → `[MCP FILTER] ACCEPT-ALL masks=0 PASS`, NORMAL at 100000 Hz SPI, `ok=1`
  - "No frame ACK" feature: every 500k test/control frame sent outside LIVE is ACK-checked in `pumpTx()` (4 ms wait, then `tx_error_counter` / `tx_failed_count` rise or `msgs_to_tx` stays pending = no ACK). The frame is still sent and the test continues. One event per command: `g_noAckLatched` resets at the start of `processBridgeCmd()`, `g_noAckSeq` increments once, status JSON has `noAckSeq`, and the 500k page shows a common modal `#noAckModal` titled "No frame ACK" with an OK button. Serial log line `[NO ACK] Frame 0xXXX (label) was sent but NOT acknowledged...`. LIVE traffic is not checked. `mcp_loopback` is MCP internal loopback (no ACK concept). Compiled C3 (1119441 bytes, 85%) and **flashed to the C3 on COM3 after the user approved**. Serial test: `wake500` → `[TEST WAKE500] OK: queued 0x60D wakeup frame (heartbeat).`, then `[NO ACK] Frame 0x60D (0x60D) was sent but NOT acknowledged on the 500k bus.` (one line only), `stop_all` OK. Not checked: the browser popup `#noAckModal`, and the ACK-present case on a real heater.
  - `mcp_loopback` → `[MCP LOOPBACK] PASS send=ERROR_OK recv=ERROR_OK id=0x99FFE098 dlc=4 data=DEADBEEF`, `ok=1`
  - `mcp_test` (15 s init/recovery test) → `[MCP DIAG] comms=rw@100000`, then `[MCP TEST] OK` on repeated attempts (14+ seen), each with `[MCP FILTER] DGNS ... PASS` and NORMAL mode at 100000 Hz SPI
  - After the UI feedback change (recompiled for C3 and S3, flashed to C3 COM3): `listen250kf` → `[LISTEN250KF] OK: listening on 250k for Firefly IDs only (rx250=0)`; `mcp_loopback` → `[MCP LOOPBACK] PASS: frame sent and received back (id=0x99FFE098 data=DEADBEEF)`. C3 size 1109515 bytes (84%) flash, 40408 bytes (12%) RAM; S3 size 1011731 bytes (77%) flash, 49076 bytes (14%) RAM.
  - Web buttons were not clicked in a browser from this PC (it is not connected to the bridge AP). Check the `/`, `/bridge`, `/test-250k`, `/test-500k`, `/settings`, `/debug` result boxes after a button press.
  - 250k page Stop all / greyed buttons change, then the Stop all on both pages / no tests in LIVE change: compiled for C3 and S3, and **flashed to the C3 on COM3 after the user approved** (commit `ae1fa2b`, data verified). Serial checks on the C3: `listen250kf` started, `stop_all` replied `[STOP ALL] OK: stopped all tests and listening.` and `[UI] Stopped all tests and listening.`; during `mcp_test`, `mcp_loopback` replied `[MCP LOOPBACK] Blocked: MCP test is running. Wait for it to finish.`; `stop_all` stopped the test (`g_mcpTestMsg` = "Stopped by user."); `mcp_loopback` then PASSed. Web buttons were not clicked in a browser from this PC. **Flash rule: always ask the user before flashing.**
  - **Status JSON boolean fix (after 4a37f81 user report "buttons did not grey out during MCP test"):** `/api/status` sent real JSON booleans (`"mcpTestActive":true`) but the web pages compare `=== 'true'`. The boolean fields are now sent as quoted strings (`"true"`/`"false"`): `bussesOk`, `roomFresh`, `liveMode`, `debugMode`, `mcpListening`, `mcpFiltered`, `heatTestRunning`, `stopping`, `mcpTestActive`, `mcpTestOk`, `lastTestOk`, `cool`, `coolSim`. This also fixes LIVE detection, ambient fresh/STALE display, and the Settings Debug button state.
  - Full UI/status audit done after that fix: every `s.*` field used by the pages exists in `/api/status`. One more mismatch found and fixed in `ea5fc3f`: the 250k page "Last 250k Frame" treated the `last250RxMs` age (ms) as a timestamp via `fmtMs()`. It now shows `<n>s ago` or `never`. Other API paths checked and OK: `/api/action` `{ok,msg}` on every page, `/api/settings` save/error, `/settings/reset` with `r.ok`, `/api/status` fields on Home, Bridge, 250k, 500k, Settings, Debug, Safety.
  - UI gating / popup / Heat OFF / stopping-guard work (commits `40c0010`..`4a37f81`): compiled for C3 (1118079 bytes, 85%) and **flashed to the C3 on COM3 after the user approved**. Serial check after flash: `KILOVER v6 ...`, `listen250kf` OK, `stop_all` → `[STOP ALL] OK: stopped all tests and listening.`, `mcp_test` started then `stop_all` stopped it, `mcp_loopback` PASS. Not checked: browser button states, popup Yes/No path, Stopping guard, and any TX on real 500k hardware.
  - Status JSON boolean fix + 250k Last Frame fix (commits `57f46bf`, `ea5fc3f`): compiled and **flashed to the C3 on COM3 after the user approved**. Serial check: `KILOVER v6 ...`, `listen250kf` OK, `mcp_test` started, `stop_all` OK, `mcp_loopback` PASS. (One serial command in the check was a typo `nnstop_all` and replied Unknown command.) Not checked: JSON flag values over HTTP, button greying in the browser, popup path, 500k TX.
- **Not tested on the bench:** live CAN traffic (filter blocking of foreign IDs on a real bus, real DGN decode, LIVE follow behavior). Next: flash and test on the ESP32-S3 on a live CAN bus.

### NOT verified yet

- Live bus tests: filter blocking on real traffic, real capture decode in the UI (ambient ~41 F, setpoint ~66 F, mode OFF/HEAT, no invalid sensor reading), live bridge follow rules, `MCP Bus Errors (EFLG)` counter and `!` flag, `/mcp-safety` page rendering.
- No browser view of the web pages yet.

## 2. Get this on a new PC / desktop app

```powershell
git fetch origin
git switch -c buffy-v6 --track origin/freebuff/31b9e05d17e70916e3848f19
# or, to put it on main first (via PR on GitHub), then:
# git switch main
# git pull --ff-only origin main
```

If the repo already exists locally:

```powershell
git status --short --branch
git fetch origin
git switch freebuff/31b9e05d17e70916e3848f19
git pull --ff-only origin freebuff/31b9e05d17e70916e3848f19
```

Before pushing from a PC: commit and push, and **update this file first**. Use **Joe <0415joeinaustin@austinlakes.com>** only if Git complains about a missing identity. Never store credentials in the repo.

## 3. Files that matter

- `Buffy-bridge/Buffy-bridge.ino` — active sketch (~3370 lines). All web pages are embedded as `PROGMEM` raw literals: `HOME_HTML`, `BRIDGE_HTML`, `TEST_250K_HTML`, `TEST_500K_HTML`, `SETTINGS_HTML`, `MCP_SAFETY_HTML`, `DEBUG_HTML`.
- `Buffy-bridge/README.md` — build, architecture, filter history, v6 changes, safety page notes.
- `Buffy-bridge/BUILD_ESP32S3.md`, `Buffy-bridge/.gitignore`, `Buffy-bridge/mockups/*.html`, `Buffy-bridge/CHATGPT-Bridge-ESP32S3-stability.v1` — copied from Kilo; mockups are static previews.
- `COMPUTER_TRANSFER_BUFFY.md` — this handoff file.
- Reference only (do not edit for Buffy): `Kilo-bridge-2ndtry/`, `COMPUTER_TRANSFER.md`, `EsparWebController/captures/firefly250kheat70heat75offheat.asc`, `fireflybridge_twai_web/heater_control_core.h`, `fireflybridge/capturesandanalysis/Claudeheatframesummary.txt`.

## 4. Hardware facts

- 250k Firefly bus: MCP2515 on SPI, pins CS=10, INT=1, SCK=4, MISO=5, MOSI=6, through a TXS0108E level shifter. Crystal assumed 8 MHz (`CAN_CRYSTAL` / `MCP_8MHZ`); a 16 MHz crystal would make the bitrate wrong.
- 500k heater bus: ESP32 TWAI internal, TX=7, RX=3 via SN65HVD230, normal mode, accept-all.
- MCP2515 Normal mode on 250k: ACKs valid frames and can send error frames if it sees a bad frame. It sends no data frames. Listen-Only mode is fully silent (no ACK, no error frames) but bypasses filters; it is not used for the filtered path because unfiltered listening floods RX buffers (old `FOREIGN(!filter?)`, `WARN: MCP2515 RX overflow`, `roomF=-1.0`).
- CAN ACK: every receiver ACKs every error-free frame on the same bit; multiple ACKs do not conflict. Our ACK cannot make the real target miss a frame. It can hide that a missing/failed target did not receive the frame, so the sender may not retry. This is true for any node on CAN. The bigger bus risk is an error frame from a bad wire/termination/bitrate/crystal.

## 5. Flash and verify on the device (Arduino IDE)

1. Close every serial monitor/script first (open COM port gives `Access to the port 'COMx' is denied`).
2. Open `Buffy-bridge/Buffy-bridge.ino` in Arduino IDE.
3. Board **ESP32S3 Dev Module**, **USB CDC On Boot: Enabled**, USB Mode Hardware CDC and JTAG, Flash 4MB, PSRAM QSPI PSRAM, upload speed 115200.
4. **Compile first and fix any compile errors.** The sketch has not been compiled anywhere yet. Report exact IDE errors in this file.
5. Flash, then open one serial monitor at 115200.
6. Confirm the marker: `KILOVER v6 buffy-normal-mode-filter+real-dgn+decode`.
7. Test `/test-250k` (or serial):
   - `listen250kf`: expect `[MCP FILTER] DGNS mask=0x03FFFF00 dgns=1FFE2,1FF9C,1FEF9,1FFE0,1FFE3,1FFF9 PASS`, `[MCP MODE] NORMAL (RX-only, filters active) at <n> Hz SPI`, and `[LISTEN250KF] id=... dgn=...` lines only for Firefly DGNs.
   - If `[MCP FILTER] ... FAIL` or `[MCP INIT] ... filter config FAILED`: copy the `MASK/RXF byte got/expected` lines and CANSTAT values.
   - `STATUS`: `rx250` rises; `roomF` is real (about 41 F on the bench capture); `last250kId` is never a foreign ID such as `0x18FF968E`; `MCP Bus Errors (EFLG)` stays 0 on a clean bus; RX overflows stay low/0.
   - `listen250k`: expect `[MCP FILTER] ACCEPT-ALL masks=0 PASS` and all bus IDs (`[LISTEN250K]`), to compare.
   - `mcp_loopback`: uses extended ID `0x19FFE098` (passes the filter) and should PASS; it is blocked when LIVE. Expected register bytes can be verified from `[MCP FILTER]` lines.
   - `mcp_test`: 15 s init/recovery test; blocked when LIVE.
8. Live test: `HEAT`/`test_heat` when not LIVE (needs fresh ambient and plain IDLE heater). GO LIVE must follow Firefly mode (OFF ↔ HEAT with 12 s OFF dwell, 30 s setpoint settle, cooling override, rate limits). STOP LIVE/PAUSE returns to passive listen.
9. Check web pages: `/`, `/bridge`, `/test-250k`, `/test-500k`, `/settings`, `/mcp-safety`, and the `!` flag next to MCP Bus Errors opening `/mcp-safety`.
10. If a foreign ID passes `listen250kf`, or compile fails, copy exact serial/IDE output into this file.

## 6. Web and serial reference

- `/` Home; `/bridge` Bridge UI; `/test-250k` 250k test + listen buttons + MCP test/loopback; `/test-500k` 500k tests; `/settings` AP + Debug ON/OFF; `/mcp-safety` bus safety page; `/debug` serial debug placeholder.
- `/api/status` JSON includes `rx250`, `rxOverflows`, `mcpErrEvents`, `mcpLastEflg`, `ffMode`, `ffSpF`, `roomF`, `roomFresh`, `liveMode`, `debugMode`, `mcpTest*`, frames arrays.
- `/api/action?cmd=<cmd>` (POST) dispatches to `processBridgeCmd(cmd, "web")`; `mcp_loopback` and `kilover` handled directly.
- Serial commands: `DEBUG ON/OFF`, `STATUS`, `FRAMES 250K`, `FRAMES RX`, `GO LIVE`/`GOLIVE`, `PAUSE`/`STOP`, `MCP TEST`/`mcp_test`, `mcp_loopback`, `HELLO`, `HEAT`, `OFF`, `test_off`, `test_heat`, `TEST COOL ON/OFF`, `hb500`, `wake500`, `temp-only-bridge`, `listen250k`, `listen250kf`, `NEXT`, `PREV`, `CLEAR`, `RESET`, `KILOVER`.
- Debug mode default ON, saved in NVS (`PREFS_KEY_DEBUG`). Debug ON/OFF buttons on `/settings` call `/api/action?cmd=debug+on` / `debug+off`.
- `test_off` = Test OFF (cancels sim cooling and MCP test; queues 500k OFF). `test_heat [F]` = manual continuous HEAT (needs fresh ambient, IDLE heater, not LIVE). `temp-only-bridge` forwards ambient only, no heat. `mcpStartHeat` (`HEAT`) uses `fahrenheitToHeaterSetpointRaw(g_fireflySetpointF)`.

## 7. Open items / risks for the next session

1. Compile on PC and fix any errors; none of the v6 code has been compiled.
2. Verify `listen250kf` filter PASS and no foreign IDs on hardware.
3. Verify real capture decode in the UI: ambient ~41 F, setpoint ~66 F, mode OFF/HEAT, no invalid sensor reading.
4. Verify live bridge follows Firefly and OFF dwell/settle/cooling rules.
5. Verify `MCP Bus Errors (EFLG)` counter and `!` flag open `/mcp-safety`.
6. Older UI notes are present but minimal: Debug ON/OFF share the Save/Cancel/Reset column on Settings; GO LIVE shares the flex row with Home/Back (wraps below); Test OFF is first in the Test Buttons card on the 500k page, not the very top of the page. Change only if the user asks.
7. `/mcp-safety` and new HTML have not been viewed in a browser. Check rendering.
8. Docs: check `Buffy-bridge/README.md` versions/markers match the sketch.
9. When done, commit, update this file first, push the branch, and offer a PR to `main` if the user wants it merged.

## 8. Quick checklist on a new PC / desktop app

1. `git fetch` and switch to `freebuff/31b9e05d17e70916e3848f19` (or `main` after merge).
2. Read this file, then `Buffy-bridge/README.md`.
3. Open `Buffy-bridge/Buffy-bridge.ino` in Arduino IDE (keep folder/sketch name).
4. Compile. Fix errors. Flash. Open one serial monitor at 115200.
5. Confirm `KILOVER v6 ...`, then run `listen250kf` and `STATUS`; check `/mcp-safety`.
6. Record results (good or bad) in this file, then commit and push.
