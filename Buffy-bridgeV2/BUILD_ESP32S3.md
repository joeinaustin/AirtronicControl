# Kilo-Bridge Build Notes — ESP32-S3 SuperMini

## Arduino IDE Board Settings

| Setting | Value |
|---------|-------|
| Tools → Board | esp32 → ESP32S3 Dev Module |
| USB CDC On Boot | Enabled |
| USB Mode | Hardware CDC and JTAG |
| Upload Mode | UART0 / Hardware CDC |
| Flash Size | 4MB |
| PSRAM | QSPI PSRAM |

## Library

- `autowp/autowp-mcp2515@1.3.1` (MCP2515 SPI CAN controller)

## Board-Specific Notes

- The ESP32-S3 has native USB; the `ARDUINO_USB_CDC_ON_BOOT` flag behaves differently than on the ESP32-C3. If you use PlatformIO instead of Arduino IDE, omit or adjust the build flag `-DARDUINO_USB_CDC_ON_BOOT=1`.
- GPIO pins: verify SCK/MISO/MOSI/CS (MCP2515) and TX/RX (TWAI heater bus via SN65HVD230) map to your actual S3 SuperMini wiring. The current sketch assumes:
  - MCP2515: CS=10, INT=1, SCK=4, MISO=5, MOSI=6
  - TWAI heater: TX=7, RX=3
- No logic changes are required between ESP32-C3 and ESP32-S3 — TWAI driver, MCP2515 library, NVS, and WebServer all work identically.

## Compile

Latest Buffy-bridge build (2026-12-25, Rule 21, 500k heat-test fix, setpoint clamp removal, all-setpoint range check 41-100 F, test page step buttons, OOR test input reset popup, and unlimited `listen500` stopped manually): compiled locally with Arduino CLI and ESP32 core 3.3.12. ESP32-S3 flash 1097907 bytes (83%), RAM 63724 bytes (19%); ESP32-C3 flash 1200667 bytes (91%), RAM 55040 bytes (16%). Both compile PASS. **The S3 build at commit `1b719dc` was flashed to COM5 on 2026-12-25: upload PASS, hash verify PASS, hard reset, boot log OK (`KILOVER v6 ...`, AP URL, TWAI ready).** The listen500 unlimited change, all-setpoint check and new UI behavior are not heat-tested on hardware yet; new UI not viewed. C3 is compiled only and not flashed. See `README.md` / `COMPUTER_TRANSFER_BUFFY.md` for the full build and flash state.
