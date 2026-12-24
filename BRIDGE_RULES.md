# Bridge rules and operation (compiled notes)

Collected from the earlier project notes on 2026-12-24, for joint review against
`Buffy-bridge/Buffy-bridge.ino`.

## Sources

- `fireflybridge/bridgerequirementsandnotes.txt` — original 5 rules from the user.
- `fireflybridge/HANDOFF_FIREFLY_TWAI.md` — section 3 (Firefly decode), section 4 (control rules and timing), section 1 (hardware split).
- `fireflybridge_twai_web/heater_control_core.h` — tested heater controller state machine, frame timing, OFF-before-setpoint.
- `EsparWebController/HANDOFF.md` — OEM vs web comparison (OFF gap, 0x54 flags, 0x65 bursts, 0x60D identity).
- `Buffy-bridge/README.md`, `COMPUTER_TRANSFER_BUFFY.md` — Buffy v6 documentation.

## Rules

1. **Bus split.** 250k Firefly RV-C on MCP2515 (SPI, pins CS=10, INT=1, SCK=4, MISO=5, MOSI=6). 500k Espar heater on ESP32 TWAI (TX=7, RX=3 via SN65HVD230). MCP2515 runs in Normal mode with hardware filters (listen-only ignores filters).
2. **Zero TX at boot.** Nothing transmits until GO LIVE or a labelled test. STOP LIVE / PAUSE stops TX. Live state is saved in NVS and restored at boot.
3. **Firefly 250k decode.**
   - `1FFE2` THERMOSTAT_STATUS_1: `data[1] & 0x0F` = opMode, `data[3..4]` = heat setpoint.
   - `1FF9C` THERMOSTAT_AMBIENT_STATUS: `data[1..2]` = ambient; invalid sensor (`data[0]=2`) is rejected.
   - `1FEF9` THERMOSTAT_COMMAND_1: diagnostic only.
   - `1FFE0` legacy ambient kept as fallback.
   - Mode map: 0 OFF, 1 COOL, 2 HEAT, 3 AUTO, 4 FAN_ONLY, 5 AUX_HEAT. Only HEAT commands the heater; COOL forces OFF.
   - Temperature: raw = `data[lsb] | (data[msb] << 8)`; `tempC = raw * 0.03125 - 273.0`.
4. **Heater 500k frames.**
   - Command group: `0x54` then `0x55`, `0x56`, `0x57` (config A = `10 27 ...`, config C = `00 00 FE FF FE FF ...`).
   - `0x54` HEAT: `data[0]=1`, `data[1]=5`, setpoint = Celsius x10 in `data[2..3]`, room = `(C+50)*10` in `data[4..5]`.
   - `0x54` OFF: don't-care `0xFE/0xFF`, flags `0x00`.
   - `0x60D` heartbeat every 100 ms. Command group every 200 ms. TX gap 3 ms.
   - `0x65` status burst: 3 frames, 150 ms apart, every 10 s, payload `roomLo, roomHi, burstIndex`.
   - Wake/init burst: 18 frames (`0x5C, 0x5F, 0x62, 0x63, 0x66, 0x6D, 0x10A, 0x5D, 0x5E, 0x60, 0x61, 0x64, 0x67..0x6C`).
   - Heater status `0x2C4`: `data[0]` state, `data[1]` substate, `data[2]` fault; `0x625` alive.
5. **Rule 1 — 30 s setpoint settle.** No setpoint change starts until the Firefly setpoint has been stable for at least 30 s (`SETPOINT_SETTLE_MS = 30000`).
6. **Rule 2 — OFF before a new setpoint.** An OFF command goes out first. `heater_control_core.h` waits `SETPOINT_OFF_GAP_MS = 7001` ms after the OFF frame is confirmed sent. The bridge notes add a 12 s dwell (`MIN_OFF_DWELL_MS = 12000`) before HEAT (~19 s total).
7. **Rule 4 — AC cooling override.** Any zone in COOL (zones 0..2, fresh 30 s) or simulated cooling or external cooling frame (15 s hold) forces OFF and blocks HEAT.
8. **Rule 5 — rate limit.** Minimum 15 s between control changes (`MIN_CONTROL_INTERVAL_MS = 15000`). Maximum 2 changes per 60 s (`RATE_WINDOW_MS = 60000`, `MAX_CONTROL_CHANGES_PER_MIN = 2`). Safety/operator OFF is not rate-limited.
9. **Staleness failsafes.** Room temp stale after 20 s (`ROOM_STALE_MS`) or thermostat stale after 30 s (`THERMOSTAT_STALE_MS`) → OFF. Heater status/heartbeat stale after 5 s (`HEATER_STALE_MS`) → old rule: stop and try OFF.
10. **Heater start sequence (heater_control_core.h).** Waking: repeat the wake burst every 150 ms while `0x625` has not been seen (30 s timeout). Wait for plain IDLE (`state 0x03, substate 0, fault 0`), fresh room (for HEAT) and the OFF gap before HEAT. 7-minute (420 s) stop timeout.
11. **Heater confirm.** If the heater does not report HEATING (`0x09`) within 90 s of a HEAT command, stop (manual HEAT tests in Buffy; all Running in the old core).
12. **Fault handling.** Heater state `0x0B` or fault byte != 0 → stop and send OFF.
13. **Stop sequence (`Phase::Stopping`).** Send OFF group + heartbeat until the heater reports plain IDLE (`0x03`, substate `0`, fault `0`), then idle. Timeout 420 s (7 min).
14. **Manual tests.** `test_heat`/`HEAT` = continuous heat until OFF/pause. `test_off` = cancel tests + OFF probe. `send_off` = OFF group. `wake500` = one `0x60D`. `temp-only-bridge` = room bytes only in `0x54`, no heat. `HELLO` = init burst + heartbeat + OFF for 20 s. `mcp_test` = 15 s MCP self-test. `mcp_loopback` = internal MCP loopback.
15. **TX rule.** Stop / cancel / stop-all never sends a frame. Only tests designed and labelled to transmit may TX. `stop_all_and_off` is the explicit exception that queues the OFF group; the UI asks Yes/No while live heat runs.
16. **ACK rule.** Every 500k test/control frame outside LIVE is ACK-checked 4 ms after transmit. A missing ACK raises one `[NO ACK]` event and the UI popup, but the frame is still sent. LIVE traffic is not ACK-checked. `mcp_loopback` has no ACK.
17. **Reset rule (new, 2026-12-24).** After every test (pass, fail or stop) and after LIVE stop, the affected CAN controller is reset to a known state: MCP2515 hardware reset to Configuration mode (no RX/ACK/TX); TWAI stop + uninstall + fresh 500k NORMAL install. GO LIVE starts from fresh controllers.
18. **LIVE wait rule (new, user answer 2026-12-24, pending).** On GO LIVE: disable all tests, open the Bridge page, show any bus issue and a popup asking what to do. If the 250k or 500k bus has a problem, send nothing, keep checking and stay LIVE. Resume by itself when the problem clears. Only STOP LIVE ends it. Live persists across power cycles.

## Buffy-bridge v6 status against the rules (2026-12-24)

| Rule | Buffy code now | Status |
|---|---|---|
| 1 Bus split | Same | Matches |
| 2 Zero TX at boot, NVS live | Same | Matches |
| 3 Firefly decode | Implemented | Not checked on a live bus |
| 4 Heater frames | Mostly same (see gaps 2, 3) | Partial |
| 5 30 s settle | `liveBridgeWantsHeat()` checks 30 s | Matches |
| 6 OFF before new setpoint | 12 s local dwell then HEAT; no check that OFF went out | Partial |
| 7 Cooling override | `isCoolingActive()`: sim, zones 0..2 fresh 30 s, external 15 s | Matches in code; decode unchecked |
| 8 Rate limit | `canMakeControlChange()` 15 s / 2 per 60 s, only for HEAT ON | Matches |
| 9 Staleness failsafe | Old code stops and sends OFF; pending edit holds TX and waits | Decision needed |
| 10 Heater start sequence | No repeated wake burst; HEAT after dwell without plain-IDLE or fault check | Gap 2 |
| 11 90 s HEAT confirm | Manual HEAT tests only, not LIVE (documented as intended) | Gap 4 |
| 12 Stopping done check | Checks state `0x03` and substate bit `0x08` clear; no fault check | Gap 5 |
| 13 Fault handling | Same, LIVE and tests | Matches |
| 14 Manual tests | Same | Matches |
| 15 TX rule | Same | Matches |
| 16 ACK rule | Same | Matches |
| 17 Controller reset | `mcpResetToIdle()` / `twaiResetToIdle()` at all test and stop ends | Builds; not yet flashed/tested |
| 18 LIVE wait | Written in working tree (not compiled or committed yet) | Pending |

## Open gaps to review together

1. **LIVE wait vs try OFF.** The old core sends OFF when heater comms is lost. The user's new answer says: wait, send nothing, show the issue. Pending edit does that for both buses. Confirm this replaces the old "try OFF" rule.
2. **Heater wake on GO LIVE.** The old core repeats the 18-frame wake burst every 150 ms until `0x625` is seen (30 s timeout). Buffy sends the burst once. If the heater is asleep, GO LIVE may not wake it.
3. **HEAT start check.** The old core waits for plain IDLE (`0x03`, substate 0, fault 0), fresh room and OFF gap before HEAT. Buffy starts HEAT after the 12 s dwell without that check.
4. **90 s HEAT confirm.** The old core stops if the heater does not report `0x09` within 90 s. Buffy skips this in LIVE.
5. **OFF gap and stop check.** Buffy does not confirm the OFF frame went out before the 12 s dwell. Its IDLE check ignores fault. The timeout message says "120 s" but `OFF_WAIT_MAX_MS` is 420 s (7 min).
