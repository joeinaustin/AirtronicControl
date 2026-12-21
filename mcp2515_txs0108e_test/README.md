# MCP2515 / TXS0108E standalone tests (ESP32-S3)

Two standalone sketches for the ESP32-S3 SuperMini + MCP2515/TJA1050 + TXS0108E
bench. They do not use the bridge firmware, TWAI, NVS, or Firefly traffic.

## Files

- `MCP2515_TXS0108E_BasicTest/MCP2515_TXS0108E_BasicTest.ino` — 20-check SPI/
  register test. Runs at 100k/500k/1M/10M, configures 250k/8MHz listen-only,
  and includes a GPIO8<->GPIO11 10k loopback check (test 20).
- `PinReadTest/PinReadTest.ino` — reads GPIO1 (MCP INT via TXS B5/A5) and logs
  every level change plus a 5 s heartbeat with stable time.

Both sketches were mirrored from
`C:\Users\temp\Documents\Arduino\` so they are available on another computer.

## Wiring (ESP32-S3 SuperMini front header)

- TXS0108E: VCCA=3V3, VCCB=5V, GND common, OE tied to 3V3 (high/enabled,
  measure >=2.1V with the MCP powered). No external MISO divider.
- A1/B1: ESP GPIO4 (left pin6) -> MCP SCK
- A2/B2: ESP GPIO6 (left pin8) -> MCP SI/MOSI
- A3/B3: ESP GPIO5 (left pin7) -> MCP SO/MISO
- A4/B4: ESP GPIO10 (right pin7) -> MCP CS
- A5/B5: ESP GPIO1 (left pin3) -> MCP INT
- MCP VCC=5V, GND common, 8MHz crystal, 250k Firefly bus, listen-only.
- TWAI heater (if wired, not used by these sketches): GPIO3/CRX and GPIO7/CTX
  directly to SN65HVD230 (3.3V, no shifter).

## Build / upload

FQBN: `esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc`

```powershell
arduino-cli compile --fqbn esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc --build-path <build> <sketch folder>
arduino-cli upload -p COM5 --fqbn esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc --input-dir <build> <sketch folder>
```

Replace COM5 with the detected port. Open Serial Monitor at 115200. If the board
stays silent after upload, press RESET or unplug/replug USB. The standalone test
restarts itself every 5 s and repeats the suite.

`PinReadTest` is not a MCP2515 test; it only watches GPIO1. Use it for the
B5 ground/5V probe: disconnect MCP INT from B5, jumper B5 to GND (expect
GPIO1=0), then to 5V (expect GPIO1=1). Leave TXS OE at 3V3.

## Current results (2026-12-20)

- 20-check test: 1 passed (test 20 GPIO loopback), 1 skipped in some captures,
  18 failed. Every MCP2515 read returns `0xFF`; test 18 also reads `CS=0`.
  Test 19 (INT idle) is HIGH most of the time, sometimes LOW.
- B5/A5 verified: B5=0 -> GPIO1=0 and B5=5V -> GPIO1=1. TXS OE, the B5-A5
  channel, and the GPIO1 input path are good.
- Prime suspect for the `0xFF`/`CS=0` pattern: CS (GPIO10 / TXS A4-B4) not
  reaching the MCP, or the MCP not driving MISO (5V rail, RESET, crystal).
  Next: meter B4 while GPIO10 toggles; if B4 does not follow, fix A4-B4/wiring.
  If B4 follows, check MCP 5V/RESET/crystal and B3/A3.
- The main `kilo-bridge/Kilo-Bridge.ino` is still an ESP32-C3 target and has
  not been flashed/hardware-tested. C3-vs-S3 pin mapping is unresolved.