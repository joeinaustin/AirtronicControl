# Core fix notes - 2026-12-31 - RX overflow and room temperature timeout

Project: `Buffy-bridge32E/Buffy-bridge32E.ino`
Board: ESP32-DevKit-32E V2.0 (ESP32-WROOM-32E, dual core, 240 MHz)
Port: COM9
Status: compiled, flashed with permission, and verified running with heat ON. No MCP2515 RX overflow. No room temperature timeout.

## 1. Problem summary

With heat ON, the board repeated two LED blink errors:

- **Code 12**: MCP2515 RX overflow. The 250k CAN controller lost frames because its two RX buffers filled before firmware read them.
- **Code 8**: room temperature timeout. The Firefly room temperature frame arrived too late or was lost, so the heater control saw stale room temperature.

The errors were rare but repeated during heat runs. The 250k bus and 500k heater bus were both healthy. The fault was in how fast and on which core the firmware drained the MCP2515 and sent TWAI frames.

## 2. Root causes found

1. **CAN task shared core 0 with Wi-Fi and system work.**
   The CAN task was pinned to core 0 at priority 5. The app loop stayed on core 1. Core 0 also runs Wi-Fi/system tasks, so CAN work could wait behind other work.

2. **The CAN task slept for 1 ms each loop.**
   `vTaskDelay(1)` let the loop pause for about 1 ms. Three 250k frames can arrive back to back and only two MCP2515 RX buffers exist. If the loop sleeps while both buffers fill, the next frame causes RX overflow.

3. **SPI clock was too slow.**
   The boot probe tried 100 kHz first. At 100 kHz, reading an MCP2515 frame takes much longer. The MCP2515 cannot be drained at full 250k bus speed with a slow SPI clock.

4. **TWAI TX blocked the CAN loop during heater bursts.**
   A blocking `twai_transmit()` waited up to about 2 ms when the 500k bus was busy. During a heat burst, that delay stopped the loop from draining the 250k MCP2515 in time. Three back-to-back 250k frames could then overflow the two RX buffers.

5. **The MCP2515 RX drain was not first.**
   The CAN loop handled other work before reading the 250k RX buffers. RX drain must come first because the MCP2515 has only two RX buffers.

Hardware acceptance filters are not the fix. The user rejected hardware filters because many more DGNs must be tracked later. The board keeps accept-all on the MCP2515 and filters in software.

## 3. Changes made

### 3.1 SPI clock probe now prefers 1 MHz

In `mcpInitAny()` near line 3260:

```cpp
const uint32_t clocks[] = {1000000, 500000, 100000, 10000000};
```

- Boot tries 1,000,000 Hz first.
- Fallback speeds are 500 kHz, 100 kHz, then 10 MHz.
- Boot log confirms the working speed: `[MCP MODE] NORMAL ... at 1000000 Hz SPI`.
- MCP diag/read helpers also use 1 MHz as the default clock.

This lets the CAN task read frames much faster and keeps up with 250k traffic.

### 3.2 CAN task moved to core 1; app loop moved to core 0

New file: `Buffy-bridge32E/build_opt.h`

```cpp
-DARDUINO_RUNNING_CORE=0
```

- The Arduino `loop()`, web server, Wi-Fi, serial, UI, bridge rules, heating logic, notify LED, and error log run on **core 0**.
- `canCoreTask` is pinned to **core 1** at **priority 10** with stack 6144.
- A compile-time `#error` guard checks that the core split stays as designed.
- Boot logs:
  - `[CORE] app loop running on core 0`
  - `[CORE] CAN task started on core 1 only (priority 10). App loop, Wi-Fi, web and serial run on core 0.`

This gives the CAN loop its own core and higher priority, away from Wi-Fi and web work.

### 3.3 CAN task no longer sleeps in `vTaskDelay(1)`

In `canCoreTask`, the old 1 ms sleep was replaced with:

```cpp
if (!work) taskYIELD();
```

- When there is CAN work, the loop keeps running without a sleep.
- When there is no work, `taskYIELD()` lets other tasks on core 1 run.
- The CPU1 idle-task watchdog is disabled, so busy polling on core 1 is safe on this build.

This closes the 1 ms gap where three 250k frames could arrive and overflow the two RX buffers.

### 3.4 MCP2515 250k RX drain is first

In `canCoreTask`, the MCP2515 250k RX drain now runs before other CAN work. Reading the 250k bus first protects the two small RX buffers.

### 3.5 TWAI 500k TX is non-blocking

The CAN task now sends queued 500k TWAI frames without waiting inside the CAN loop:

```cpp
while (sent < 8 && xQueuePeek(g_twaiTxQueue, &m, 0) == pdTRUE) {
  const esp_err_t txr = twai_transmit(&m, 0);
  if (txr == ESP_OK) {
    xQueueReceive(g_twaiTxQueue, &m, 0);
    sent++;
  } else {
    break; // keep the front frame for the next loop
  }
}
```

- `xQueuePeek` looks at the front frame without removing it.
- `twai_transmit(&m, 0)` tries to send with zero wait time.
- The frame is removed from the queue only after it is sent.
- On failure, the front frame stays queued and the loop moves on.
- At most 8 frames are sent per loop, so 250k RX still gets service.

This removes the 2 ms blocking delay during heat bursts that caused rare 250k RX overflow.

### 3.6 Related fixes kept from the same debugging session

- TWAI pin order fixed: TX = GPIO 26 (`D26 -> SN65HVD230 CTX`), RX = GPIO 25 (`D25 <- CRX`). Serial `PINLOOP` jumper test passed.
- MCP2515 stays in NORMAL accept-all mode (masks 0). No hardware filters. The CAN core software-filters 250k frames into the shared RAM table.
- 500k TWAI TX uses a queue between the app core and CAN core. The CAN core sends frames.
- `ERRLOG` was cleared before the final flash. LED code 12 repeats current-boot errors until cleared or reboot; the overflow blink auto-stops after 5 minutes with no new overflow.

## 4. Build result

Compile PASS after the final changes:

- Flash: **1,158,936 bytes (88%)**
- RAM: **68,720 bytes (20%)**

Build command used:

```bash
"/c/Program Files/Arduino IDE/resources/app/lib/backend/resources/arduino-cli.exe" compile \
  --fqbn "esp32:esp32:esp32:UploadSpeed=115200" \
  --build-path "/c/Users/temp/AppData/Local/Temp/buffy_32e_build" \
  "C:/Users/temp/Documents/Arduino/AirtronicControl/Buffy-bridge32E"
```

## 5. Flash and verification

Flashed to COM9 after user permission. Upload passed with hash verify and hard reset. Boot 34.

### 5.1 Boot and first checks

- `[CORE] app loop running on core 0`
- `[CORE] CAN task started on core 1 only (priority 10)...`
- `[MCP MODE] NORMAL (RX-only, accept-all; software filter in CAN core) at 1000000 Hz SPI`
- `rxOverflows=0`
- `CANCORE ovrEvents=0`
- `dropped=0`
- `notifyBlinks=0`
- `ERRLOG` 0 entries
- `roomFresh=1`
- `heaterState=0x09`
- `fanConfirmed=yes`
- `heaterFault=0x00`
- Firefly: `HEAT 77F`
- Boot heat burst: **912 TX frames**, **0 overflows**

### 5.2 Stable heat run

- `rx250All=35398`
- `tx500=8482`
- `txFailed=0`
- `roomF=70.5`
- `CANCORE core=1`
- `ERRLOG 0 entries boot 34`
- CANable 250k capture: **14-16 room frames per 15 s**, **max gap 2.015 s**, **no gap over 5 s**

This shows the room temperature frames kept arriving and the 250k MCP2515 did not overflow during heat.

## 6. How to check again

Serial commands at 115200 on COM9:

- `CANCORE` — shows task core, loops, `rx250All`, `dropped`, `ovrEvents`, TWAI status.
- `STATUS` — shows `rxOverflows`, `tx500`, `txFailed`, heater state, room freshness.
- `ERRLOG` — shows current-boot errors. `ERRLOG_CLEAR` clears the LED error sequence.
- `SELFTEST` — checks compile-time/core/queue setup.

Useful pass signs:

- `CANCORE` shows `core=1` and `ovrEvents=0`.
- `STATUS` shows `rxOverflows=0`, `txFailed=0`.
- `ERRLOG` has 0 entries after a clean reboot and heat run.
- `roomFresh=1` during heat; room frames keep arriving.
- Boot log shows `1000000 Hz SPI`.

CANable capture helper (250k, gs_usb):

```bash
cd "C:/Users/temp/AppData/Local/Temp/can_capture"
./py/python.exe capture_can.py --seconds 45 --out capture_lith45.json
```

## 7. Files changed in this fix

- `Buffy-bridge32E/Buffy-bridge32E.ino` — core split, non-blocking TWAI TX, RX drain order, `taskYIELD`, 1 MHz SPI probe.
- `Buffy-bridge32E/build_opt.h` — new file; sets `ARDUINO_RUNNING_CORE=0`.
- `Buffy-bridge32E/250K_RVC_FRAME_CATALOG.csv` — full 250k capture catalog from 2026-12-31 CANable captures.
- `COMPUTER_TRANSFER_BUFFY.md` — handoff updated for this fix.

Some older docs still describe the previous core split (CAN on core 0, app on core 1) or the old 100 kHz first SPI probe. They must be updated to match this note when time allows: README, BUILD_ESP32_32E, WIRING_ESP32_32E, SERIAL_TESTING, SERIAL_BUS_TEST_PLAN, USER_GUIDE, and the main body of `DUAL_CORE_AND_BATTERY_VOLTAGE.md`.

## 8. Notes and limits

- The MCP2515 has only two RX buffers. Never add a sleep or long blocking call before the 250k RX drain in `canCoreTask`.
- Keep 250k RX drain first. Keep TWAI TX non-blocking with zero wait.
- Do not add MCP2515 hardware filters. Software filtering stays in the CAN core.
- CPU1 busy polling depends on the CPU1 idle watchdog being disabled. If watchdog settings change, review this loop.
- LED code 12 stays active for the current boot until `ERRLOG_CLEAR` or reboot, even after new overflows stop. This is expected.
- The fix was verified with heat ON and a CANable on the 250k bus. Long multi-hour soak test is still useful later.
