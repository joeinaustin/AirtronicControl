/*
 * MCP2515 + TXS0108E basic communication test
 *
 * ESP32-S3 SuperMini, standalone, direct SPI only. No bridge firmware, TWAI,
 * NVS, or Firefly traffic required. This test intentionally has exactly 20 checks.
 *
 * Target: ESP32-S3 (QFN56), 4MB flash, 2MB PSRAM.
 * Build: esp32:esp32:esp32s3:USBMode=hwcdc,CDCOnBoot=cdc
 *
 * Wiring (S3 SuperMini front header; TXS0108E shifts the MCP2515 5V side):
 *   TXS0108E VCCA = 3V3, VCCB = 5V, GND = common, OE = 3V3 (high/enabled)
 *   TXS A1/B1: ESP GPIO4 (left pin6)   -> MCP SCK
 *   TXS A2/B2: ESP GPIO6 (left pin8)   -> MCP SI/MOSI
 *   TXS A3/B3: ESP GPIO5 (left pin7)   -> MCP SO/MISO
 *   TXS A4/B4: ESP GPIO10 (right pin7) -> MCP CS
 *   TXS A5/B5: ESP GPIO1 (left pin3)   -> MCP INT
 *   MCP VCC = 5V, GND = common, 8MHz crystal, 250k Firefly bus, listen-only.
 *   TWAI heater (if wired): GPIO3/CRX and GPIO7/CTX directly to SN65HVD230,
 *   no level shifter; this test does not use TWAI.
 *
 * The TXS0108E shifts the MCP2515 5V side to 3.3V. Do not add an external
 * MISO divider; the TXS already handles 5V -> 3.3V. Start at 100kHz SPI.
 * Verified: B5/A5 (INT) passes both rails (B5=0 -> GPIO1=0, B5=5V -> GPIO1=1).
 * Test 18 read CS=0; if SPI stays 0xFF, verify GPIO10->A4 and B4->MCP CS.
 *
 * Test 20 is optional. It needs a 10k resistor from ESP GPIO8 to GPIO11
 * (both free S3 front-header pins). GPIO8 is driven, GPIO11 is read, and the
 * pair is checked in both directions. MCP CS is kept high. It runs by default.
 */

#include <SPI.h>

constexpr uint8_t CAN_CS_PIN = 10;
constexpr uint8_t CAN_SCK_PIN = 4;
constexpr uint8_t CAN_MISO_PIN = 5;
constexpr uint8_t CAN_MOSI_PIN = 6;
constexpr uint8_t CAN_INT_PIN = 1;

constexpr uint8_t LOOPBACK_OUT_PIN = 8;
constexpr uint8_t LOOPBACK_IN_PIN = 11;

constexpr uint32_t CLK_100K = 100000U;
constexpr uint32_t CLK_500K = 500000U;
constexpr uint32_t CLK_1M = 1000000U;
constexpr uint32_t CLK_10M = 10000000U;

constexpr uint8_t REG_CANSTAT = 0x0E;
constexpr uint8_t REG_CANCTRL = 0x0F;
constexpr uint8_t REG_CNF1 = 0x2A;
constexpr uint8_t REG_CNF2 = 0x29;
constexpr uint8_t REG_CNF3 = 0x28;
constexpr uint8_t REG_CANINTE = 0x2B;
constexpr uint8_t REG_CANINTF = 0x2C;
constexpr uint8_t REG_EFLG = 0x2D;
constexpr uint8_t REG_RXB0CTRL = 0x60;
constexpr uint8_t REG_RXB1CTRL = 0x70;

constexpr uint8_t MODE_CONFIG = 0x80;
constexpr uint8_t MODE_LISTEN = 0x60;
constexpr uint8_t OPMOD_MASK = 0xE0;

constexpr bool LOOPBACK_TEST_ENABLED = true;

int passed = 0;
int failed = 0;
int skipped = 0;

void report(uint8_t id, const char* name, bool ok, const char* detail) {
  Serial.printf("[%02d/20] %s  %-52s %s\n", id, ok ? "PASS" : "FAIL", name, detail);
  if (ok) passed++;
  else failed++;
}

void reportSkip(uint8_t id, const char* name, const char* detail) {
  Serial.printf("[%02d/20] SKIP  %-52s %s\n", id, name, detail);
  skipped++;
}

uint8_t readReg(uint8_t address, uint32_t hz) {
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE0));
  SPI.transfer(0x03);  // READ
  SPI.transfer(address);
  uint8_t value = SPI.transfer(0x00);
  SPI.endTransaction();
  digitalWrite(CAN_CS_PIN, HIGH);
  delayMicroseconds(2);
  return value;
}

void writeReg(uint8_t address, uint8_t value, uint32_t hz) {
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE0));
  SPI.transfer(0x02);  // WRITE
  SPI.transfer(address);
  SPI.transfer(value);
  SPI.endTransaction();
  digitalWrite(CAN_CS_PIN, HIGH);
  delayMicroseconds(5);
}

void bitModify(uint8_t address, uint8_t mask, uint8_t data, uint32_t hz) {
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE0));
  SPI.transfer(0x05);  // BITMOD
  SPI.transfer(address);
  SPI.transfer(mask);
  SPI.transfer(data);
  SPI.endTransaction();
  digitalWrite(CAN_CS_PIN, HIGH);
  delayMicroseconds(5);
}

void resetMcp(uint32_t hz) {
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.beginTransaction(SPISettings(hz, MSBFIRST, SPI_MODE0));
  SPI.transfer(0xC0);  // RESET
  SPI.endTransaction();
  digitalWrite(CAN_CS_PIN, HIGH);
  delay(10);
}

bool setMode(uint32_t hz, uint8_t mode) {
  bitModify(REG_CANCTRL, OPMOD_MASK, mode, hz);
  delay(1);
  return (readReg(REG_CANSTAT, hz) & OPMOD_MASK) == mode;
}

bool configure250k8M(uint32_t hz) {
  if (!setMode(hz, MODE_CONFIG)) return false;

  // MCP8MHz_250kBPS_CFG1/2/3 from the autowp-mcp2515 library.
  writeReg(REG_CNF1, 0x00, hz);
  writeReg(REG_CNF2, 0xB1, hz);
  writeReg(REG_CNF3, 0x85, hz);

  // Match the library reset receive setup: standard-only RX, BUKT on RXB0.
  writeReg(REG_RXB0CTRL, 0x04, hz);
  writeReg(REG_RXB1CTRL, 0x01, hz);

  if (!setMode(hz, MODE_LISTEN)) return false;
  delay(1);
  return (readReg(REG_CANSTAT, hz) & OPMOD_MASK) == MODE_LISTEN;
}

bool basicWriteRead(uint32_t hz) {
  if (!setMode(hz, MODE_CONFIG)) return false;

  writeReg(REG_CANINTE, 0x00, hz);
  bool ok0 = readReg(REG_CANINTE, hz) == 0x00;

  writeReg(REG_CANINTE, 0x03, hz);
  bool ok3 = readReg(REG_CANINTE, hz) == 0x03;

  bool okMode = setMode(hz, MODE_LISTEN);
  return ok0 && ok3 && okMode;
}

bool loopbackPair(uint8_t outPin, uint8_t inPin, int &highLevel, int &lowLevel) {
  pinMode(outPin, OUTPUT);
  digitalWrite(outPin, LOW);
  pinMode(inPin, INPUT);
  delay(1);

  digitalWrite(outPin, HIGH);
  delay(1);
  highLevel = digitalRead(inPin);

  digitalWrite(outPin, LOW);
  delay(1);
  lowLevel = digitalRead(inPin);

  pinMode(outPin, INPUT);
  pinMode(inPin, INPUT);
  delay(1);
  return highLevel == HIGH && lowLevel == LOW;
}

void setup() {
  Serial.begin(115200);
  delay(300);

  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN);

  Serial.println("MCP2515 / TXS0108E basic communication test");
  Serial.println("Wiring: TXS VCCA=3V3 VCCB=5V GND=common OE=3V3");
  Serial.println("A1/B1 SCK=GPIO4  A2/B2 MOSI=GPIO6  A3/B3 MISO=GPIO5  A4/B4 CS=GPIO10  A5/B5 INT=GPIO1");
  Serial.println("MCP VCC=5V, 8MHz crystal, 250k Firefly bus, listen-only. No external MISO divider.");
  Serial.println("Test 20: GPIO8 <-> GPIO11 through 10k; MCP CS stays high.");

  uint8_t stat = readReg(REG_CANSTAT, CLK_100K);
  bool ok = (stat != 0x00 && stat != 0xFF);
  char detail[96];
  if (stat == 0x00)
    snprintf(detail, sizeof(detail), "CANSTAT=0x00 (no MISO drive / stuck low?)");
  else if (stat == 0xFF)
    snprintf(detail, sizeof(detail), "CANSTAT=0xFF (MISO pulled high / no drive?)");
  else
    snprintf(detail, sizeof(detail), "CANSTAT=0x%02X", stat);
  report(1, "Initial CANSTAT read at 100kHz", ok, detail);

  resetMcp(CLK_100K);
  stat = readReg(REG_CANSTAT, CLK_100K);
  ok = (stat & OPMOD_MASK) == MODE_CONFIG;
  snprintf(detail, sizeof(detail), "CANSTAT=0x%02X (expect 0x80 config)", stat);
  report(2, "MCP reset instruction", ok, detail);

  ok = setMode(CLK_100K, MODE_CONFIG);
  stat = readReg(REG_CANSTAT, CLK_100K);
  snprintf(detail, sizeof(detail), "CANSTAT=0x%02X (expect 0x80)", stat);
  report(3, "BITMOD to config mode", ok, detail);

  writeReg(REG_CANINTE, 0x00, CLK_100K);
  uint8_t rb = readReg(REG_CANINTE, CLK_100K);
  report(4, "Write/readback CANINTE=0x00", rb == 0x00,
         (rb == 0x00) ? "readback 0x00" : "readback mismatch");

  writeReg(REG_CANINTE, 0x03, CLK_100K);
  rb = readReg(REG_CANINTE, CLK_100K);
  report(5, "Write/readback CANINTE=0x03", rb == 0x03,
         (rb == 0x03) ? "readback 0x03" : "readback mismatch");

  ok = setMode(CLK_100K, MODE_LISTEN);
  stat = readReg(REG_CANSTAT, CLK_100K);
  snprintf(detail, sizeof(detail), "CANSTAT=0x%02X (expect 0x60)", stat);
  report(6, "BITMOD to listen-only", ok, detail);

  ok = configure250k8M(CLK_100K);
  report(7, "Configure 250k/8MHz + listen-only", ok,
         "CNF1=00 CNF2=B1 CNF3=85; RXB0=04 RXB1=01");

  uint8_t cnf1 = readReg(REG_CNF1, CLK_100K);
  uint8_t cnf2 = readReg(REG_CNF2, CLK_100K);
  uint8_t cnf3 = readReg(REG_CNF3, CLK_100K);
  ok = (cnf1 == 0x00 && cnf2 == 0xB1 && cnf3 == 0x85);
  snprintf(detail, sizeof(detail), "CNF1=0x%02X CNF2=0x%02X CNF3=0x%02X (expect 00 B1 85)",
           cnf1, cnf2, cnf3);
  report(8, "Readback 250k/8MHz CNF registers", ok, detail);

  uint8_t intf = readReg(REG_CANINTF, CLK_100K);
  uint8_t eflg = readReg(REG_EFLG, CLK_100K);
  ok = (intf == 0x00 && eflg == 0x00);
  snprintf(detail, sizeof(detail), "CANINTF=0x%02X EFLG=0x%02X (expect 00/00)", intf, eflg);
  report(9, "Interrupt/error flags clear", ok, detail);

  uint8_t rxb0 = readReg(REG_RXB0CTRL, CLK_100K);
  uint8_t rxb1 = readReg(REG_RXB1CTRL, CLK_100K);
  ok = (rxb0 == 0x04 && rxb1 == 0x01);
  snprintf(detail, sizeof(detail), "RXB0CTRL=0x%02X RXB1CTRL=0x%02X (expect 04/01)", rxb0, rxb1);
  report(10, "Readback RX buffer control registers", ok, detail);

  stat = readReg(REG_CANSTAT, CLK_100K);
  bool stable = true;
  for (int i = 0; i < 32; i++) {
    uint8_t v = readReg(REG_CANSTAT, CLK_100K);
    if (v != stat) stable = false;
  }
  ok = stable && stat == MODE_LISTEN;
  snprintf(detail, sizeof(detail), "CANSTAT=0x%02X over 32 reads (expect 0x60)", stat);
  report(11, "CANSTAT read stability at 100kHz", ok, detail);

  bool ok12 = basicWriteRead(CLK_500K);
  report(12, "Basic write/readback at 500kHz", ok12,
         "CANINTE 0/3 + return to listen mode");

  bool ok13 = configure250k8M(CLK_500K);
  report(13, "Full 250k/8MHz config at 500kHz", ok13,
         "CNF + RX controls + listen mode");

  bool ok14 = basicWriteRead(CLK_1M);
  report(14, "Basic write/readback at 1MHz", ok14,
         "CANINTE 0/3 + return to listen mode");

  bool ok15 = configure250k8M(CLK_1M);
  report(15, "Full 250k/8MHz config at 1MHz", ok15,
         "CNF + RX controls + listen mode");

  bool ok16 = basicWriteRead(CLK_10M);
  report(16, "Basic write/readback at 10MHz", ok16,
         "CANINTE 0/3 + return to listen mode");

  bool ok17 = configure250k8M(CLK_10M);
  report(17, "Full 250k/8MHz config at 10MHz", ok17,
         "CNF + RX controls + listen mode");

  bool restored = setMode(CLK_100K, MODE_LISTEN);
  uint8_t statA = readReg(REG_CANSTAT, CLK_100K);
  uint8_t statB = readReg(REG_CANSTAT, CLK_100K);
  bool csHigh = digitalRead(CAN_CS_PIN) == HIGH;
  ok = restored && csHigh && statA == MODE_LISTEN && statB == MODE_LISTEN;
  snprintf(detail, sizeof(detail), "CS=%d restored=%d CANSTAT=0x%02X/0x%02X (expect 1/1/0x60/0x60)",
           digitalRead(CAN_CS_PIN), restored, statA, statB);
  report(18, "CS idle high + CANSTAT stable at 100kHz", ok, detail);

  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  delay(5);
  int intLevel = digitalRead(CAN_INT_PIN);
  ok = (intLevel == HIGH);
  report(19, "INT pin idle high", ok,
         (intLevel == HIGH) ? "HIGH" : "LOW (check INT/pull-up/TXS B5-A5)");

  if (LOOPBACK_TEST_ENABLED) {
    Serial.println("Test 20: GPIO8 <-> GPIO11 through 10k; MCP CS stays high.");
    int hi1, lo1, hi2, lo2;
    bool ok1 = loopbackPair(LOOPBACK_OUT_PIN, LOOPBACK_IN_PIN, hi1, lo1);
    bool ok2 = loopbackPair(LOOPBACK_IN_PIN, LOOPBACK_OUT_PIN, hi2, lo2);
    ok = ok1 && ok2;
    snprintf(detail, sizeof(detail),
             "8->11 high/low=%d/%d, 11->8 high/low=%d/%d (expect 1/0/1/0)",
             hi1, lo1, hi2, lo2);
    report(20, "ESP GPIO loopback (GPIO8<->GPIO11 via 10k)", ok, detail);
  } else {
    reportSkip(20, "ESP GPIO loopback (GPIO8<->GPIO11 via 10k)",
               "SKIP: 10k not installed between GPIO8 and GPIO11");
  }

  Serial.printf("\nSUMMARY: %d passed, %d skipped, %d failed\n", passed, skipped, failed);
  if (failed == 0)
    Serial.println("RESULT: all enabled checks passed.");
  else
    Serial.println("RESULT: review FAIL lines and the README interpretation.");
}

void loop() {
  // Repeat the suite so the full results can be captured after reset/flash.
  delay(5000);
  ESP.restart();
}
