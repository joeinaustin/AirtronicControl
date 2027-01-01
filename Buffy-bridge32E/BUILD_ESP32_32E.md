# Buffy-Bridge 32E Build Notes — ESP32-DevKit-32E V2.0

## Arduino IDE Board Settings

| Setting | Value |
|---|---|
| Tools -> Board | esp32 -> ESP32 Dev Module (`esp32:esp32:esp32`) |
| Upload Speed | 115200 |
| CPU Frequency | 240 MHz (WiFi/BT) |
| Flash Mode | QIO |
| Flash Size | 4MB (32Mb) |
| Partition Scheme | **Huge APP (3MB No OTA/1MB SPIFFS)** — required for the BLE firmware (`PartitionScheme=huge_app`) |
| PSRAM | Disabled |

- The board uses a CH340G USB-UART chip. Pick the CH340 COM port. It has no
  native USB.
- Serial monitor baud rate: 115200.
- If upload does not start, hold **BOOT**, tap **EN**, then release **BOOT**.
- Close every serial monitor before flashing.

## Library

- `autowp/autowp-mcp2515@1.3.1` (MCP2515 SPI CAN controller)
- `h2zero/NimBLE-Arduino@2.6.1` (light BLE stack for the Android app; install with Library Manager or `arduino-cli lib install "NimBLE-Arduino@2.6.1"`)

## Board-Specific Notes

- Target board: ESP32-DevKit-32E V2.0, 30-pin header, ESP32-WROOM-32E,
  dual-core 240 MHz, 4 MB flash, no PSRAM.
- Board pin map (also in `WIRING_ESP32_32E.md`):
  - MCP2515 (via TXS0108E): INT=18, SCK=19, MOSI=21, MISO=22, CS=23
  - TXS0108E channels (2026-12-29): INT `D18-A8/B8`, SCK `D19-A7/B7`,
    MOSI `D21-A6/B6`, MISO `D22-A5/B5`, CS `D23-A4/B4`. `A1`-`A3`/`B1`-`B3` are
    spare. Keep 3.3 V on side A (VCCA) and 5 V on side B (VCCB).
  - TWAI heater (via SN65HVD230, direct 3.3 V): TX=26, RX=25. Confirmed 2026-12-30: GPIO 26 (D26) -> CTX, GPIO 25 (D25) <- CRX.
  - DS18B20 1-Wire data: DQ=27 (`D27`), 4.7 kohm pull-up to 3V3 (used by `serviceDs18b20()` and serial `DS18B20`)
  - Notify LED: GPIO 33, active HIGH, 330 ohm resistor to LED anode
  - Wireless master switch: `D35` (GPIO 35, input only), external 10 kOhm pull-up to 3V3, switch to GND. HIGH = BLE and Wi-Fi ON; LOW = both OFF (logic reversed 2027-01-01; see `WIRING_ESP32_32E.md` section 2e).
- The old S3 pin map does not work on this board: GPIO6, 7 and 10 are not on
  the 30-pin header, and GPIO1 is the UART0 TX/flash pin.
- Base firmware logic came from `Buffy-bridgeV2`. The 32E sketch uses both
  cores: **CAN task on core 1 at priority 10** and **app loop on core 0** via
  `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`). It has a shared RAM CAN data file,
  software 250k filtering (no hardware filters), non-blocking TWAI TX, RX drain
  first, and the read-only `/api/battery` endpoint. MCP2515 SPI probes **1 MHz
  first** (boot confirms 1,000,000 Hz), then 500 kHz, 100 kHz, and 10 MHz
  fallback. See `DUAL_CORE_AND_BATTERY_VOLTAGE.md` and
  `CORE_FIX_2026-12-31_RX_OVERFLOW.md`. The current battery decoder reads only
  the 12 V chassis battery (6-18 V); the 53 V house battery source and solar
  are noted for later work.
- MCP pins 18, 19, 21, 22, 23 are grouped on the bottom-right header.
  They are plain GPIO pins; `SPI.begin()` routes SPI through the GPIO matrix.
- The ESP32 classic uses the same `driver/twai.h` driver, `mcp2515` library,
  NVS, and `WebServer` as the S3 build.
- GPIO1 and GPIO3 are UART0 (USB serial/flash). GPIO34, 35, 36 and 39 are
  input-only. GPIO12 and GPIO15 are strapping pins; avoid them. See
  `WIRING_ESP32_32E.md` for all 25 header GPIOs and free expansion pins.

## Reference images

In this folder: `esp32-s32e.png`, `TXS0108E.png`, `MCP2515.png`. See
`WIRING_ESP32_32E.md` for the pin labels and channel map.

## Compile Status

**2026-12-31 (latest: NimBLE BLE stack + boot RX overflow / low-memory fix + no-TX test fix):** compile PASS with esp32 core 3.3.12, `PartitionScheme=huge_app`, and NimBLE-Arduino 2.6.1: flash **1,427,448 bytes (45%)**, RAM **78,580 bytes (23%)**. Static RAM dropped 5,840 bytes from the classic `BLEDevice` build (1,933,283 bytes / 84,420 bytes). Not flashed, not tested on hardware, web page not viewed.

New project created 2026-12-29 from `Buffy-bridgeV2`. Built 2026-12-29 with
Arduino CLI and ESP32 core 3.3.12, FQBN `esp32:esp32:esp32` (ESP32 Dev Module,
4MB flash, 240 MHz, PSRAM disabled): **compile PASS**. Latest build after the
serial test command change: Flash 1146376 bytes (87%) of 1310720; RAM 68672
bytes (20%) of 327680. The TXS0108E channel reorder after that changed only a
comment, so it was not built again.

**Earlier flash 2026-12-30 (before the 2026-12-31 core fix):** compile PASS,
flash 1146392 bytes (87%), RAM 68672 bytes (20%). Upload to COM9 PASS
(ESP32-D0WD-V3 rev 3.1, 240 MHz, hash verified, hard reset). No-TX serial test
script: **47 passed, 0 failed**. `SELFTEST` 48 pass, 0 fail. `MCP LOOPBACK`
PASS and `MCP TEST` PASS at the old 100000 Hz SPI. `CANCORE` then showed the
CAN task on core 0. `BATTERYTEST`, `SOFTFILTERTEST`, `TXQUEUE`, `TESTLIST`
PASS. `CANFILETEST 3` failed only because no CAN frames came in (the 250k bus
was silent; `LISTEN250KF` saw 0 frames). No TX test was run. The boot log was
not captured through the DTR reset. Superseded by the 2026-12-31 core-fix build
below.

**DS18B20 serial probe added + reflashed 2026-12-30:** added `#include <OneWire.h>`
and serial command `DS18B20` (alias `TEMP_SENSOR`) on `D27` (GPIO 27). Compile
PASS: flash 1149640 bytes (87%), RAM 68672 bytes (20%). Upload to COM9 PASS
(hash verified, hard reset). Serial `DS18B20`: ROM `28FFEAEAB21605F7`, family
0x28, CRC OK, raw 401, **25.06 C (77.11 F)**, `PASS sensors=1 pin=D27`.
`MCP LOOPBACK`: PASS (id `0x19FFE098`, data `DEADBEEF`). No web page and no CAN
TX added; the temperature is not used by bridge logic.

**DS18B20 ambient heat test + API page added (2026-12-30, compiled, NOT FLASHED):**
`serviceDs18b20()` samples the sensor on D27 in `loop()` (no 750 ms block) and
keeps a fresh reading in C/F. Serial `OEM_HEAT_DS [F]` (aliases `oem_ds`,
`oem_heat_ts`) runs the OEM start heat path with DS18B20 ambient instead of the
Firefly. New `/test-500k` button "OEM heat with DS18B20 ambient" uses the
existing Setpoint box. New `GET /api/temperature` JSON and the `/api` page show
DS18B20 temperature, Firefly ambient, and Firefly setpoint. Compile PASS:
flash 1157616 bytes (88%), RAM 68720 bytes (20%). Flashed COM9 PASS (hash
verified, hard reset). Fixed `OEM_HEAT_DS` bad-setpoint message buffer
(24 -> 192 bytes), rebuilt and reflashed COM9 PASS. No-TX serial test script:
**49 passed, 0 failed** (`DS18B20 probe PASS` 27.75 C / 81.95 F,
`OEM HEAT DS bad setpoint rejected`, `MCP LOOPBACK` PASS, `MCP TEST` PASS).
No TX test, heat run, UI button view, or API page check was done.

**TWAI GPIO fix + pin loopback (2026-12-30):** a simple standalone TWAI
listen-only sketch received about 270 heater frames in 5 s with `TX=26, RX=25`
and 0 frames with `TX=25, RX=26`. The bridge now uses `FIREFLY_TWAI_TX_PIN 26`
and `FIREFLY_TWAI_RX_PIN 25`. Added serial command `PINLOOP` (aliases
`pin_loop`, `twai_loop`, `d25d26`): it removes TWAI, drives GPIO25, reads
GPIO26, checks LOW/HIGH and 20 toggles, then restores TWAI. Direct D25-D26
jumper test passed (0 mismatches, TWAI restore OK). Compile PASS: flash
1158612 bytes (88%), RAM 68720 bytes (20%). Reflashed COM9 PASS. `LISTEN500`
read-only test then heard heater frames: 291 frames in 10 s, heater status age
63 ms, heartbeat age 24 ms, `heaterState=0x21`, `twaiErr=0`, `tx500=0`.
TX, heat, and web tests were still pending at that point.

**Core fix: RX overflow + room temperature timeout (2026-12-31, FLASHED, verified with heat ON):**
moved `canCoreTask` to **core 1 at priority 10**, moved the Arduino app loop to
**core 0** via new `build_opt.h` (`-DARDUINO_RUNNING_CORE=0`), replaced
`vTaskDelay(1)` with `taskYIELD()`, moved MCP2515 250k RX drain first, made TWAI
500k TX non-blocking (`xQueuePeek` + `twai_transmit(&m, 0)`, max 8 per loop),
and changed the SPI probe order to **1,000,000 Hz first** (`{1000000, 500000,
100000, 10000000}`). Boot logs: `[CORE] app loop running on core 0`,
`[CORE] CAN task started on core 1 only (priority 10)...`, and `[MCP MODE]
NORMAL ... at 1000000 Hz SPI`. Compile PASS: flash **1,158,936 bytes (88%)**,
RAM **68,720 bytes (20%)**. Flashed COM9 PASS, hash verified, boot 34. Verified
with heat ON: `rxOverflows=0`, `dropped=0`, `ERRLOG` 0 entries, `roomFresh=1`,
`heaterState=0x09`, `txFailed=0`, `CANCORE core=1`; stable run `rx250All=35398`,
`tx500=8482`; boot burst 912 TX frames with 0 overflows; CANable 250k room
frames 14-16 per 15 s, max gap 2.015 s. Full notes:
`CORE_FIX_2026-12-31_RX_OVERFLOW.md`.

## BLE GATT added (2026-12-31, compiled, NOT flashed)

- The sketch included `BLE.h` (arduino-esp32 core 4.0.0 BLE library, new
  `BLE` singleton API; replaced later the same day by the classic `BLEDevice`
  API so the sketch builds on esp32 core 3.3.12) and starts a read-only BLE GATT
  server after the web server starts. Device name: `Buffy-Bridge-32E`.
- Service `6f1a0001-7d3b-4c2e-9b41-425546465900` with four READ+NOTIFY
  characteristics (compact JSON, refreshed every 1 s and notified while a client
  is connected): status `6f1a0002-...`, battery `6f1a0003-...`, temperature
  `6f1a0004-...`, DC values `6f1a0005-...` (full UUIDs end in
  `-7d3b-4c2e-9b41-425546465900`). No write characteristic exists: BLE cannot
  send CAN frames or change bridge state. Preferred MTU 512.
- **Partition scheme change required:** with BLE the sketch is 2,000,969 bytes
  (63%) and does not fit the old 1,310,720-byte app partition. Build with
  `Tools -> Partition Scheme: Huge APP (3MB No OTA/1MB SPIFFS)`
  (`esp32:esp32:esp32:PartitionScheme=huge_app`, 3,145,728 byte app).
  Global variables: 87,152 bytes (26%).
- Build command used on this PC (arduino-cli 1.6.1, core 4.0.0):
  `arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=huge_app --libraries D:\Users\temp\Documents\Arduino\AirtronicControl\libraries Buffy-bridge32E`.
- **Flashed to COM21 PASS (2026-12-31, hash verified, boot 4).** Boot log shows
  `[BLE] Advertising as Buffy-Bridge-32E, service
  6f1a0001-7d3b-4c2e-9b41-425546465900 (read-only GATT, 4 characteristics)`.
- No-TX serial test on the BLE build (`-SkipMcpTest`): **37 passed, 8 failed**
  (same bench-only failures: DS18B20 and MCP2515 not connected). SELFTEST 48/0.
- **Heap note:** free heap after BLE start is only **36,088 bytes, largest block
  19,444** (was 197,884 before BLE on the 32E). Watch heap under Wi-Fi + BLE
  load; the low-heap error threshold is 20 kB.
- Superseded later the same day by the Wi-Fi control + pairing build below; the read-only BLE build was tested on hardware (serial) but never with a phone.

## BLE Wi-Fi control + pairing added (2026-12-31, flashed COM21, tested)

- **Wi-Fi on/off saved in NVS** (`wifi_on`, default ON). OFF stops the web server
  and AP (`WiFi.mode(WIFI_OFF)`); BLE and USB serial keep working. ON restarts AP
  and web server. Saved state is restored at boot (if OFF, boot has no Wi-Fi).
- **Web page:** Home and Settings pages have a red **Turn Wi-Fi OFF** button
  (confirm popup). The reply leaves first; the change applies 1.2 s later.
  `/api/status` has `wifiOn: "true"|"false"`; BLE status JSON has `"wifiOn":true|false`.
- **USB serial backup (works even when DEBUG is OFF):** `wifi on`, `wifi off`,
  `wifi status`, `paircode <6 digits>`, `pairclear`. Web `/api/action` also accepts
  `wifi on`, `wifi off`, `paircode ...`, `pairclear`.
- **BLE pairing:** LE Secure Connections + bonding + MITM passkey.
  `DisplayOnly` IO capability: the phone shows the code prompt. Pair code is 6
  digits (Bluetooth limit), default **222333** (phone keypad form of AP default
  `abcdef`). Saved in NVS `ble_code`; change on `/settings` ("BLE Pair Code") or
  serial `paircode`. Changing it calls `setStaticPassKey` and clears all bonded
  phones. `/settings/reset` also resets the code and clears bonds.
- **New secure control characteristic** `6f1a0006-7d3b-4c2e-9b41-425546465900`
  (READ+WRITE, `ReadAuthenticated | WriteAuthenticated`). Write text `wifi on` /
  `wifi off`; read returns `{"ok":true,"wifiOn":...,"msg":"..."}`. The write
  callback only sets a flag; `loop()` does the NVS save and radio change. BLE
  still cannot send CAN frames or change bridge/heater state.
- Compile PASS (arduino-cli 1.6.1, `PartitionScheme=huge_app`): flash
  **2,014,829 bytes (64%)**, RAM **87,264 bytes (26%)**.
- **Flashed to COM21 PASS (2026-12-31, hash verified).** Boot log: `[WIFI] Saved
  state: ON`, `[BLE] Pair code: 222333`, AP `http://192.168.4.1/`, `[BLE]
  Advertising as Buffy-Bridge-32E ... (4 read + 1 secure control, pair code
  222333)`. Heap with Wi-Fi + BLE + security on: **35,084 free, largest 19,444**.
- **Serial Wi-Fi test PASS:** `wifi off` -> `[WIFI] OFF: ... WiFi mode=0 (0=off),
  free heap 73888` (Wi-Fi radio off, +38 kB heap, BLE still advertising). Reset ->
  boot with `[WIFI] Saved state: OFF`, ready with Wi-Fi OFF, BLE advertising. Then
  `wifi on` -> AP back up, heap back to 35,084. Reboot -> saved ON.
- No-TX serial test `test_serial.ps1 -Port COM21`: **40 passed, 9 failed** (same
  bench-only failures as before: DS18B20 not connected, MCP2515 not connected;
  SELFTEST PASS).
- **Tested with the app:** phone (app 0.4.2) scans, connects, pairs with code
  `222333`, gets live data and turns Wi-Fi ON/OFF over BLE. Old Android 5.1.1
  tablet with app 0.4.4: user says "looks good for a 1st test".
- Not yet tested: web **Turn Wi-Fi OFF** button, `/settings` BLE pair-code change
  + bond clear, and a long heap soak (35 kB free with Wi-Fi + BLE + security on;
  Wi-Fi OFF frees about 38 kB).

## D35 wireless switch + saved AP password + BLE API port (2026-12-31, compiled only, NOT flashed)

- **D35 wireless switch:** `D35` (GPIO 35, input only, external 10 kOhm pull-up
  to 3V3, switch to GND) now controls BLE and Wi-Fi together. HIGH = ON, LOW =
  OFF (logic reversed 2027-01-01). Read at boot and every 5 s. OFF stops BLE (classic `BLEDevice::deinit`)
  and the Wi-Fi AP/web server without changing the saved Wi-Fi choice. ON
  restarts BLE and the saved Wi-Fi state. While OFF, `wifi on` over serial,
  web, or BLE is refused. Boot log: `[SWITCH] D35 wireless switch: ON|OFF` and
  `[SWITCH] D35 wireless switch ON|OFF: ...` on change.
- **Saved AP password:** `/settings` now has an **AP Password** field (8 to 63
  printable ASCII characters, leave empty to keep the current one). Saved in
  NVS `bridge`/`ap_pass`; never returned by `/api/settings` or printed. Changing
  it restarts the AP after the reply leaves (clients disconnect). Reset restores
  `abcdefgh`. The BLE pair code stays a separate saved value (`ble_code`,
  default `222333`) with its own field. Neither value affects the other.
- **BLE API port:** the pulled firmware used the new core 4.0.0 `<BLE.h>`
  singleton API, which is not installed on this PC (only esp32 core 3.3.12 is
  available here). The BLE layer now uses **NimBLE-Arduino 2.6.1**
  (`NimBLEDevice` API). This replaces the first classic `BLEDevice` port, whose
  Bluedroid stack left too little RAM and caused boot RX overflow and low-memory
  errors (LED codes 12 and 16). Device name, service UUID, four READ+NOTIFY
  characteristics, the secure control characteristic, and JSON formats are
  unchanged, so `BuffyAndroidApp/` 0.4.4 stays compatible. The control
  characteristic requires an encrypted, authenticated (MITM) link:
  `READ_ENC | WRITE_ENC | READ_AUTHEN | WRITE_AUTHEN`.
- **Boot RX overflow fix:** the CAN task now starts before MCP2515 enters NORMAL
  mode, and BLE starts before the MCP2515 is initialized. BLE NVS/flash work can
  no longer stall the 250k RX drain once frames can arrive.
- **No-TX serial test fix:** `test_serial.ps1` now sends `RESET_PASSIVE` and
  checks `live=0` after boot, before any test. It also uses `test_heat 40`
  (rejected out of range) instead of a bare `test_heat` that could start heat
  when Firefly ambient is fresh.
- **Status JSON:** `wirelessSwitchOn` added to `/api/status`, `/api/settings`,
  and the BLE status JSON (`true`/`false`; string `"true"`/`"false"` in
  `/api/status`).
- **Build on this PC (classic `BLEDevice` build, superseded by NimBLE below):**
  esp32 core 3.3.12, FQBN
  `esp32:esp32:esp32:UploadSpeed=115200,PartitionScheme=huge_app`. Compile
  **PASS**: flash **1,933,283 bytes (61%)** of 3,145,728, RAM **84,420 bytes
  (25%)** of 327,680.
- **NimBLE fix build:** NimBLE-Arduino 2.6.1, `build_opt.h` disables
  the unused central/observer roles and sets max connections to 1. Compile
  **PASS**: flash **1,427,448 bytes (45%)**, RAM **78,580 bytes (23%)**.
  Flashed to COM11 (hash verified): boot heap **91,016 bytes free**
  (largest 77,812), no boot RX overflow. The no-TX test ran 50 passed / 1 failed
  because the expected message text was truncated in the test pattern.
- **MCP2515 lock fix (latest, compiled only, NOT flashed):** moved MCP2515 init
  and diagnostic serial prints outside the shared SPI/CAN lock (`mcpInitOn`,
  `setMcpFilterConfig`, `mcpInitAny`, `mcpProbeComms`, `mcpResetToIdle`,
  `mcpRunLoopback`, `twaiResetToIdle`). The CAN task can now drain the 250k chip
  while logs print, which stops the code 12 overflows during `LISTEN250K` and
  `MCP TEST`. Also fixed the `test_heat 40` expected text in `test_serial.ps1`.
  Compile **PASS**: flash **1,427,780 bytes (45%)**, RAM **78,580 bytes (23%)**.
  **Not flashed.**
- **Android wrapper added:** `BuffyAndroidApp/gradlew`, `gradlew.bat`, and
  `gradle/wrapper/` (Gradle 8.9). Build with `gradlew.bat assembleDebug`.

## App builds (2026-12-31)

- `BuffyAndroidApp/` up to **0.4.4** (package `com.buffy.bridge`, minSdk 21,
  targetSdk 34, v1+v2 signed, APK 835,679 bytes): graphical battery page,
  Settings page with red/gray ranges, landscape/tablet rotation, Wi-Fi control
  card with pairing, scan fixes, GATT request queue. Gradle wrapper files added
  (Gradle 8.9); app code unchanged, APK not rebuilt. See
  `BuffyAndroidApp/README.md`.

## Test run on COM21 (2026-12-31, build 075ff30, before BLE)

- Flash to COM21 PASS (hash verified, boot 2). Boot log: `[CORE] app loop
  running on core 0`, CAN task on core 1, AP `http://192.168.4.1/`,
  `TWAI ready on 500k heater bus`.
- No-TX serial test `test_serial.ps1 -Port COM21`: **40 passed, 9 failed**.
  Passed: DEBUG gating, KILOVER, HELP, SELFTEST (48 pass, 0 fail), STATUS fields,
  error log, frame buffers, SIM_COOLING, STEP/RESET, blocked test guards,
  MCP TEST start/block rules.
- Failed (all bench hardware, not code): DS18B20 `No 1-Wire sensor found on D27`;
  MCP2515 init fails at 1,000,000 Hz and 500,000 Hz (`reset FAIL ERROR_FAIL
  CANSTAT=0x00`), so MCP LOOPBACK, LISTEN250KF, LISTEN250K and MCP TEST fail.
  Check 5 V on TXS0108E VCCB, OE to 3V3, MCP2515 power and SPI wires.
- Android app for this BLE service: `BuffyAndroidApp/` (Kotlin, built 2026-12-31;
  see `BuffyAndroidApp/README.md`; JDK 17, Android SDK, Gradle 8.9 in `D:\Android\`).
