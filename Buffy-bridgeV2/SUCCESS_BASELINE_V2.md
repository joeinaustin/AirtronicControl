# Buffy-Bridge V2 — 2nd tier success baseline

Date: 2026-12-26

User confirmed the first real bridge test succeeded. This directory is a full copy of `Buffy-bridge/` at commit `f508675`, with the sketch renamed to `Buffy-bridgeV2.ino`. It is the 2nd tier success baseline sketch.

Included firmware fix: Firefly `0x81` status frames update setpoint and freshness only, then return early. Mode and cooling are read only from `0x91` and old-style frames.

Verified on the ESP32-S3 on COM5:
- Upload PASS, hash verify PASS, boot log OK.
- LIVE HEAT and Firefly OFF followed correctly.
- T0 mode stability PASS (0 mode-change log lines).
- T4 Force OFF PASS (heater idle, Firefly stayed HEAT, heat restarted after 30 s delay).
- Test-mode `listen250kf` stability PASS (0 flip lines).

Not tested: T5 (250k loss and recovery), T6 (Rule 21 heater fault), T2 clean retest after the decode fix. Open items: review item 1 (4-minute LIVE wait removal), RX overflow blink auto-clear (3b), `mcpFiltered=0` status display bug, C3 flash/test, browser UI check.

Keep this directory as the baseline. Make new changes in `Buffy-bridge/` unless the user says otherwise.
