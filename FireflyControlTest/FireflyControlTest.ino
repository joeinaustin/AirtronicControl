// FireflyControlTest — serial-controlled 250k Firefly bus test tool (ESP32-S3 + MCP2515).
//
// WARNING: This sketch TRANSMITS on the 250k Firefly bus. Use it on a bench or
// with the bus isolated first. It replaces Buffy-bridge firmware while loaded.
// The main Buffy-bridge sketch is not changed.
//
// Serial: 115200 baud, line commands ending in newline. Type "help".
//
// Commands:
//   listen            Listen 10 s and report bus health (no TX). Run this first.
//   status            Show last Firefly 1FFE2 status and frame counters.
//   on                Send standard THERMOSTAT_COMMAND_1: mode HEAT.
//   off               Send standard THERMOSTAT_COMMAND_1: mode OFF.
//   paneloff          Send captured Firefly panel-style HEAT OFF (vendor layout).
//   temp <degF>       Send standard THERMOSTAT_COMMAND_1: set heat setpoint only.
//   tempraw <raw>     Same, with direct 16-bit RV-C temperature raw value.
//   furnace off       Send FURNACE_COMMAND (1FFE3) OFF request.
//   inst <0..255>     Set the thermostat instance byte for 1FEF9 commands (default 0).
//   clear             Clear counters and pending result checks.
//   help              Show this list.
//
// Bus filters: 1FFE2 (thermostat status), 1FEF9 (thermostat command),
// 1FF9C (thermostat ambient), 1FFE3 (furnace command), 1FFE4 (furnace status),
// 1FFE0 (air conditioner command).

#include <Arduino.h>
#include <SPI.h>
#include <mcp2515.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

// Same pins and clock as Buffy-bridge on the ESP32-S3 SuperMini.
constexpr uint8_t CAN_CS_PIN = 10;
constexpr uint8_t CAN_SCK_PIN = 4;
constexpr uint8_t CAN_MISO_PIN = 5;
constexpr uint8_t CAN_MOSI_PIN = 6;
constexpr CAN_CLOCK CAN_CRYSTAL = MCP_8MHZ;

constexpr uint32_t DGN_AC_COMMAND = 0x1FFE0UL;
constexpr uint32_t DGN_THERMOSTAT_STATUS_1 = 0x1FFE2UL;
constexpr uint32_t DGN_FURNACE_COMMAND = 0x1FFE3UL;
constexpr uint32_t DGN_FURNACE_STATUS = 0x1FFE4UL;
constexpr uint32_t DGN_THERMOSTAT_COMMAND_1 = 0x1FEF9UL;
constexpr uint32_t DGN_THERMOSTAT_AMBIENT = 0x1FF9CUL;
constexpr uint32_t FILTER_MASK_DGN = 0x03FFFF00UL;
const uint32_t FILTER_DGNS[6] = {
  DGN_THERMOSTAT_STATUS_1,
  DGN_THERMOSTAT_COMMAND_1,
  DGN_THERMOSTAT_AMBIENT,
  DGN_FURNACE_COMMAND,
  DGN_FURNACE_STATUS,
  DGN_AC_COMMAND,
};

constexpr uint8_t TEST_SOURCE_ADDRESS = 0x9B;
constexpr uint8_t RVC_PRIORITY = 6;
constexpr uint8_t RVC_MODE_OFF = 0;
constexpr uint8_t RVC_MODE_HEAT = 2;

constexpr uint32_t LISTEN_WINDOW_MS = 10000UL;
constexpr uint32_t EXPECT_TIMEOUT_MS = 15000UL;
constexpr uint32_t EXPECT_SETPOINT_TOLERANCE_RAW = 16UL; // 0.5 C
constexpr uint32_t ERROR_POLL_MS = 1000UL;

MCP2515 can(CAN_CS_PIN, 10000000, &SPI);
bool canReady = false;

uint8_t thermostatInstance = 0x00;

// Frame counters (since boot / since clear).
uint32_t countTotal = 0;
uint32_t countStatus = 0;
uint32_t countStatusSa9A = 0;
uint32_t countCommand = 0;
uint32_t countAmbient = 0;
uint32_t countFurnaceCommand = 0;
uint32_t countFurnaceStatus = 0;
uint32_t countAcCommand = 0;

// Last Firefly 1FFE2 status.
bool haveStatus = false;
uint8_t lastStatusSa = 0;
uint8_t lastStatusDlc = 0;
uint8_t lastStatusData[8] = {0};
uint8_t lastStatusMode = 0xFF;
uint16_t lastStatusSetpointRaw = 0xFFFF;
uint32_t lastStatusMs = 0;

// Pending result checks.
bool expectModeActive = false;
uint8_t expectMode = 0;
uint32_t expectModeStartMs = 0;
char expectModeLabel[32] = "";
bool expectSpActive = false;
uint16_t expectSpRaw = 0;
uint32_t expectSpStartMs = 0;

// Listen test state.
bool listenActive = false;
uint32_t listenStartMs = 0;
uint32_t listenTotal = 0;
uint32_t listenStatus = 0;
uint32_t listenStatusSa9A = 0;
uint32_t listenCommand = 0;
uint32_t listenAmbient = 0;
uint32_t listenFurnace = 0;
uint32_t listenAc = 0;

uint32_t lastErrorPollMs = 0;

const char* modeName(uint8_t mode) {
  switch (mode) {
    case 0: return "OFF";
    case 1: return "COOL";
    case 2: return "HEAT";
    case 3: return "AUTO";
    case 4: return "FAN_ONLY";
    case 5: return "AUX_HEAT";
    default: return "OTHER";
  }
}

float rawToDegF(uint16_t raw) {
  const float degC = raw * 0.03125f - 273.15f;
  return degC * 9.0f / 5.0f + 32.0f;
}

void printHex(const uint8_t* data, uint8_t len) {
  for (uint8_t i = 0; i < len; ++i) {
    if (i != 0) Serial.print(' ');
    Serial.printf("%02X", data[i]);
  }
}

uint32_t makeCanId(uint32_t dgn, uint8_t sa) {
  return (static_cast<uint32_t>(RVC_PRIORITY) << 26) | (dgn << 8) | sa;
}

void sendFrame(uint32_t dgn, const uint8_t payload[8], const char* label) {
  if (!canReady) {
    Serial.println("[TX] FAIL: CAN is not initialized.");
    return;
  }
  const uint32_t id = makeCanId(dgn, TEST_SOURCE_ADDRESS);
  can_frame tx = {};
  tx.can_id = id | CAN_EFF_FLAG;
  tx.can_dlc = 8;
  memcpy(tx.data, payload, 8);
  Serial.printf("[TX] %s: dgn=0x%05lX id=0x%08lX data=", label,
                static_cast<unsigned long>(dgn), static_cast<unsigned long>(id));
  printHex(tx.data, 8);
  Serial.println();
  const MCP2515::ERROR r = can.sendMessage(&tx);
  if (r == MCP2515::ERROR_OK) {
    Serial.println("[TX] OK: MCP2515 accepted the frame for transmission.");
  } else {
    Serial.printf("[TX] FAIL: sendMessage error %d. Check 120 ohm termination and wiring.\n",
                  static_cast<int>(r));
  }
}

void armModeExpectation(uint8_t mode, const char* label) {
  expectModeActive = true;
  expectMode = mode;
  expectModeStartMs = millis();
  snprintf(expectModeLabel, sizeof(expectModeLabel), "%s", label);
  expectSpActive = false;
  Serial.printf("[EXPECT] Watch Firefly UI and next [RX] 1FFE2 lines for mode=%s(%u) within %lu ms.\n",
                modeName(mode), static_cast<unsigned>(mode),
                static_cast<unsigned long>(EXPECT_TIMEOUT_MS));
}

void sendThermostatMode(uint8_t mode, const char* label) {
  // Standard RV-C THERMOSTAT_COMMAND_1:
  //   byte 0 = instance
  //   byte 1 = operating mode (bits 0-3) + fan mode (bits 4-5) + unused (bits 6-7)
  //            0xF0 | mode -> mode set, fan mode and unused bits 11b = no change
  //   bytes 2-7 = 0xFF (no change)
  const uint8_t payload[8] = {
    thermostatInstance,
    static_cast<uint8_t>(0xF0 | (mode & 0x0F)),
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
  };
  sendFrame(DGN_THERMOSTAT_COMMAND_1, payload, label);
  armModeExpectation(mode, label);
}

void sendPanelStyleOff() {
  // Exactly the panel frame captured on a Firefly Heat OFF button press, but
  // sent with our own source address 0x9B.
  const uint8_t payload[8] = {0x81, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
  sendFrame(DGN_THERMOSTAT_COMMAND_1, payload, "panel-style HEAT OFF");
  armModeExpectation(RVC_MODE_OFF, "panel-style HEAT OFF");
}

void sendHeatSetpointRaw(uint16_t raw, const char* label) {
  // Standard RV-C THERMOSTAT_COMMAND_1 setpoint-only frame:
  //   byte 0 = instance
  //   byte 1 = 0xFF (mode/fan no change)
  //   byte 2 = 0xFF (fan speed no change)
  //   bytes 3-4 = heat setpoint, RV-C 16-bit temperature, little-endian
  //   bytes 5-6 = cool setpoint no change
  //   byte 7 = 0xFF (no change)
  const uint8_t payload[8] = {
    thermostatInstance,
    0xFF,
    0xFF,
    static_cast<uint8_t>(raw & 0xFF),
    static_cast<uint8_t>((raw >> 8) & 0xFF),
    0xFF,
    0xFF,
    0xFF,
  };
  Serial.printf("[CMD] %s: raw=%u (0x%04X) = %.1f F (%.1f C)\n", label,
                static_cast<unsigned>(raw), static_cast<unsigned>(raw),
                rawToDegF(raw), raw * 0.03125f - 273.15f);
  sendFrame(DGN_THERMOSTAT_COMMAND_1, payload, label);
  expectModeActive = false;
  expectSpActive = true;
  expectSpRaw = raw;
  expectSpStartMs = millis();
  Serial.printf("[EXPECT] Watch Firefly UI and next [RX] 1FFE2 lines for heat setpoint %u (%.1f F) within %lu ms.\n",
                static_cast<unsigned>(raw), rawToDegF(raw),
                static_cast<unsigned long>(EXPECT_TIMEOUT_MS));
}

void sendHeatSetpointF(float degF, const char* label) {
  const float degC = (degF - 32.0f) * 5.0f / 9.0f;
  long raw = lroundf((degC + 273.15f) / 0.03125f);
  if (raw < 0) raw = 0;
  if (raw > 0xFFFE) raw = 0xFFFE;
  sendHeatSetpointRaw(static_cast<uint16_t>(raw), label);
}

void sendFurnaceOff() {
  // RV-C FURNACE_COMMAND (1FFE3), same layout as FURNACE_STATUS.
  //   byte 0 = 0 -> all furnace instances
  //   byte 1 = operating mode (bits 0-1) + heat source (bits 2-7)
  //            0xFC -> mode 00b (OFF), heat source 111111b (no change)
  //   bytes 2-7 = 0xFF (no change)
  // This payload is a best-effort OFF request and must be tested.
  const uint8_t payload[8] = {0x00, 0xFC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  sendFrame(DGN_FURNACE_COMMAND, payload, "FURNACE_COMMAND OFF");
  expectModeActive = false;
  expectSpActive = false;
}

void printHelp() {
  Serial.println("[HELP] Commands (end each with newline):");
  Serial.println("  listen          Listen 10 s, no TX. Run this first to check bus health.");
  Serial.println("  status          Show last Firefly status and counters.");
  Serial.println("  on              Send standard THERMOSTAT_COMMAND_1: mode HEAT.");
  Serial.println("  off             Send standard THERMOSTAT_COMMAND_1: mode OFF.");
  Serial.println("  paneloff        Send captured panel-style HEAT OFF frame.");
  Serial.println("  temp <degF>     Set heat setpoint only, in degF. Example: temp 70");
  Serial.println("  tempraw <raw>   Set heat setpoint only, direct RV-C raw value.");
  Serial.println("  furnace off     Send FURNACE_COMMAND OFF request.");
  Serial.println("  inst <0..255>   Set thermostat instance byte for 1FEF9 (default 0).");
  Serial.println("  clear           Clear counters and pending result checks.");
  Serial.println("  help            Show this list.");
}

void startListen() {
  listenActive = true;
  listenStartMs = millis();
  listenTotal = 0;
  listenStatus = 0;
  listenStatusSa9A = 0;
  listenCommand = 0;
  listenAmbient = 0;
  listenFurnace = 0;
  listenAc = 0;
  Serial.printf("[LISTEN] Started. Listening %lu ms, no TX...\n",
                static_cast<unsigned long>(LISTEN_WINDOW_MS));
}

void finishListen() {
  listenActive = false;
  Serial.printf("[LISTEN] 10 s window done: total=%lu status1FFE2=%lu (from SA 9A=%lu) "
                "command1FEF9=%lu ambient1FF9C=%lu furnace=%lu acCommand=%lu\n",
                static_cast<unsigned long>(listenTotal),
                static_cast<unsigned long>(listenStatus),
                static_cast<unsigned long>(listenStatusSa9A),
                static_cast<unsigned long>(listenCommand),
                static_cast<unsigned long>(listenAmbient),
                static_cast<unsigned long>(listenFurnace),
                static_cast<unsigned long>(listenAc));
  if (listenStatus > 0 && listenStatusSa9A > 0) {
    Serial.println("[LISTEN] PASS: Firefly 250k bus is alive and Firefly status frames are arriving.");
  } else {
    Serial.println("[LISTEN] FAIL: no Firefly 1FFE2 status frames from SA 9A. "
                   "Check 250k wiring, power, termination, and MCP2515."); 
  }
  if (haveStatus) {
    Serial.printf("[LISTEN] Last status: mode=%s(%u) setpointRaw=%u (%.1f F).\n",
                  modeName(lastStatusMode), static_cast<unsigned>(lastStatusMode),
                  static_cast<unsigned>(lastStatusSetpointRaw),
                  rawToDegF(lastStatusSetpointRaw));
  }
}

void printStatusSummary() {
  Serial.printf("[STATUS] total=%lu status1FFE2=%lu (SA9A=%lu) cmd1FEF9=%lu ambient1FF9C=%lu "
                "furnaceCmd=%lu furnaceStatus=%lu acCmd=%lu; instance=%u\n",
                static_cast<unsigned long>(countTotal),
                static_cast<unsigned long>(countStatus),
                static_cast<unsigned long>(countStatusSa9A),
                static_cast<unsigned long>(countCommand),
                static_cast<unsigned long>(countAmbient),
                static_cast<unsigned long>(countFurnaceCommand),
                static_cast<unsigned long>(countFurnaceStatus),
                static_cast<unsigned long>(countAcCommand),
                static_cast<unsigned>(thermostatInstance));
  if (haveStatus) {
    Serial.printf("[STATUS] Last 1FFE2: SA=0x%02lX mode=%s(%u) setpointRaw=%u (%.1f F) data=",
                  static_cast<unsigned long>(lastStatusSa),
                  modeName(lastStatusMode), static_cast<unsigned>(lastStatusMode),
                  static_cast<unsigned>(lastStatusSetpointRaw),
                  rawToDegF(lastStatusSetpointRaw));
    printHex(lastStatusData, lastStatusDlc);
    Serial.println();
  } else {
    Serial.println("[STATUS] No Firefly 1FFE2 frame seen yet.");
  }
}

void handleStatusFrame(const can_frame& f, uint32_t sa, uint32_t now) {
  const uint8_t dlc = (f.can_dlc > 8) ? 8 : f.can_dlc;
  const uint8_t mode = (dlc >= 2) ? (f.data[1] & 0x0F) : 0xFF;
  const uint16_t spRaw = (dlc >= 5)
    ? (static_cast<uint16_t>(f.data[3]) | (static_cast<uint16_t>(f.data[4]) << 8))
    : 0xFFFF;

  Serial.printf("[RX] 1FFE2 sa=%02lX mode=%s(%u) spRaw=%u sp=%.1fF data=",
                static_cast<unsigned long>(sa), modeName(mode),
                static_cast<unsigned>(mode), static_cast<unsigned>(spRaw),
                (spRaw == 0xFFFF) ? -999.0f : rawToDegF(spRaw));
  printHex(f.data, dlc);
  Serial.println();

  if (haveStatus && (mode != lastStatusMode || spRaw != lastStatusSetpointRaw)) {
    Serial.printf("[CHANGE] Firefly mode %s -> %s; setpoint raw %u -> %u (%.1f F -> %.1f F)\n",
                  modeName(lastStatusMode), modeName(mode),
                  static_cast<unsigned>(lastStatusSetpointRaw),
                  static_cast<unsigned>(spRaw),
                  rawToDegF(lastStatusSetpointRaw), rawToDegF(spRaw));
  }

  haveStatus = true;
  lastStatusSa = sa;
  lastStatusDlc = dlc;
  memset(lastStatusData, 0, sizeof(lastStatusData));
  memcpy(lastStatusData, f.data, dlc);
  lastStatusMode = mode;
  lastStatusSetpointRaw = spRaw;
  lastStatusMs = now;

  if (expectModeActive) {
    if (mode == expectMode) {
      Serial.printf("[MATCH] Firefly reports mode=%s(%u) after %lu ms (%s).\n",
                    modeName(mode), static_cast<unsigned>(mode),
                    static_cast<unsigned long>(now - expectModeStartMs), expectModeLabel);
      expectModeActive = false;
    }
  }
  if (expectSpActive) {
    const int diff = abs(static_cast<int>(spRaw) - static_cast<int>(expectSpRaw));
    if (diff <= static_cast<int>(EXPECT_SETPOINT_TOLERANCE_RAW)) {
      Serial.printf("[MATCH] Firefly heat setpoint raw=%u (%.1f F) after %lu ms "
                    "(wanted raw=%u, diff=%d raw).\n",
                    static_cast<unsigned>(spRaw), rawToDegF(spRaw),
                    static_cast<unsigned long>(now - expectSpStartMs),
                    static_cast<unsigned>(expectSpRaw), diff);
      expectSpActive = false;
    }
  }
}

void handleCommandFrame(const can_frame& f, uint32_t sa) {
  const uint8_t dlc = (f.can_dlc > 8) ? 8 : f.can_dlc;
  Serial.printf("[RX] 1FEF9 from=0x%02lX data=", static_cast<unsigned long>(sa));
  printHex(f.data, dlc);
  Serial.println();
}

void handleFrame(const can_frame& f, uint32_t now) {
  if ((f.can_id & CAN_EFF_FLAG) == 0) return;
  if ((f.can_id & CAN_RTR_FLAG) != 0) return;
  const uint32_t id = f.can_id & CAN_EFF_MASK;
  const uint32_t dgn = (id >> 8) & 0x3FFFFUL;
  const uint32_t sa = id & 0xFFUL;
  const uint8_t dlc = (f.can_dlc > 8) ? 8 : f.can_dlc;

  ++countTotal;
  if (listenActive) ++listenTotal;

  if (dgn == DGN_THERMOSTAT_STATUS_1) {
    ++countStatus;
    if (sa == 0x9A) ++countStatusSa9A;
    if (listenActive) {
      ++listenStatus;
      if (sa == 0x9A) ++listenStatusSa9A;
    }
    handleStatusFrame(f, sa, now);
  } else if (dgn == DGN_THERMOSTAT_COMMAND_1) {
    ++countCommand;
    if (listenActive) ++listenCommand;
    handleCommandFrame(f, sa);
  } else if (dgn == DGN_THERMOSTAT_AMBIENT) {
    ++countAmbient;
    if (listenActive) ++listenAmbient;
  } else if (dgn == DGN_FURNACE_COMMAND) {
    ++countFurnaceCommand;
    if (listenActive) ++listenFurnace;
    Serial.printf("[RX] 1FFE3 furnace command from=0x%02lX data=", static_cast<unsigned long>(sa));
    printHex(f.data, dlc);
    Serial.println();
  } else if (dgn == DGN_FURNACE_STATUS) {
    ++countFurnaceStatus;
    if (listenActive) ++listenFurnace;
    Serial.printf("[RX] 1FFE4 furnace status from=0x%02lX data=", static_cast<unsigned long>(sa));
    printHex(f.data, dlc);
    Serial.println();
  } else if (dgn == DGN_AC_COMMAND) {
    ++countAcCommand;
    if (listenActive) ++listenAc;
  }
}

void clearState() {
  countTotal = countStatus = countStatusSa9A = countCommand = 0;
  countAmbient = countFurnaceCommand = countFurnaceStatus = countAcCommand = 0;
  haveStatus = false;
  expectModeActive = false;
  expectSpActive = false;
  listenActive = false;
  Serial.println("[CLEAR] Counters and pending checks cleared.");
}

void handleLine(char* line) {
  // Trim leading and trailing spaces.
  while (*line == ' ' || *line == '\t') ++line;
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t')) line[--len] = '\0';
  if (len == 0) return;

  char original[80];
  snprintf(original, sizeof(original), "%s", line);
  char lower[80];
  snprintf(lower, sizeof(lower), "%s", line);
  for (char* p = lower; *p; ++p) {
    if (*p >= 'A' && *p <= 'Z') *p = static_cast<char>(*p - 'A' + 'a');
  }

  Serial.printf("[CMD] %s\n", original);

  if (strcmp(lower, "help") == 0 || strcmp(lower, "?") == 0) {
    printHelp();
  } else if (strcmp(lower, "listen") == 0 || strcmp(lower, "l") == 0) {
    startListen();
  } else if (strcmp(lower, "status") == 0) {
    printStatusSummary();
  } else if (strcmp(lower, "on") == 0 || strcmp(lower, "heat on") == 0) {
    sendThermostatMode(RVC_MODE_HEAT, "standard HEAT ON");
  } else if (strcmp(lower, "off") == 0 || strcmp(lower, "heat off") == 0) {
    sendThermostatMode(RVC_MODE_OFF, "standard HEAT OFF");
  } else if (strcmp(lower, "paneloff") == 0 || strcmp(lower, "panel off") == 0) {
    sendPanelStyleOff();
  } else if (strcmp(lower, "furnace off") == 0 || strcmp(lower, "furnoff") == 0) {
    sendFurnaceOff();
  } else if (strncmp(lower, "temp ", 5) == 0) {
    char* end = nullptr;
    const double f = strtod(lower + 5, &end);
    if (end == lower + 5) {
      Serial.println("[ERR] Use: temp <degF>  Example: temp 70");
    } else {
      if (f < 32.0 || f > 120.0) {
        Serial.println("[WARN] Temperature outside 32..120 F; clamped by sketch limit.");
      }
      char label[40];
      snprintf(label, sizeof(label), "set heat setpoint %.1f F", f);
      sendHeatSetpointF(static_cast<float>(f), label);
    }
  } else if (strncmp(lower, "tempraw ", 8) == 0) {
    char* end = nullptr;
    long raw = strtol(lower + 8, &end, 0);
    if (end == lower + 8 || raw < 0 || raw > 0xFFFE) {
      Serial.println("[ERR] Use: tempraw <0..65534>  Example: tempraw 9416");
    } else {
      char label[40];
      snprintf(label, sizeof(label), "set heat setpoint raw %ld", raw);
      sendHeatSetpointRaw(static_cast<uint16_t>(raw), label);
    }
  } else if (strncmp(lower, "inst ", 5) == 0) {
    char* end = nullptr;
    long v = strtol(lower + 5, &end, 0);
    if (end == lower + 5 || v < 0 || v > 255) {
      Serial.println("[ERR] Use: inst <0..255>  Example: inst 1");
    } else {
      thermostatInstance = static_cast<uint8_t>(v);
      Serial.printf("[CFG] Thermostat instance byte = %u (0x%02X).", 
                    static_cast<unsigned>(thermostatInstance),
                    static_cast<unsigned>(thermostatInstance));
      if (haveStatus) {
        Serial.printf(" Last 1FFE2 byte0=0x%02X.", lastStatusData[0]);
      }
      Serial.println();
    }
  } else if (strcmp(lower, "clear") == 0) {
    clearState();
  } else {
    Serial.println("[ERR] Unknown command. Type help.");
  }
}

void pollSerial() {
  static char lineBuf[80];
  static size_t lineLen = 0;
  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r') continue;
    if (c == '\n') {
      lineBuf[lineLen] = '\0';
      if (lineLen > 0) handleLine(lineBuf);
      lineLen = 0;
    } else if (lineLen < sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = c;
    }
  }
}

bool initCan() {
  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN);

  MCP2515::ERROR r = can.reset();
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] reset FAIL (%d)\n", static_cast<int>(r));
    return false;
  }
  r = can.setBitrate(CAN_250KBPS, CAN_CRYSTAL);
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] setBitrate FAIL (%d)\n", static_cast<int>(r));
    return false;
  }
  r = can.setConfigMode();
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] setConfigMode FAIL (%d)\n", static_cast<int>(r));
    return false;
  }

  can.setFilterMask(MCP2515::MASK0, true, FILTER_MASK_DGN);
  can.setFilterMask(MCP2515::MASK1, true, FILTER_MASK_DGN);
  for (uint8_t i = 0; i < 6; ++i) {
    can.setFilter(static_cast<MCP2515::RXF>(i), true, FILTER_DGNS[i] << 8);
  }

  r = can.setNormalMode();
  if (r != MCP2515::ERROR_OK) {
    Serial.printf("[INIT] setNormalMode FAIL (%d)\n", static_cast<int>(r));
    return false;
  }
  return true;
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("FireflyControlTest — 250k Firefly bus, MCP2515 NORMAL mode (CAN TX enabled).");
  Serial.println("WARNING: This sketch transmits on the 250k bus. Run it isolated/bench first.");
  Serial.println("Type help for commands. Run listen first.");

  canReady = initCan();
  if (!canReady) {
    Serial.println("[INIT] FAIL: CAN is not ready. Reset the ESP32 after checking wiring.");
    return;
  }
  Serial.printf("[INIT] OK. Filters on 6 climate DGNs, source address 0x%02X, instance %u.\n",
                TEST_SOURCE_ADDRESS, static_cast<unsigned>(thermostatInstance));
  lastErrorPollMs = millis();
}

void loop() {
  pollSerial();

  const uint32_t now = millis();

  if (canReady) {
    while (can.checkReceive()) {
      can_frame f = {};
      const MCP2515::ERROR r = can.readMessage(&f);
      if (r != MCP2515::ERROR_OK) break;
      handleFrame(f, now);
    }

    if (expectModeActive && static_cast<uint32_t>(now - expectModeStartMs) >= EXPECT_TIMEOUT_MS) {
      expectModeActive = false;
      Serial.printf("[NO MATCH] %s: Firefly did not report mode=%s(%u) within %lu ms. Last mode=%s(%u).\n",
                    expectModeLabel, modeName(expectMode), static_cast<unsigned>(expectMode),
                    static_cast<unsigned long>(EXPECT_TIMEOUT_MS),
                    haveStatus ? modeName(lastStatusMode) : "UNKNOWN",
                    static_cast<unsigned>(haveStatus ? lastStatusMode : 0xFF));
    }
    if (expectSpActive && static_cast<uint32_t>(now - expectSpStartMs) >= EXPECT_TIMEOUT_MS) {
      expectSpActive = false;
      Serial.printf("[NO MATCH] Firefly did not report heat setpoint raw=%u within %lu ms. Last raw=%u (%.1f F).\n",
                    static_cast<unsigned>(expectSpRaw),
                    static_cast<unsigned long>(EXPECT_TIMEOUT_MS),
                    static_cast<unsigned>(lastStatusSetpointRaw),
                    rawToDegF(lastStatusSetpointRaw));
    }

    if (listenActive && static_cast<uint32_t>(now - listenStartMs) >= LISTEN_WINDOW_MS) {
      finishListen();
    }

    if (static_cast<uint32_t>(now - lastErrorPollMs) >= ERROR_POLL_MS) {
      lastErrorPollMs = now;
      const uint8_t flags = can.getErrorFlags();
      if (flags & (MCP2515::EFLG_RX0OVR | MCP2515::EFLG_RX1OVR)) {
        can.clearRXnOVRFlags();
        Serial.println("[CAN] RX overflow flag seen and cleared.");
      }
      if (flags & MCP2515::EFLG_TXBO) {
        Serial.println("[CAN] TX bus-off flag: check 250k wiring and termination.");
      }
    }
  }
}
