// S3_250k_Bus_Test - standalone 250k Firefly CAN bus diagnostic for ESP32-S3
// Purpose: find out what is on the 250k bus (generator frames, other bitrate,
// errors, or nothing). Separate project: it does NOT touch Buffy-bridge.ino.
// Wiring is the same as Buffy-bridge:
//   MCP2515: CS=10, INT=1, SCK=4, MISO=5, MOSI=6, 8 MHz crystal, 250k bus
// The sketch is receive-only on the bus. The LOOP command tests the chip
// internally with loopback mode (same test as the bridge's mcp_loopback).
//
// Serial at 115200. Type HELP for the command list.

#include <Arduino.h>
#include <SPI.h>
#include <mcp2515.h>

#define CAN_CS_PIN 10
#define CAN_INT_PIN 1
#define CAN_SCK_PIN 4
#define CAN_MISO_PIN 5
#define CAN_MOSI_PIN 6
#define CAN_CRYSTAL MCP_8MHZ

MCP2515 mcp(CAN_CS_PIN, 1000000, &SPI);

static bool listening = false;
static bool verboseFrames = true;
static uint32_t bitrateKbps = 250;
static uint32_t frameCount = 0;
static uint32_t lastFrameMs = 0;
static uint32_t lastFrameId = 0;
static uint32_t lastStatsMs = 0;
static uint32_t lastStatsCount = 0;

uint8_t readReg(uint8_t address) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.transfer(0x03);
  SPI.transfer(address);
  uint8_t value = SPI.transfer(0x00);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.endTransaction();
  return value;
}

void printRegs(const char* tag) {
  Serial.printf("[REG %s] CANSTAT=0x%02X CANCTRL=0x%02X CANINTF=0x%02X EFLG=0x%02X TEC=%u REC=%u CNF1=0x%02X CNF2=0x%02X CNF3=0x%02X\n",
                tag,
                readReg(0x0E), readReg(0x0F), readReg(0x2C), readReg(0x2D),
                readReg(0x1C), readReg(0x1D),
                readReg(0x2A), readReg(0x29), readReg(0x28));
}

const char* rateName(uint32_t kbps) {
  switch (kbps) {
    case 125: return "125k";
    case 250: return "250k";
    case 500: return "500k";
    case 1000: return "1M";
  }
  return "?";
}

bool rateConstant(uint32_t kbps, CAN_SPEED& out) {
  switch (kbps) {
    case 125: out = CAN_125KBPS; return true;
    case 250: out = CAN_250KBPS; return true;
    case 500: out = CAN_500KBPS; return true;
    case 1000: out = CAN_1000KBPS; return true;
  }
  return false;
}

// Reset the MCP2515, set the bitrate, accept-all masks/filters, then mode.
// normal=true: NORMAL mode (ACKs valid frames, filters active but accept-all).
// normal=false: LISTEN-ONLY mode (no ACK, no error frames, accepts all).
bool initChipSpeed(CAN_SPEED speed, const char* label, bool normal) {
  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN);

  MCP2515::ERROR r = mcp.reset();
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] %s reset FAIL (%d)\n", label, (int)r);
    return false;
  }
  r = mcp.setBitrate(speed, CAN_CRYSTAL);
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] %s setBitrate FAIL (%d)\n", label, (int)r);
    return false;
  }
  r = mcp.setConfigMode();
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] %s setConfigMode FAIL (%d)\n", label, (int)r);
    return false;
  }
  // Accept-all: masks zero, RXF1 extended, the other five standard (same as bridge).
  mcp.setFilterMask(MCP2515::MASK0, false, 0);
  mcp.setFilterMask(MCP2515::MASK1, false, 0);
  for (uint8_t i = 0; i < 6; i++) {
    mcp.setFilter(static_cast<MCP2515::RXF>(i), i == 1, 0);
  }
  r = normal ? mcp.setNormalMode() : mcp.setListenOnlyMode();
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] %s mode set FAIL (%d)\n", label, (int)r);
    return false;
  }
  printRegs("init");
  return true;
}

bool initChip(uint32_t kbps, bool normal) {
  CAN_SPEED speed;
  if (!rateConstant(kbps, speed)) return false;
  return initChipSpeed(speed, rateName(kbps), normal);
}

void startListen(uint32_t kbps, bool normal) {
  listening = false;
  if (!initChip(kbps, normal)) {
    Serial.println("[LISTEN] FAIL: chip init failed.");
    return;
  }
  bitrateKbps = kbps;
  listening = true;
  frameCount = 0;
  lastFrameId = 0;
  lastFrameMs = 0;
  lastStatsMs = millis();
  lastStatsCount = 0;
  Serial.printf("[LISTEN] OK at %s, accept-all, %s mode. Waiting for frames...\n",
                rateName(kbps), normal ? "NORMAL (ACK on)" : "LISTEN-ONLY (no ACK)");
}

void printFrame(const can_frame& f) {
  const bool ext = (f.can_id & CAN_EFF_FLAG) != 0;
  const uint32_t id = f.can_id & CAN_EFF_MASK;
  Serial.printf("[RX #%lu] id=0x%08lX %s", static_cast<unsigned long>(frameCount),
                static_cast<unsigned long>(id), ext ? "EXT" : "STD");
  if (ext) {
    Serial.printf(" DGN=0x%05lX SA=0x%02lX",
                  static_cast<unsigned long>((id >> 8) & 0x3FFFFUL),
                  static_cast<unsigned long>(id & 0xFFUL));
  }
  Serial.printf(" dlc=%u data=", f.can_dlc);
  for (uint8_t i = 0; i < f.can_dlc && i < 8; i++) {
    Serial.printf("%02X%s", f.data[i], (i + 1 < f.can_dlc) ? " " : "");
  }
  Serial.println();
}

void printStats() {
  Serial.printf("[STAT] rate=%s listening=%s frames=%lu lastId=0x%08lX lastAgeMs=%ld\n",
                rateName(bitrateKbps), listening ? "yes" : "no",
                static_cast<unsigned long>(frameCount),
                static_cast<unsigned long>(lastFrameId),
                lastFrameMs ? static_cast<long>(millis() - lastFrameMs) : -1L);
  printRegs("stat");
}

// Watch raw registers for N seconds without draining frames.
void runMonitor(uint32_t seconds) {
  Serial.printf("[MON] Watching CANINTF/EFLG/TEC/REC for %lu s...\n", static_cast<unsigned long>(seconds));
  uint8_t lastIntf = 0xFF, lastEflg = 0xFF, lastTec = 0xFF, lastRec = 0xFF;
  uint8_t maxTec = 0, maxRec = 0, worstEflg = 0;
  uint32_t lastPrint = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < seconds * 1000UL) {
    uint8_t intf = readReg(0x2C);
    uint8_t eflg = readReg(0x2D);
    uint8_t tec = readReg(0x1C);
    uint8_t rec = readReg(0x1D);
    if (tec > maxTec) maxTec = tec;
    if (rec > maxRec) maxRec = rec;
    if (eflg) worstEflg = eflg;
    if ((intf != lastIntf || eflg != lastEflg || tec != lastTec || rec != lastRec) &&
        (millis() - lastPrint >= 150)) {
      Serial.printf("[MON] t=%lums CANINTF=0x%02X EFLG=0x%02X TEC=%u REC=%u\n",
                    static_cast<unsigned long>(millis() - t0), intf, eflg, tec, rec);
      lastIntf = intf; lastEflg = eflg; lastTec = tec; lastRec = rec;
      lastPrint = millis();
    }
    delay(2);
  }
  uint8_t endIntf = readReg(0x2C);
  uint8_t endEflg = readReg(0x2D);
  Serial.printf("[MON] END CANINTF=0x%02X EFLG=0x%02X worstEFLG=0x%02X maxTEC=%u maxREC=%u\n",
                endIntf, endEflg, worstEflg, maxTec, maxRec);
  if (maxTec == 0 && maxRec == 0 && worstEflg == 0 && endIntf == 0) {
    Serial.println("[MON] Result: bus silent. No frames, no error frames, no noise.");
  } else {
    Serial.println("[MON] Result: bus activity or errors seen (see values above).");
  }
}

// Try each bitrate for 2 s in LISTEN-ONLY mode (no ACK, no error frames).
void runScan() {
  const uint32_t rates[] = {125, 250, 500, 1000};
  listening = false;
  Serial.println("[SCAN] Trying 125k, 250k, 500k, 1M for 2 s each (listen-only, accept-all)...");
  for (uint32_t rate : rates) {
    if (!initChip(rate, false)) {
      Serial.printf("[SCAN] %s: init FAIL\n", rateName(rate));
      continue;
    }
    uint32_t seen = 0;
    uint32_t firstId = 0;
    const uint32_t t0 = millis();
    while (millis() - t0 < 2000UL) {
      can_frame f = {};
      if (mcp.checkReceive()) {
        if (mcp.readMessage(&f) == MCP2515::ERROR_OK) {
          seen++;
          if (!firstId) firstId = f.can_id & CAN_EFF_MASK;
        }
      }
      delay(1);
    }
    Serial.printf("[SCAN] %s: frames=%lu firstId=0x%08lX CANINTF=0x%02X EFLG=0x%02X\n",
                  rateName(rate), static_cast<unsigned long>(seen),
                  static_cast<unsigned long>(firstId), readReg(0x2C), readReg(0x2D));
  }
  startListen(250, true);
  Serial.println("[SCAN] Done.");
}

// Internal loopback test (same frame as the bridge's mcp_loopback).
void runLoopback() {
  listening = false;
  if (!initChip(250, true)) {
    Serial.println("[LOOP] FAIL: init failed.");
    return;
  }
  mcp.setLoopbackMode();
  delay(5);
  can_frame tx = {};
  tx.can_id = 0x19FFE098 | CAN_EFF_FLAG;
  tx.can_dlc = 4;
  tx.data[0] = 0xDE; tx.data[1] = 0xAD; tx.data[2] = 0xBE; tx.data[3] = 0xEF;
  MCP2515::ERROR r = mcp.sendMessage(&tx);
  delay(10);
  can_frame rx = {};
  MCP2515::ERROR rr = mcp.readMessage(&rx);
  mcp.setNormalMode();
  if (r == MCP2515::ERROR_OK && rr == MCP2515::ERROR_OK) {
    Serial.printf("[LOOP] PASS: id=0x%08lX data=%02X%02X%02X%02X\n",
                  static_cast<unsigned long>(rx.can_id & CAN_EFF_MASK),
                  rx.data[0], rx.data[1], rx.data[2], rx.data[3]);
  } else {
    Serial.printf("[LOOP] FAIL: send=%d read=%d\n", (int)r, (int)rr);
  }
  startListen(250, true);
}

void runAllScan() {
  struct Rate { CAN_SPEED speed; const char* name; };
  static const Rate rates[] = {
    {CAN_5KBPS, "5k"}, {CAN_10KBPS, "10k"}, {CAN_20KBPS, "20k"}, {CAN_31K25BPS, "31.25k"},
    {CAN_33KBPS, "33k"}, {CAN_40KBPS, "40k"}, {CAN_50KBPS, "50k"}, {CAN_80KBPS, "80k"},
    {CAN_83K3BPS, "83.3k"}, {CAN_95KBPS, "95k"}, {CAN_100KBPS, "100k"}, {CAN_125KBPS, "125k"},
    {CAN_200KBPS, "200k"}, {CAN_250KBPS, "250k"}, {CAN_500KBPS, "500k"}, {CAN_1000KBPS, "1M"}
  };
  listening = false;
  Serial.println("[ALLSCAN] Trying every MCP2515 bitrate, 1 s each (listen-only, accept-all)...");
  uint32_t total = 0;
  for (const Rate& r : rates) {
    if (!initChipSpeed(r.speed, r.name, false)) {
      Serial.printf("[ALLSCAN] %s: init FAIL\n", r.name);
      continue;
    }
    uint32_t seen = 0;
    const uint32_t t0 = millis();
    while (millis() - t0 < 1000UL) {
      can_frame f = {};
      if (mcp.checkReceive() && mcp.readMessage(&f) == MCP2515::ERROR_OK) seen++;
      delay(1);
    }
    total += seen;
    if (seen > 0) Serial.printf("[ALLSCAN] %s: FRAMES=%lu\n", r.name, static_cast<unsigned long>(seen));
  }
  Serial.printf("[ALLSCAN] Done: total frames=%lu (rates with no line had 0).\n", static_cast<unsigned long>(total));
  startListen(250, true);
}

static volatile uint32_t twaiRxEdges = 0;
static void IRAM_ATTR twaiRxIsr() { twaiRxEdges++; }

// Check the S3's own TWAI/heater pins for signal (GPIO3 = RX, GPIO7 = TX) in
// case the generator is wired to the heater-bus connector instead of the MCP.
void runPins() {
  const int rxPin = 3;
  const int txPin = 7;
  twaiRxEdges = 0;
  pinMode(rxPin, INPUT);
  pinMode(txPin, INPUT);
  attachInterrupt(digitalPinToInterrupt(rxPin), twaiRxIsr, CHANGE);
  uint32_t highRx = 0, highTx = 0, samples = 0;
  const uint32_t t0 = millis();
  while (millis() - t0 < 6000UL) {
    if (digitalRead(rxPin)) highRx++;
    if (digitalRead(txPin)) highTx++;
    samples++;
    delay(1);
  }
  detachInterrupt(digitalPinToInterrupt(rxPin));
  Serial.printf("[PINS] 6s: GPIO3(TWAI RX) edges=%lu high=%lu/%lu; GPIO7(TWAI TX) high=%lu/%lu\n",
                static_cast<unsigned long>(twaiRxEdges),
                static_cast<unsigned long>(highRx), static_cast<unsigned long>(samples),
                static_cast<unsigned long>(highTx), static_cast<unsigned long>(samples));
  if (twaiRxEdges > 0) {
    Serial.println("[PINS] Result: activity on GPIO3 (heater-bus RX). Something is transmitting on the heater pins.");
  } else {
    Serial.println("[PINS] Result: no edges on GPIO3 (heater-bus RX). No activity on the heater pins.");
  }
}

void printHelp() {
  Serial.println("=== S3 250k Bus Test (RX only) ===");
  Serial.println("LISTEN [kbps]  - accept-all listen, NORMAL mode (default 250; 125/250/500/1000)");
  Serial.println("LO [kbps]      - accept-all listen, LISTEN-ONLY mode (no ACK)");
  Serial.println("STAT           - counters, last frame age, MCP registers");
  Serial.println("MON            - 6 s raw register watch (CANINTF/EFLG/TEC/REC)");
  Serial.println("SCAN           - try 125k/250k/500k/1M, 2 s each, count frames");
  Serial.println("ALLSCAN        - try every MCP2515 bitrate (5k..1M), 1 s each, count frames");
  Serial.println("PINS           - 6 s edge check on TWAI RX/TX pins (GPIO3/GPIO7)");
  Serial.println("LOOP           - internal MCP2515 loopback test");
  Serial.println("VERBOSE ON/OFF - print every received frame (default ON)");
  Serial.println("QUIET          - stop listening");
  Serial.println("HELP           - this list");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("S3_250k_Bus_Test starting (RX only, no bus TX)...");
  Serial.println("Pins: CS=10 INT=1 SCK=4 MISO=5 MOSI=6, crystal 8 MHz");
  startListen(250, true);
  Serial.println("Type HELP for commands.");
}

void loop() {
  if (listening) {
    can_frame f = {};
    uint8_t drained = 0;
    while (drained < 16 && mcp.checkReceive()) {
      if (mcp.readMessage(&f) != MCP2515::ERROR_OK) break;
      frameCount++;
      lastFrameMs = millis();
      lastFrameId = f.can_id & CAN_EFF_MASK;
      if (verboseFrames) printFrame(f);
      drained++;
    }
    const uint32_t now = millis();
    if (now - lastStatsMs >= 5000UL) {
      uint32_t delta = frameCount - lastStatsCount;
      lastStatsCount = frameCount;
      lastStatsMs = now;
      Serial.printf("[RX] t=%lus rate=%s frames=%lu new=%lu lastId=0x%08lX lastAgeMs=%ld CANINTF=0x%02X EFLG=0x%02X REC=%u TEC=%u\n",
                    static_cast<unsigned long>(now / 1000UL), rateName(bitrateKbps),
                    static_cast<unsigned long>(frameCount), static_cast<unsigned long>(delta),
                    static_cast<unsigned long>(lastFrameId),
                    lastFrameMs ? static_cast<long>(now - lastFrameMs) : -1L,
                    readReg(0x2C), readReg(0x2D), readReg(0x1C), readReg(0x1D));
    }
  }

  static String line;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (line.length() > 0) {
        line.trim();
        String cmd = line;
        line = "";
        cmd.toUpperCase();
        if (cmd == "HELP") {
          printHelp();
        } else if (cmd == "STAT") {
          printStats();
        } else if (cmd == "MON") {
          runMonitor(6);
        } else if (cmd == "SCAN") {
          runScan();
        } else if (cmd == "ALLSCAN") {
          runAllScan();
        } else if (cmd == "PINS") {
          runPins();
        } else if (cmd == "LOOP") {
          runLoopback();
        } else if (cmd == "QUIET") {
          listening = false;
          Serial.println("[LISTEN] Stopped.");
        } else if (cmd == "VERBOSE ON") {
          verboseFrames = true;
          Serial.println("[VERBOSE] ON");
        } else if (cmd == "VERBOSE OFF") {
          verboseFrames = false;
          Serial.println("[VERBOSE] OFF");
        } else if (cmd.startsWith("LISTEN")) {
          uint32_t kbps = 250;
          if (cmd.length() > 7) kbps = (uint32_t)cmd.substring(7).toInt();
          if (kbps == 0) kbps = 250;
          startListen(kbps, true);
        } else if (cmd.startsWith("LO")) {
          uint32_t kbps = 250;
          if (cmd.length() > 3) kbps = (uint32_t)cmd.substring(3).toInt();
          if (kbps == 0) kbps = 250;
          startListen(kbps, false);
        } else {
          Serial.println("[CMD] Unknown. Type HELP.");
        }
      }
    } else if (line.length() < 40) {
      line += c;
    }
  }
  delay(1);
}
