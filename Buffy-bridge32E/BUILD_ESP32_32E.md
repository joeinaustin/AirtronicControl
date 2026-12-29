# Buffy-Bridge 32E Build Notes — ESP32-DevKit-32E V2.0

## Arduino IDE Board Settings

| Setting | Value |
|---|---|
| Tools -> Board | esp32 -> ESP32 Dev Module (`esp32:esp32:esp32`) |
| Upload Speed | 115200 |
| CPU Frequency | 240 MHz (WiFi/BT) |
| Flash Mode | QIO |
| Flash Size | 4MB (32Mb) |
| Partition Scheme | Default 4MB with spiffs |
| PSRAM | Disabled |

- The board uses a CH340G USB-UART chip. Pick the CH340 COM port. It has no
  native USB.
- Serial monitor baud rate: 115200.
- If upload does not start, hold **BOOT**, tap **EN**, then release **BOOT**.
- Close every serial monitor before flashing.

## Library

- `autowp/autowp-mcp2515@1.3.1` (MCP2515 SPI CAN controller)

## Board-Specific Notes

- Target board: ESP32-DevKit-32E V2.0, 30-pin header, ESP32-WROOM-32E,
  dual-core 240 MHz, 4 MB flash, no PSRAM.
- Board pin map (also in `WIRING_ESP32_32E.md`):
  - MCP2515 (via TXS0108E): INT=18, SCK=19, MOSI=21, MISO=22, CS=23
  - TWAI heater (via SN65HVD230, direct 3.3 V): TX=25, RX=26
  - DS18B20 1-Wire data: DQ=27 (`D27`), 4.7 kohm pull-up to 3V3 (reserved; no read code yet)
  - Notify LED: GPIO 33, active HIGH, 330 ohm resistor to LED anode
- The old S3 pin map does not work on this board: GPIO6, 7 and 10 are not on
  the 30-pin header, and GPIO1 is the UART0 TX/flash pin.
- Base firmware logic came from `Buffy-bridgeV2`. The 32E sketch now also uses
  both cores (core 0 CAN task, core 1 app loop), has a shared RAM CAN data
  file, software 250k filtering (no hardware filters), and the read-only
  `/api/battery` endpoint. See `DUAL_CORE_AND_BATTERY_VOLTAGE.md`.
- MCP pins 18, 19, 21, 22, 23 are grouped on the bottom-right header.
  They are plain GPIO pins; `SPI.begin()` routes SPI through the GPIO matrix.
- The ESP32 classic uses the same `driver/twai.h` driver, `mcp2515` library,
  NVS, and `WebServer` as the S3 build.
- GPIO1 and GPIO3 are UART0 (USB serial/flash). GPIO34, 35, 36 and 39 are
  input-only. GPIO12 and GPIO15 are strapping pins; avoid them. See
  `WIRING_ESP32_32E.md` for all 25 header GPIOs and free expansion pins.

## Compile Status

New project created 2026-12-29 from `Buffy-bridgeV2`. Built 2026-12-29 with
Arduino CLI and ESP32 core 3.3.12, FQBN `esp32:esp32:esp32` (ESP32 Dev Module,
4MB flash, 240 MHz, PSRAM disabled): **compile PASS**. Latest build after the
dual-core / battery voltage change: Flash 1135628 bytes (86%) of 1310720;
RAM 68624 bytes (20%) of 327680. Not flashed and not tested on the 32E board
yet.
