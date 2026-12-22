// AmbientOnly - minimal diagnostic: accept ONLY Firefly ambient 0x1FFE0 (RXB0)
// plus the Firefly 0x1FFxx group (RXB1, backup to locate the temp frame), and
// print the decoded ambient temperature. Drops all non-Firefly traffic (e.g. 0x18EBxxxx).
// Board: ESP32-S3 (ESP32S3 Dev Module). 115200 serial.

#include <Arduino.h>
#include <SPI.h>
#include <mcp2515.h>

#define CAN_CS_PIN   10
#define CAN_INT_PIN  1
#define CAN_SCK_PIN  4
#define CAN_MISO_PIN 5
#define CAN_MOSI_PIN 6
#define CAN_CRYSTAL  MCP_8MHZ

static const uint32_t ID_AMBIENT = 0x1FFE0UL;
static const uint8_t  FIREFLY_INSTANCE = 0;

MCP2515 can100k(CAN_CS_PIN, 100000, &SPI);
MCP2515 can500k(CAN_CS_PIN, 500000, &SPI);
MCP2515 can1M (CAN_CS_PIN, 1000000, &SPI);
MCP2515 can10M(CAN_CS_PIN, 10000000, &SPI);
MCP2515* can = nullptr;
static uint32_t activeClock = 0;
static bool canReady = false;

static uint8_t rdReg(uint8_t addr, uint32_t clock) {
  SPI.beginTransaction(SPISettings(clock, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW); SPI.transfer(0x03); SPI.transfer(addr);
  uint8_t v = SPI.transfer(0); digitalWrite(CAN_CS_PIN, HIGH);
  SPI.endTransaction(); return v;
}
static void wrReg(uint8_t addr, uint8_t v, uint32_t clock) {
  SPI.beginTransaction(SPISettings(clock, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW); SPI.transfer(0x02); SPI.transfer(addr); SPI.transfer(v);
  digitalWrite(CAN_CS_PIN, HIGH); SPI.endTransaction();
}

// Proven autowp-mcp2515 pattern (issue #90): configure BOTH masks and ALL SIX
// filters in CONFIG mode, or unfiltered IDs pass. Ambient 0x1FFE0 == 0x0001FFE0,
// mask 0x1FFFFFFF = exact 29-bit match.
static void setupFilters(uint32_t clock) {
  (void)clock;
  if (!can) return;

  bool ok = true;
  ok = (can->setFilterMask(MCP2515::MASK0, true, 0x1FFFFFFFUL) == MCP2515::ERROR_OK) && ok;
  ok = (can->setFilterMask(MCP2515::MASK1, true, 0x1FFFFFFFUL) == MCP2515::ERROR_OK) && ok;
  for (uint8_t i = 0; i < 6; i++) {
    ok = (can->setFilter((MCP2515::RXF)i, true, 0x0001FFE0UL) == MCP2515::ERROR_OK) && ok;
  }

  // Read back in configuration mode (filter/mask registers read 0 otherwise).
  Serial.printf("[FILTER] F0=%02X/%02X/%02X/%02X F1=%02X/%02X/%02X/%02X\n",
    rdReg(0x00,activeClock),rdReg(0x01,activeClock),rdReg(0x02,activeClock),rdReg(0x03,activeClock),
    rdReg(0x04,activeClock),rdReg(0x05,activeClock),rdReg(0x06,activeClock),rdReg(0x07,activeClock));
  Serial.printf("[FILTER] F2=%02X/%02X/%02X/%02X F3=%02X/%02X/%02X/%02X\n",
    rdReg(0x08,activeClock),rdReg(0x09,activeClock),rdReg(0x0A,activeClock),rdReg(0x0B,activeClock),
    rdReg(0x10,activeClock),rdReg(0x11,activeClock),rdReg(0x12,activeClock),rdReg(0x13,activeClock));
  Serial.printf("[FILTER] F4=%02X/%02X/%02X/%02X F5=%02X/%02X/%02X/%02X\n",
    rdReg(0x14,activeClock),rdReg(0x15,activeClock),rdReg(0x16,activeClock),rdReg(0x17,activeClock),
    rdReg(0x18,activeClock),rdReg(0x19,activeClock),rdReg(0x1A,activeClock),rdReg(0x1B,activeClock));
  Serial.printf("[FILTER] M0=%02X/%02X/%02X/%02X M1=%02X/%02X/%02X/%02X %s\n",
    rdReg(0x20,activeClock),rdReg(0x21,activeClock),rdReg(0x22,activeClock),rdReg(0x23,activeClock),
    rdReg(0x24,activeClock),rdReg(0x25,activeClock),rdReg(0x26,activeClock),rdReg(0x27,activeClock),
    ok ? "OK" : "WRITE FAILED");

  can->setListenOnlyMode();
}

static bool initCan() {
  const uint32_t clocks[] = {1000000, 100000, 500000, 10000000};
  for (uint32_t clk : clocks) {
    MCP2515* obj = nullptr;
    switch (clk) {
      case 100000:  obj = &can100k; break;
      case 500000:  obj = &can500k; break;
      case 1000000: obj = &can1M; break;
      case 10000000:obj = &can10M; break;
    }
    can = obj;
    if (can->reset() != MCP2515::ERROR_OK) continue;
    if (can->setBitrate(CAN_250KBPS, CAN_CRYSTAL) != MCP2515::ERROR_OK) continue;
    if (can->setListenOnlyMode() != MCP2515::ERROR_OK) continue;
    activeClock = clk;
    canReady = true;
    return true;
  }
  return false;
}

static uint32_t ambientCount = 0, ffOtherCount = 0, foreignCount = 0;
static float lastAmbientF = -999.0f;
static uint16_t lastAmbientRaw = 0;
static uint32_t lastAmbientMs = 0;
static uint32_t lastPrintMs = 0;

static void handleFrame(const can_frame& f, uint8_t bank) {
  uint32_t id = f.can_id & 0x1FFFFFFFUL;
  if (id == ID_AMBIENT) {
    if (f.can_dlc >= 3 && f.data[0] == FIREFLY_INSTANCE) {
      uint16_t raw = (uint16_t)f.data[1] | ((uint16_t)f.data[2] << 8);
      if (raw >= 7000 && raw <= 11500) {
        float c = raw * 0.03125f - 273.0f;
        float F = c * 9.0f / 5.0f + 32.0f;
        lastAmbientF = F; lastAmbientRaw = raw; lastAmbientMs = millis();
        Serial.printf("AMBIENT id=0x%05X bank=%u raw=%u(0x%04X) %.2fC %.2fF data=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                      id, bank, raw, raw, c, F, f.data[0],f.data[1],f.data[2],f.data[3],f.data[4],f.data[5],f.data[6],f.data[7]);
      } else {
        Serial.printf("AMBIGUOUS id=0x%05X raw=%u out-of-range data=%02X %02X %02X\n", id, raw, f.data[0],f.data[1],f.data[2]);
      }
    } else {
      Serial.printf("AMB wrong-instance id=0x%05X dlc=%u d0=%u\n", id, f.can_dlc, f.data[0]);
    }
    ambientCount++;
  } else if ((id >> 16) == 0x0001UL) {
    Serial.printf("FF-GROUP id=0x%05X bank=%u dlc=%u data=%02X %02X %02X %02X %02X %02X %02X %02X\n",
                  id, bank, f.can_dlc, f.data[0],f.data[1],f.data[2],f.data[3],f.data[4],f.data[5],f.data[6],f.data[7]);
    ffOtherCount++;
  } else {
    Serial.printf("FOREIGN(!filter?) id=0x%05X bank=%u\n", id, bank);
    foreignCount++;
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(CAN_CS_PIN, OUTPUT); digitalWrite(CAN_CS_PIN, HIGH);
  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN);

  Serial.println("=== AmbientOnly v2 (library-API exact ambient filter) ===");
  if (!initCan()) { Serial.println("MCP2515 NOT responding at any SPI clock"); return; }
  Serial.printf("MCP2515 OK on 250k listen-only, SPI=%lu Hz\n", activeClock);
  setupFilters(activeClock);
  can->clearRXnOVRFlags();
  Serial.println("Waiting for frames... (send nothing; this is passive)");
}

void loop() {
  if (!canReady) { Serial.println("MCP not ready - wiring/SPI/bitrate?"); delay(1000); return; }
  can_frame f;
  while (can->readMessage(MCP2515::RXB0, &f) == MCP2515::ERROR_OK) handleFrame(f, 0);
  while (can->readMessage(MCP2515::RXB1, &f) == MCP2515::ERROR_OK) handleFrame(f, 1);

  if (millis() - lastPrintMs >= 5000) {
    lastPrintMs = millis();
    uint8_t eflg = can->getErrorFlags();
    Serial.printf("HB ambient=%lu ffOther=%lu foreign=%lu lastAmb=%.2fF raw=%u age=%lus EFLG=0x%02X\n",
      ambientCount, ffOtherCount, foreignCount, lastAmbientF, lastAmbientRaw,
      lastAmbientMs ? (millis() - lastAmbientMs) / 1000 : 0, eflg);
    if (ambientCount == 0 && foreignCount == 0 && ffOtherCount == 0)
      Serial.println("HB no frames at all -> check wiring/bitrate/filter-readback above");
  }
}