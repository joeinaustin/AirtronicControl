#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

// Forward declarations for PROGMEM HTML pages (defined near end of file)
extern const char HOME_HTML[] PROGMEM;
extern const char BRIDGE_HTML[] PROGMEM;
extern const char DEBUG_HTML[] PROGMEM;
extern const char TEST_250K_HTML[] PROGMEM;
extern const char TEST_500K_HTML[] PROGMEM;
extern const char SETTINGS_HTML[] PROGMEM;
extern const char BARE_HTML[] PROGMEM;

// ============================================================================
// Kilo-Bridge — ESP32-C3/S3 + MCP2515 (250k Firefly listen-only) + TWAI (500k heater)
// Per WIRING_ESP32C3_TWAI_MCP2515.md:
//   MCP2515 (SPI, CS=10)  -> 250k Firefly bus, listen-only, receives extended frames
//   TWAI  (internal, TX=7 RX=3) -> 500k heater bus, normal mode, TX+RX standard frames
// Transceiver: SN65HVD230 on TWAI GPIO 7/3 (direct 3.3V, no shifter) for 500k heater.
//   MCP2515 on TXS0108E (A1-A4/B1-B4: GPIO 4 SCK, 6 MOSI, 5 MISO, 10 CS, 1 INT) for 250k Firefly.
// ============================================================================

// ============================================================================
// Wi-Fi Access Point
// ============================================================================
#define BRIDGE_AP_SSID "EsparFireflyBridge"
#define BRIDGE_AP_PASS "abcdefgh"

// Hardware pin/baud constants are intentionally not used in this stub build:
// MCP2515/TWAI drivers are disabled, so no SPI/TWAI init or pin configuration runs.

// ============================================================================
// 500k TWAI constants (heater normal mode)
// ============================================================================
namespace mcp250k {

enum class Phase : uint8_t { Monitor, Hello, Running, Stopping };

Phase phase = Phase::Monitor;

uint32_t boot_ms = 0;
uint32_t run_started_ms = 0;
uint32_t stop_started_ms = 0;
uint32_t last_heartbeat_ms = 0;
uint32_t last_command_ms = 0;
uint32_t rx_overflows = 0;

bool have_status = false;
uint32_t last_status_ms = 0;
uint32_t last_alive_ms = 0;
uint8_t heater_state = 0;
uint8_t heater_substate = 0;
uint8_t heater_fault = 0;
uint16_t heater_temp_raw = 0;
bool fan_confirmed = false;

}  // namespace mcp250k

using namespace mcp250k;

// ============================================================================
// 250k Firefly constants (stub build: no MCP2515 hardware)
// ============================================================================
static constexpr uint32_t CAN_ACTIVE_WINDOW_MS = 30000UL;
static constexpr uint32_t STATUS_ACTIVE_MS = 5000UL;
static constexpr uint32_t STATUS_IDLE_MS = 60000UL;

constexpr uint8_t RVC_MODE_OFF      = 0;
constexpr uint8_t RVC_MODE_COOL     = 1;
constexpr uint8_t RVC_MODE_HEAT     = 2;
constexpr uint8_t RVC_MODE_AUTO     = 3;
constexpr uint8_t RVC_MODE_FAN_ONLY = 4;
constexpr uint8_t RVC_MODE_AUX_HEAT = 5;

constexpr uint8_t FIREFLY_COOLING_INSTANCES = 3;
constexpr uint32_t ROOM_STALE_MS = 20000UL;
constexpr uint32_t EXTERNAL_COOLING_HOLD_MS = 15000UL;
constexpr uint32_t SETPOINT_SETTLE_MS = 30000UL;

// Firefly decoded state (stub: no 250k MCP2515 hardware)
bool g_fireflyRoomValid = false;
uint16_t g_fireflyRoomRaw = 0;
uint32_t g_fireflyRoomRxMs = 0;
bool g_thermostatValid = false;
uint32_t g_lastThermostatRxMs = 0;
uint32_t g_lastCommand1RxMs = 0;
uint8_t g_fireflyDesiredMode = RVC_MODE_OFF;
uint16_t g_fireflySetpointF = 70;
bool g_hasFireflySetpoint = false;
uint32_t g_setpointLastChangedMs = 0;
uint16_t g_heatSetpointRaw = 0;
bool g_heatTestRunning = false;
bool g_zoneCoolingActive[FIREFLY_COOLING_INSTANCES] = {false, false, false};
bool g_externalCoolingActive = false;
uint32_t g_externalCoolingRxMs = 0;

// Stub build: bridge arbitration/rate-limit state not used.
uint32_t g_lastStatusLogMs = 0;

// Error counters (status only; hardware error reporting is stubbed)
uint32_t g_lastErrRepeatCount = 0;
uint32_t g_totalErrorCount = 0;

// Last test result
char g_lastTestCmd[32] = "";
bool g_lastTestOk = false;
uint32_t g_lastTestMs = 0;

// ============================================================================
// Globals
// ============================================================================
WebServer server(80);
Preferences g_prefs;

// AP settings (NVS)
char g_ap_ssid[33] = BRIDGE_AP_SSID;
char g_ap_pass[65] = BRIDGE_AP_PASS;
static constexpr char PREFS_NAMESPACE[] = "bridge";
static constexpr char PREFS_KEY_SSID[] = "ap_ssid";
static constexpr char PREFS_KEY_PASS[] = "ap_pass";
static constexpr char PREFS_KEY_LIVE[] = "live";

// Bridge state
enum class BridgePhase : uint8_t {
  PASSIVE_LISTEN = 0,
  WAKE_VERIFY    = 1,
  STEP_DECODE    = 2,
  STEP_SAFE_OFF  = 3,
  STEP_RULES     = 4,
  STEP_LIVE_TEST = 5,
  LIVE           = 6
};

struct RecentFrame {
  uint32_t id = 0;
  uint8_t dlc = 0;
  uint8_t data[8] = {0};
  uint32_t ms = 0;
};

static constexpr uint8_t RECENT_250K_SLOTS = 6;
static constexpr uint8_t RECENT_TX_SLOTS = 6;
static constexpr uint8_t RECENT_RX_SLOTS = 6;

BridgePhase g_phase = BridgePhase::PASSIVE_LISTEN;
bool g_liveMode = false;
bool g_bussesConfirmed = false;
bool g_simCoolingTest = false;
char g_lastActionMsg[96] = "Listening passively on both buses. TX is locked until you approve it via the web UI.";

static constexpr uint32_t MCP_TEST_MS = 15000UL;
bool g_mcpTestActive = false;
uint32_t g_mcpTestStartMs = 0;
uint32_t g_mcpTestNextTryMs = 0;
uint32_t g_mcpTestAttempts = 0;
uint8_t g_mcpTestFailStreak = 0;
uint8_t g_mcpTestRecovery = 0;
bool g_mcpTestOk = false;
char g_mcpTestMsg[192] = "No test run yet.";
char g_mcpTestComms[16] = "none";
uint8_t g_mcpTestCanStat = 0;
uint8_t g_mcpTestEflg = 0;
bool g_mcpTestRwOk = false;
uint8_t g_mcpSubPassed = 0;
uint8_t g_mcpSubFailed = 0;
char g_mcpSubFailures[256] = "";

// Serial debug mode (ON by default until final release)
static bool g_debugMode = false;

// WiFi/AP health logging
static uint32_t g_lastWifiLogMs = 0;
static uint32_t g_wifiLastOkMs = 0;
static uint32_t g_httpReqCount = 0;

// TWAI (500k heater) bus counters
bool g_fireflyTwaiReady = false;   // TWAI driver ready
uint32_t g_250kRxCount = 0;        // MCP2515 Firefly RX count
uint32_t g_250kLastRxMs = 0;
uint32_t g_250kLastId = 0;
RecentFrame g_recent250[RECENT_250K_SLOTS];
uint8_t g_recent250Head = 0;
RecentFrame g_recentTx[RECENT_TX_SLOTS];
uint8_t g_recentTxHead = 0;
RecentFrame g_recentRx[RECENT_RX_SLOTS];
uint8_t g_recentRxHead = 0;
uint32_t g_500kRxCount = 0;        // TWAI heater RX count
uint32_t g_500kTxCount = 0;        // TWAI heater TX count
uint32_t g_500kLastRxMs = 0;
uint32_t g_500kLastId = 0;
uint32_t g_txFailedCount = 0;
uint32_t g_lastCanRxMs = 0;

// ============================================================================
// Helpers (shared)
// ============================================================================
const char* modeText(uint8_t m) {
  switch (m) {
    case RVC_MODE_OFF:      return "OFF";
    case RVC_MODE_COOL:     return "COOL";
    case RVC_MODE_HEAT:     return "HEAT";
    case RVC_MODE_AUTO:     return "AUTO";
    case RVC_MODE_FAN_ONLY: return "FAN_ONLY";
    case RVC_MODE_AUX_HEAT: return "AUX_HEAT";
  }
  return "UNKNOWN";
}

const char* phaseText(BridgePhase p) {
  switch (p) {
    case BridgePhase::PASSIVE_LISTEN: return "Passive Listen";
    case BridgePhase::WAKE_VERIFY:    return "Wake Verify";
    case BridgePhase::STEP_DECODE:    return "Step Decode";
    case BridgePhase::STEP_SAFE_OFF:  return "Step Safe Off";
    case BridgePhase::STEP_RULES:     return "Step Rules";
    case BridgePhase::STEP_LIVE_TEST: return "Step Live Test";
    case BridgePhase::LIVE:           return "LIVE BRIDGE";
  }
  return "Unknown";
}

const char* mcpPhaseName() {
  switch (phase) {
    case Phase::Monitor: return "MONITOR";
    case Phase::Hello:   return "HELLO";
    case Phase::Running: return "RUNNING";
    case Phase::Stopping:return "STOPPING";
  }
  return "?";
}

void setActionMsg(const char* msg) {
  snprintf(g_lastActionMsg, sizeof(g_lastActionMsg), "%s", msg);
  Serial.printf("[UI] %s\n", g_lastActionMsg);
}

bool rvcTempValid(uint16_t raw) {
  return raw >= 7000U && raw <= 11500U;
}

float rvcRawToCelsius(uint16_t raw) {
  return (static_cast<float>(raw) * 0.03125f) - 273.0f;
}

uint16_t celsiusToHeaterRaw(float tempC) {
  long raw = lroundf((tempC + 50.0f) * 10.0f);
  if (raw < 100L) raw = 100L;
  if (raw > 1200L) raw = 1200L;
  return static_cast<uint16_t>(raw);
}

uint16_t fahrenheitToHeaterRaw(uint16_t tempF) {
  float tempC = (static_cast<float>(tempF) - 32.0f) * 5.0f / 9.0f;
  return celsiusToHeaterRaw(tempC);
}

uint16_t celsiusToClampedFahrenheit(float tempC) {
  long f = lroundf((tempC * 9.0f / 5.0f) + 32.0f);
  if (f < 45L) f = 45L;
  if (f > 99L) f = 99L;
  return static_cast<uint16_t>(f);
}

bool controlRoomFresh(uint32_t now) {
  return g_fireflyRoomValid && (now - g_fireflyRoomRxMs) <= ROOM_STALE_MS;
}

bool isCoolingActive(uint32_t now) {
  if (g_simCoolingTest) return true;
  for (uint8_t i = 0; i < FIREFLY_COOLING_INSTANCES; ++i) {
    if (g_zoneCoolingActive[i]) return true;
  }
  if (g_externalCoolingActive && (now - g_externalCoolingRxMs) <= EXTERNAL_COOLING_HOLD_MS) return true;
  if (g_externalCoolingActive && (now - g_externalCoolingRxMs) > EXTERNAL_COOLING_HOLD_MS) {
    g_externalCoolingActive = false;
  }
  return false;
}



// ============================================================================
// AP Settings (NVS)
// ============================================================================
void loadApSettings() {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) {
    snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", BRIDGE_AP_SSID);
    snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", BRIDGE_AP_PASS);
    return;
  }
  String ssid = g_prefs.getString(PREFS_KEY_SSID, BRIDGE_AP_SSID);
  String pass = g_prefs.getString(PREFS_KEY_PASS, BRIDGE_AP_PASS);
  g_prefs.end();
  if (ssid.length() == 0 || ssid.length() >= sizeof(g_ap_ssid)) {
    snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", BRIDGE_AP_SSID);
  } else {
    snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", ssid.c_str());
  }
  if (pass.length() == 0 || pass.length() >= sizeof(g_ap_pass)) {
    snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", BRIDGE_AP_PASS);
  } else {
    snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", pass.c_str());
  }
}

bool saveApSettings(const char* ssid, const char* pass) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  g_prefs.putString(PREFS_KEY_SSID, ssid);
  g_prefs.putString(PREFS_KEY_PASS, pass);
  g_prefs.end();
  snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", ssid);
  snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", pass);
  return true;
}

void saveLiveState(bool live) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return;
  g_prefs.putBool(PREFS_KEY_LIVE, live);
  g_prefs.end();
}

void loadLiveState() {
  g_liveMode = false;
  g_phase = BridgePhase::PASSIVE_LISTEN;
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return;
  g_liveMode = g_prefs.getBool(PREFS_KEY_LIVE, false);
  g_prefs.end();
  if (g_liveMode) {
    g_phase = BridgePhase::LIVE;
    Serial.println("[NVS] Restored LIVE bridge state.");
  }
}

void applyApSettings() {
  WiFi.softAPdisconnect();
  delay(10);
  WiFi.softAP(g_ap_ssid, g_ap_pass);
  Serial.printf("[AP] SSID=%s pass=%s URL=http://%s/\n",
                g_ap_ssid, g_ap_pass, WiFi.softAPIP().toString().c_str());
}

// ============================================================================
// STUB LAYER — hardware disabled (MCP2515/TWAI/heater)
// Replace one stub at a time with the original real implementation.
// ============================================================================
bool initFireflyTwai() {
  return false;  // STUB: no TWAI hardware
}

void receiveFireflyFrames() {
  // STUB: no TWAI receive
}

bool enqueue(uint32_t id, const uint8_t* data, uint8_t dlc, const char* label) {
  (void)id; (void)data; (void)dlc; (void)label;
  return false;  // STUB: no CAN transmit queue
}

void clearTxQueue() {
  // STUB: nothing to clear
}

void queueCommandGroup(bool heat, uint16_t setpointRaw, uint32_t now) {
  (void)heat; (void)setpointRaw; (void)now;
  // STUB: no 500k heater commands
}

void queueHeartbeat() {
  // STUB: no 500k heartbeat
}

void queueInitBurst() {
  // STUB: no 500k init burst
}

void pumpTx(uint32_t now) {
  (void)now;
  // STUB: no TWAI transmit
}

void checkErrorFlags(uint32_t now) {
  (void)now;
  // STUB: no MCP2515 error flags
}

void beginStopping(const char* reason) {
  (void)reason;
  if (phase != Phase::Running) return;
  Serial.println("STUB: stop requested (hardware disabled).");
  g_liveMode = false;
  g_phase = BridgePhase::PASSIVE_LISTEN;
  g_heatTestRunning = false;
  g_heatSetpointRaw = 0;
  saveLiveState(false);
  clearTxQueue();
  stop_started_ms = millis();
  phase = Phase::Monitor;
  setActionMsg("STUB: stopped (hardware disabled).");
}

void servicePeriodic(uint32_t now) {
  (void)now;
  // STUB: no periodic TX
}

void serviceSafety(uint32_t now) {
  (void)now;
  // STUB: no hardware safety monitoring
}

bool heaterFresh(uint32_t now) {
  (void)now;
  return false;  // STUB: no 500k heater status/heartbeat
}

void mcpStartHello() {
  if (phase != Phase::Monitor) {
    Serial.println("REFUSED: a run is already in progress.");
    return;
  }
  Serial.println("STUB: HELLO accepted (hardware disabled).");
  run_started_ms = millis();
  phase = Phase::Hello;
  setActionMsg("STUB: HELLO accepted (hardware disabled).");
}

void mcpStartHeat() {
  if (phase != Phase::Monitor && phase != Phase::Hello) {
    Serial.println("REFUSED: a run is already in progress.");
    return;
  }
  Serial.println("STUB: HEAT accepted (hardware disabled).");
  run_started_ms = millis();
  phase = Phase::Running;
  setActionMsg("STUB: HEAT accepted (hardware disabled).");
}

void startLiveRun(bool restored) {
  (void)restored;
  clearTxQueue();
  run_started_ms = millis();
  phase = Phase::Running;
  g_liveMode = true;
  g_phase = BridgePhase::LIVE;
  g_bussesConfirmed = false;
  saveLiveState(true);
  Serial.println("STUB: GO LIVE accepted (hardware disabled).");
  setActionMsg("STUB: GO LIVE accepted (hardware disabled).");
}

void mcpStop() {
  if (phase == Phase::Hello) {
    clearTxQueue();
    phase = Phase::Monitor;
    Serial.println("STUB: HELLO stopped.");
  } else if (phase == Phase::Running) {
    beginStopping("operator request");
  } else {
    Serial.println("No run in progress.");
  }
}

void printStatus() {
  uint32_t now = millis();
  Serial.printf("STATUS [STUB] phase=%s mcpPhase=%s live=%d heatTestRunning=%d bussesOk=%d rx250=%lu rx500=%lu tx500=%lu txFailed=%lu rxOverflows=%lu\n",
                phaseText(g_phase), mcpPhaseName(),
                g_liveMode ? 1 : 0, g_heatTestRunning ? 1 : 0,
                g_bussesConfirmed ? 1 : 0,
                static_cast<unsigned long>(g_250kRxCount),
                static_cast<unsigned long>(g_500kRxCount),
                static_cast<unsigned long>(g_500kTxCount),
                static_cast<unsigned long>(g_txFailedCount),
                static_cast<unsigned long>(rx_overflows));
  Serial.printf("STATUS [STUB] ffMode=%s ffSpF=%u roomFresh=%d cool=%d coolSim=%d errTotal=%lu errRep=%lu\n",
                modeText(g_fireflyDesiredMode), g_fireflySetpointF,
                controlRoomFresh(now) ? 1 : 0, isCoolingActive(now) ? 1 : 0,
                g_simCoolingTest ? 1 : 0,
                static_cast<unsigned long>(g_totalErrorCount),
                static_cast<unsigned long>(g_lastErrRepeatCount));
  Serial.printf("STATUS [STUB] heaterState=0x%02X heaterFault=0x%02X fanConfirmed=%s\n",
                heater_state, heater_fault, fan_confirmed ? "yes" : "no");
  Serial.printf("STATUS [STUB] mcpTestActive=%d mcpTestOk=%d mcpSubPassed=%u mcpSubFailed=%u mcpTestComms=%s mcpTestCanStat=0x%02X mcpTestEflg=0x%02X\n",
                g_mcpTestActive ? 1 : 0, g_mcpTestOk ? 1 : 0,
                g_mcpSubPassed, g_mcpSubFailed,
                g_mcpTestComms, g_mcpTestCanStat, g_mcpTestEflg);
  if (g_mcpSubFailed > 0)
    Serial.printf("STATUS [STUB] mcpSubFailures=%s\n", g_mcpSubFailures);
  Serial.printf("STATUS [STUB] lastAction=%s\n", g_lastActionMsg);
}

// ============================================================================
// MCP2515 stubs (250k Firefly listen-only)
// ============================================================================
void mcpProbeComms() {
  g_mcpTestCanStat = 0xFF;
  g_mcpTestEflg = 0xFF;
  g_mcpTestRwOk = false;
  strcpy(g_mcpTestComms, "none");
  Serial.println("[MCP STUB] hardware disabled; no SPI probe.");
}

void mcpRecoveryStep(uint8_t level) {
  (void)level;
  Serial.println("[MCP STUB] recovery skipped (hardware disabled).");
}

void mcpRecordSubTest(const char* name, bool ok) {
  if (ok) {
    g_mcpSubPassed++;
  } else {
    g_mcpSubFailed++;
    size_t len = strlen(g_mcpSubFailures);
    if (len > 0 && len < sizeof(g_mcpSubFailures) - 2) {
      g_mcpSubFailures[len] = ';';
      g_mcpSubFailures[len + 1] = ' ';
    }
    snprintf(g_mcpSubFailures + len, sizeof(g_mcpSubFailures) - len, "FAIL: %s", name);
  }
}

void serviceMcpTest(uint32_t now) {
  (void)now;
  if (!g_mcpTestActive) return;
  g_mcpTestActive = false;
  g_mcpTestOk = false;
  g_mcpSubPassed = 0;
  g_mcpSubFailed = 0;
  g_mcpSubFailures[0] = '\0';
  strcpy(g_mcpTestComms, "none");
  g_mcpTestCanStat = 0xFF;
  g_mcpTestEflg = 0xFF;
  snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
           "STUB: MCP2515 hardware disabled; test not run.");
  Serial.println("[MCP TEST] STUB: hardware disabled; test not run.");
}

void pollFireflyMcp2515(uint32_t now) {
  (void)now;
  // STUB: no MCP2515 receive
}

bool isBufferError(const char* message) {
  (void)message;
  return false;  // STUB
}

void addError(const char* message) {
  (void)message;
  // STUB: no hardware error reporting
}

// ============================================================================
// Serial command interface
// ============================================================================
void processBridgeCmd(const char* cmd, const char* source) {
  const uint32_t now = millis();
  String cmdStr(cmd);
  cmdStr.toLowerCase();
  cmdStr.trim();
  const bool serialSource = (strcmp(source, "serial") == 0);
  const auto serialPrint = [&](const char* msg) {
    if (serialSource) Serial.println(msg);
  };
  const auto serialPrintf = [&](const char* fmt, ...) {
    if (!serialSource) return;
    va_list args;
    va_start(args, fmt);
    char buf[256];
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    Serial.println(buf);
  };

  int sp = cmdStr.indexOf(' ');
  String cmdWord = (sp >= 0) ? cmdStr.substring(0, sp) : cmdStr;
  String cmdArgs = (sp >= 0) ? cmdStr.substring(sp + 1) : "";
  cmdArgs.trim();

  if (cmdWord == "debug") {
    if (cmdArgs == "on") {
      g_debugMode = true;
      serialPrint("[DEBUG] Debug mode ON");
    } else if (cmdArgs == "off") {
      g_debugMode = false;
      serialPrint("[DEBUG] Debug mode OFF");
    } else {
      serialPrintf("[DEBUG] Debug mode is %s", g_debugMode ? "ON" : "OFF");
    }
    return;
  }

  if (cmdWord == "help") {
    if (serialSource) {
      Serial.println("=== Kilo-Bridge Serial Commands ===");
      Serial.println("DEBUG ON/OFF        - Toggle serial debug mode");
      Serial.println("STATUS              - Full bridge status");
      Serial.println("FRAMES 250K         - Dump recent 250k MCP2515 Firefly frames");
      Serial.println("FRAMES RX           - Dump recent 250k RX frames");
      Serial.println("GO LIVE / GOLIVE    - Activate continuous bridge TX (500k heater)");
      Serial.println("PAUSE / STOP        - Return to passive listen (zero TX)");
      Serial.println("MCP TEST            - STUB: hardware disabled (web: /test-250k)");
      Serial.println("HELLO               - TWAI wake/init burst (500k heater)");
      Serial.println("HEAT                - Start 500k heat run at 80 F (needs fresh Firefly ambient)");
      Serial.println("HEAT <45-99>        - Start 500k heat run at setpoint F");
      Serial.println("OFF / STOP          - Stop heater (500k OFF)");
      Serial.println("TEST OFF            - Queued 500k OFF probe (no heat)");
      Serial.println("TEST HEAT <45-99>   - Test live HEAT on 500k TWAI");
      Serial.println("TEMP-ONLY-BRIDGE    - Forward Firefly ambient to 500k heater room bytes");
      Serial.println("WAKE500             - Send 1x Safe OFF Probe (500k TWAI)");
      Serial.println("HB500               - Queue 0x60D heartbeat on 500k heater bus");
      Serial.println("LISTEN250K          - Show MCP2515 RX stats");
      Serial.println("TEST COOL ON/OFF    - Toggle simulated AC cooling");
      Serial.println("NEXT / PREV         - Advance/retreat commissioning step");
      Serial.println("CLEAR               - Clear frame buffers");
      Serial.println("RESET               - Reset bridge to passive listen");
    }
    return;
  }

  if (cmdWord == "status") {
    printStatus();
    return;
  }

  if (cmdWord == "frames") {
    const char* target = cmdArgs.c_str();
    if (strcmp(target, "250k") == 0 || strcmp(target, "250K") == 0 ||
        strcmp(target, "rx") == 0 || strcmp(target, "RX") == 0) {
      serialPrint("[FRAMES] Recent 250k MCP2515 Firefly RX frames:");
      bool any = false;
      for (uint8_t i = 0; i < RECENT_250K_SLOTS; ++i) {
        uint8_t idx = (g_recent250Head + i) % RECENT_250K_SLOTS;
        const RecentFrame& rf = g_recent250[idx];
        if (rf.id == 0) continue;
        any = true;
        char hex[32];
        size_t hp = 0;
        for (uint8_t b = 0; b < rf.dlc && b < 8; ++b) {
          hp += snprintf(hex + hp, sizeof(hex) - hp, "%02X%s", rf.data[b], (b + 1 < rf.dlc) ? " " : "");
        }
        serialPrintf("[FRAMES] RX %08lX (DGN %05lX): %s",
                     static_cast<unsigned long>(rf.id),
                     static_cast<unsigned long>((rf.id >> 8) & 0x3FFFFUL), hex);
      }
      if (!any) serialPrint("[FRAMES] No 250k frames yet.");
    } else {
      serialPrint("[FRAMES] Usage: FRAMES 250K | RX");
    }
    return;
  }

  if (cmdWord == "golive" || cmdWord == "go live") {
    if (phase == Phase::Stopping) {
      setActionMsg("Cannot GO LIVE while the bridge is stopping.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    if (g_liveMode && g_phase == BridgePhase::LIVE && phase == Phase::Running) {
      setActionMsg("Already live.");
      serialPrint("[SERIAL] ok=1");
      return;
    }
    if (phase == Phase::Monitor || phase == Phase::Hello) {
      startLiveRun(false);
    } else {
      g_liveMode = true;
      g_phase = BridgePhase::LIVE;
      saveLiveState(true);
      setActionMsg("GO LIVE active — continuous bridge TX enabled on 500k heater bus.");
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "pause" || cmdWord == "stop") {
    g_liveMode = false;
    g_phase = BridgePhase::PASSIVE_LISTEN;
    if (phase == Phase::Running) {
      beginStopping("operator request");
    } else if (phase == Phase::Hello) {
      clearTxQueue();
      phase = Phase::Monitor;
    } else if (phase == Phase::Monitor) {
      clearTxQueue();
      phase = Phase::Monitor;
    }
    saveLiveState(false);
    setActionMsg("Paused. Returned to passive listen (zero TX on 500k bus).");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "hello") {
    mcpStartHello();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "heat") {
    mcpStartHeat();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "off" || cmdWord == "stop") {
    mcpStop();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "test" && cmdArgs.startsWith("cool")) {
    if (cmdArgs.indexOf("on") >= 0) {
      g_simCoolingTest = true;
      setActionMsg("Simulated AC cooling ON.");
    } else if (cmdArgs.indexOf("off") >= 0) {
      g_simCoolingTest = false;
      setActionMsg("Simulated AC cooling OFF.");
    }
    serialPrintf("[TEST COOL] Simulated cooling is %s", g_simCoolingTest ? "ON" : "OFF");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "mcp_test") {
    g_mcpTestActive = false;
    g_mcpTestOk = false;
    g_mcpSubPassed = 0;
    g_mcpSubFailed = 0;
    g_mcpSubFailures[0] = '\0';
    g_mcpTestAttempts = 0;
    g_mcpTestFailStreak = 0;
    g_mcpTestRecovery = 0;
    snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "STUB: MCP2515 hardware disabled; test not run.");
    serialPrint("[MCP TEST] STUB: hardware disabled; test not run.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "hb500") {
    if (g_liveMode) { serialPrint("[TEST HB500] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    queueHeartbeat();
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "hb500");
    g_lastTestOk = true;
    g_lastTestMs = millis();
    setActionMsg("Queued 0x60D heartbeat on 500k heater bus.");
    serialPrint("[TEST HB500] ok=1 queued 0x60D heartbeat");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "wake500") {
    if (g_liveMode) { serialPrint("[TEST WAKE500] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    queueInitBurst();
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "wake500");
    g_lastTestOk = true;
    g_lastTestMs = millis();
    setActionMsg("Queued 500k init burst (wake probe).");
    serialPrint("[TEST WAKE500] ok=1 queued init burst");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "test_off") {
    if (g_liveMode) { serialPrint("[TEST OFF] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    if (phase == Phase::Running) {
      beginStopping("operator OFF");
    } else {
      queueCommandGroup(false, 0, now);
    }
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "test_off");
    g_lastTestOk = true;
    g_lastTestMs = millis();
    setActionMsg("Queued 500k OFF probe (no heat).");
    serialPrint("[TEST OFF] ok=1 queued OFF probe");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "test_heat") {
    if (g_liveMode) { serialPrint("[TEST HEAT] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    if (!heaterFresh(now)) {
      serialPrint("[TEST HEAT] Blocked: no fresh 500k heater status/heartbeat from TWAI.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    if (heater_state != 0x03 || heater_fault != 0 || (heater_substate & 0x08)) {
      serialPrintf("[TEST HEAT] Blocked: heater not plain IDLE (state=0x%02X sub=0x%02X fault=0x%02X).",
                   heater_state, heater_substate, heater_fault);
      serialPrint("[SERIAL] ok=0");
      return;
    }
    if (!controlRoomFresh(now)) {
      serialPrint("[TEST HEAT] Blocked: Firefly ambient temp not fresh yet.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    // Use UI setpoint if provided, else Firefly setpoint; convert F->C->heater raw.
    uint16_t setpointRaw;
    if (cmdArgs.length() > 0) {
      int spF = cmdArgs.toInt();
      if (spF >= 45 && spF <= 99) {
        g_fireflySetpointF = static_cast<uint16_t>(spF);
        g_hasFireflySetpoint = true;
        g_setpointLastChangedMs = now;
      }
    }
    setpointRaw = fahrenheitToHeaterRaw(g_fireflySetpointF);
    g_heatSetpointRaw = setpointRaw;
    g_heatTestRunning = true;
    phase = Phase::Running;
    g_phase = BridgePhase::STEP_LIVE_TEST;
    queueCommandGroup(true, setpointRaw, now);
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "test_heat");
    g_lastTestOk = true;
    g_lastTestMs = millis();
    float roomF = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    roomF = roomF * 9.0f / 5.0f + 32.0f;
    float spF = static_cast<float>(g_fireflySetpointF);
    serialPrintf("[TEST HEAT] ok=1 queued HEAT command setpoint=%.1fF ambient=%.1fF (continuous until OFF/pause)", spF, roomF);
    setActionMsg("Test HEAT running — continuous heat + ambient forwarding until OFF/pause.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "temp-only-bridge") {
    if (g_liveMode) { serialPrint("[TEMP-ONLY-BRIDGE] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    if (!g_fireflyRoomValid) {
      serialPrint("[TEMP-ONLY-BRIDGE] Blocked: no Firefly ambient temp from 250k MCP2515 bus.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    if (!controlRoomFresh(now)) {
      serialPrint("[TEMP-ONLY-BRIDGE] Blocked: Firefly ambient temp is stale.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    // Pull ambient from 250k Firefly (MCP2515) and forward to 500k heater (TWAI)
    // as room temperature bytes ONLY. No OFF command, no HEAT command — just temp.
    uint16_t room = g_fireflyRoomRaw != 0 ? g_fireflyRoomRaw : 0x0258;
    const uint8_t cmd[8] = {
        0xFE, 0xFF, 0xFE, 0xFF,
        static_cast<uint8_t>(room & 0xFF), static_cast<uint8_t>(room >> 8), 0xFE, 0xFF};
    enqueue(0x54, cmd, 8, "0x54 TEMP-ONLY");
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "temp-only-bridge");
    g_lastTestOk = true;
    g_lastTestMs = now;
    float roomF = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    roomF = roomF * 9.0f / 5.0f + 32.0f;
    serialPrintf("[TEMP-ONLY-BRIDGE] ok=1 forwarded 250k ambient %.1f F to 500k heater room bytes", roomF);
    setActionMsg("Temp-only bridge: forwarded Firefly ambient to 500k heater.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "listen250k") {
    serialPrintf("[LISTEN250K] rx250=%lu lastId=%08lX lastRxMs=%lu",
                 static_cast<unsigned long>(g_250kRxCount),
                 static_cast<unsigned long>(g_250kLastId),
                 static_cast<unsigned long>(g_250kLastRxMs));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "next") {
    if (static_cast<uint8_t>(g_phase) < static_cast<uint8_t>(BridgePhase::LIVE)) {
      g_phase = static_cast<BridgePhase>(static_cast<uint8_t>(g_phase) + 1);
    }
    setActionMsg(phaseText(g_phase));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "prev") {
    if (static_cast<uint8_t>(g_phase) > 0) {
      g_phase = static_cast<BridgePhase>(static_cast<uint8_t>(g_phase) - 1);
    }
    setActionMsg(phaseText(g_phase));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "clear") {
    g_recent250Head = 0;
    for (uint8_t i = 0; i < RECENT_250K_SLOTS; ++i) g_recent250[i] = RecentFrame{};
    serialPrint("[SERIAL] Frame buffers cleared.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "reset") {
    g_liveMode = false;
    g_simCoolingTest = false;
    g_phase = BridgePhase::PASSIVE_LISTEN;
    g_bussesConfirmed = false;
    phase = Phase::Monitor;
    clearTxQueue();
    saveLiveState(false);
    setActionMsg("Reset. Returned to passive listen (zero TX).");
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "RESET");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  serialPrint("[SERIAL] ok=0 Unknown command.");
}

// ============================================================================
// Web Server Handlers
// ============================================================================
void handleRoot() {
  g_httpReqCount++;
  Serial.println("[DBG: handleRoot entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", HOME_HTML);
  Serial.println("[DBG: handleRoot send done]");
}

void handleBare() {
  g_httpReqCount++;
  Serial.println("[DBG: handleBare entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", BARE_HTML);
  Serial.println("[DBG: handleBare send done]");
}

void handleDebug() {
  Serial.println("[DBG: handleDebug entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", DEBUG_HTML);
  Serial.println("[DBG: handleDebug send done]");
}

void handleBridge() {
  Serial.println("[DBG: handleBridge entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", BRIDGE_HTML);
  Serial.println("[DBG: handleBridge send done]");
}

void handleTest250k() {
  Serial.println("[DBG: handleTest250k entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", TEST_250K_HTML);
  Serial.println("[DBG: handleTest250k send done]");
}

void handleTest500k() {
  Serial.println("[DBG: handleTest500k entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", TEST_500K_HTML);
  Serial.println("[DBG: handleTest500k send done]");
}

void handleSettings() {
  Serial.println("[DBG: handleSettings entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  char json[320];
  snprintf(json, sizeof(json),
           "{\"ssid\":\"%s\",\"pass\":\"%s\",\"msg\":\"AP settings\"}",
           g_ap_ssid, g_ap_pass);
  server.send(200, "application/json", json);
  Serial.println("[DBG: handleSettings send done]");
}

void handleSettingsPage() {
  Serial.println("[DBG: handleSettingsPage entry]");
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  server.send_P(200, "text/html; charset=utf-8", SETTINGS_HTML);
  Serial.println("[DBG: handleSettingsPage send done]");
}

void handleSettingsSave() {
  String ssid = server.arg("ssid");
  String pass = server.arg("pass");
  if (ssid.length() == 0) {
    server.send(400, "text/plain", "SSID is required");
    return;
  }
  if (ssid.length() > 32) {
    server.send(400, "text/plain", "SSID too long (max 32)");
    return;
  }
  if (pass.length() > 0 && pass.length() < 8) {
    server.send(400, "text/plain", "Password must be at least 8 chars or left blank");
    return;
  }
  const char* passStr = pass.length() == 0 ? g_ap_pass : pass.c_str();
  if (!saveApSettings(ssid.c_str(), passStr)) {
    server.send(500, "text/plain", "NVS save failed");
    return;
  }
  applyApSettings();
  server.send(200, "text/plain", "OK");
}

void handleSettingsReset() {
  snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", BRIDGE_AP_SSID);
  snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", BRIDGE_AP_PASS);
  if (!saveApSettings(g_ap_ssid, g_ap_pass)) {
    server.send(500, "text/plain", "NVS reset failed");
    return;
  }
  applyApSettings();
  server.send(200, "text/plain", "OK");
}

void handleApiDebug() {
  Serial.println("[DBG: handleApiDebug entry]");
  if (server.method() == HTTP_POST) {
    g_debugMode = !g_debugMode;
    Serial.printf("[DEBUG] Debug mode %s via web UI\n", g_debugMode ? "ON" : "OFF");
    char json[64];
    snprintf(json, sizeof(json), "{\"debug\":%s}", g_debugMode ? "true" : "false");
    server.send(200, "application/json", json);
    Serial.println("[DBG: handleApiDebug send done]");
    return;
  }
  char json[64];
  snprintf(json, sizeof(json), "{\"debug\":%s}", g_debugMode ? "true" : "false");
  server.send(200, "application/json", json);
  Serial.println("[DBG: handleApiDebug send done]");
}

void handleAction() {
  Serial.println("[DBG: handleAction entry]");
  String cmd = server.arg("cmd");
  if (cmd.length() == 0) {
    server.send(400, "text/plain", "Missing cmd parameter");
    Serial.println("[DBG: handleAction send done (400)]");
    return;
  }
  processBridgeCmd(cmd.c_str(), "web");
  server.send(200, "text/plain", "OK");
  Serial.println("[DBG: handleAction send done]");
}

void handleStatus() {
  g_httpReqCount++;
  Serial.println("[DBG: handleStatus entry]");
  
  const uint32_t now = millis();

  // TWAI hardware disabled: report zero bus errors instead of querying driver state.
  uint32_t twaiMiss = 0;
  uint32_t twaiErr = 0;
  Serial.println("[DBG: handleStatus-twai stub]");
  

  float roomF = 0.0f;
  if (g_fireflyRoomValid) {
    float c = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    roomF = c * 9.0f / 5.0f + 32.0f;
  }

  uint32_t settleRemS = 0;
  if (g_hasFireflySetpoint && (now - g_setpointLastChangedMs) < SETPOINT_SETTLE_MS) {
    settleRemS = (SETPOINT_SETTLE_MS - (now - g_setpointLastChangedMs) + 999UL) / 1000UL;
  }
  Serial.println("[DBG: handleStatus-prep done]");
  

  static char framesJson[700];
  static char txFramesJson[700];
  static char rxFramesJson[700];
  size_t pos = 0;
  pos += snprintf(framesJson + pos, sizeof(framesJson) - pos, "[");
  bool first = true;
  for (uint8_t i = 0; i < RECENT_250K_SLOTS; ++i) {
    uint8_t idx = (g_recent250Head + i) % RECENT_250K_SLOTS;
    const RecentFrame& rf = g_recent250[idx];
    if (rf.id == 0) continue;
    char hexBytes[24];
    size_t hp = 0;
    for (uint8_t b = 0; b < rf.dlc && b < 8; ++b) {
      hp += snprintf(hexBytes + hp, sizeof(hexBytes) - hp, "%02X%s", rf.data[b], (b + 1 < rf.dlc) ? " " : "");
    }
    uint32_t dgn = (rf.id >> 8) & 0x3FFFFUL;
    pos += snprintf(framesJson + pos, sizeof(framesJson) - pos,
                    "%s\"%08lX (DGN %05lX): %s\"",
                    first ? "" : ",",
                    static_cast<unsigned long>(rf.id),
                    static_cast<unsigned long>(dgn),
                    hexBytes);
    first = false;
  }
  snprintf(framesJson + pos, sizeof(framesJson) - pos, "]");
  pos = 0;
  pos += snprintf(txFramesJson + pos, sizeof(txFramesJson) - pos, "[");
  first = true;
  for (uint8_t i = 0; i < RECENT_TX_SLOTS; ++i) {
    uint8_t idx = (g_recentTxHead + i) % RECENT_TX_SLOTS;
    const RecentFrame& rf = g_recentTx[idx];
    if (rf.id == 0) continue;
    char hexBytes[24];
    size_t hp = 0;
    for (uint8_t b = 0; b < rf.dlc && b < 8; ++b) {
      hp += snprintf(hexBytes + hp, sizeof(hexBytes) - hp, "%02X%s", rf.data[b], (b + 1 < rf.dlc) ? " " : "");
    }
    pos += snprintf(txFramesJson + pos, sizeof(txFramesJson) - pos,
                    "%s\"TX %08lX: %s\"",
                    first ? "" : ",",
                    static_cast<unsigned long>(rf.id),
                    hexBytes);
    first = false;
  }
  snprintf(txFramesJson + pos, sizeof(txFramesJson) - pos, "]");

  pos = 0;
  pos += snprintf(rxFramesJson + pos, sizeof(rxFramesJson) - pos, "[");
  first = true;
  for (uint8_t i = 0; i < RECENT_RX_SLOTS; ++i) {
    uint8_t idx = (g_recentRxHead + i) % RECENT_RX_SLOTS;
    const RecentFrame& rf = g_recentRx[idx];
    if (rf.id == 0) continue;
    char hexBytes[24];
    size_t hp = 0;
    for (uint8_t b = 0; b < rf.dlc && b < 8; ++b) {
      hp += snprintf(hexBytes + hp, sizeof(hexBytes) - hp, "%02X%s", rf.data[b], (b + 1 < rf.dlc) ? " " : "");
    }
    pos += snprintf(rxFramesJson + pos, sizeof(rxFramesJson) - pos,
                    "%s\"RX %08lX: %s\"",
                    first ? "" : ",",
                    static_cast<unsigned long>(rf.id),
                    hexBytes);
    first = false;
  }
  snprintf(rxFramesJson + pos, sizeof(rxFramesJson) - pos, "]");
  Serial.println("[DBG: handleStatus-frames done]");
  

  static char json[4096];
  snprintf(json, sizeof(json),
           "{\"phase\":%u,\"bussesOk\":%s,\"rx250\":%lu,\"rx500\":%lu,\"tx500\":%lu,\"txFailed\":%lu,"
           "\"twaiMiss\":%lu,\"twaiErr\":%lu,\"rxOverflows\":%lu,"
            "\"ffMode\":\"%s\",\"ffSpF\":%u,\"roomFresh\":%s,\"roomF\":%.1f,"
            "\"errTotal\":%lu,\"errRep\":%lu,\"liveMode\":%s,\"heatTestRunning\":%s,\"debugMode\":%s,"
            "\"mcpTestActive\":%s,\"mcpTestOk\":%s,\"mcpTestMsg\":\"%s\",\"mcpTestAttempts\":%lu,"
            "\"mcpTestFailStreak\":%lu,\"mcpTestRecovery\":%lu,\"mcpTestComms\":\"%s\","
            "\"mcpTestCanStat\":%u,\"mcpTestEflg\":%u,"
            "\"mcpSubPassed\":%u,\"mcpSubFailed\":%u,\"mcpSubFailures\":\"%s\","
           "\"lastTestCmd\":\"%s\",\"lastTestOk\":%s,\"lastTestMs\":%lu,"
           "\"lastModeMs\":%lu,\"lastSetpointMs\":%lu,\"lastRoomMs\":%lu,\"last250RxMs\":%lu,"
           "\"settleRemS\":%lu,\"cool\":%s,\"coolSim\":%s,\"msg\":\"%s\","
           "\"corePhase\":\"%s\",\"heaterMode\":\"%s\",\"heaterSpF\":%u,"
           "\"stateHex\":\"%02X\",\"faultHex\":\"%02X\","
           "\"last500\":\"%03lX\",\"frames\":%s,\"txFrames\":%s,\"rxFrames\":%s}",
           static_cast<unsigned>(g_phase),
           g_bussesConfirmed ? "true" : "false",
           static_cast<unsigned long>(g_250kRxCount),
           static_cast<unsigned long>(g_500kRxCount),
           static_cast<unsigned long>(g_500kTxCount),
           static_cast<unsigned long>(g_txFailedCount),
           static_cast<unsigned long>(twaiMiss),
           static_cast<unsigned long>(twaiErr),
           static_cast<unsigned long>(rx_overflows),
           modeText(g_fireflyDesiredMode), g_fireflySetpointF,
           controlRoomFresh(now) ? "true" : "false", roomF,
           static_cast<unsigned long>(g_totalErrorCount),
           static_cast<unsigned long>(g_lastErrRepeatCount),
        g_liveMode ? "true" : "false", g_heatTestRunning ? "true" : "false", g_debugMode ? "true" : "false",
           g_mcpTestActive ? "true" : "false", g_mcpTestOk ? "true" : "false",
           g_mcpTestMsg,
           static_cast<unsigned long>(g_mcpTestAttempts),
           static_cast<unsigned long>(g_mcpTestFailStreak),
           static_cast<unsigned long>(g_mcpTestRecovery),
           g_mcpTestComms, g_mcpTestCanStat, g_mcpTestEflg,
           g_lastTestCmd, g_lastTestOk ? "true" : "false",
          static_cast<unsigned long>(g_lastTestMs),
           static_cast<unsigned long>(g_lastThermostatRxMs),
           static_cast<unsigned long>(g_setpointLastChangedMs),
           static_cast<unsigned long>(g_fireflyRoomRxMs),
           static_cast<unsigned long>(g_250kLastRxMs),
           static_cast<unsigned long>(settleRemS),
           isCoolingActive(now) ? "true" : "false",
           g_simCoolingTest ? "true" : "false",
           g_lastActionMsg,
           mcpPhaseName(),
           modeText(g_fireflyDesiredMode),
           g_fireflySetpointF,
           heater_state, heater_fault,
           static_cast<unsigned long>(g_500kLastId),
           framesJson, txFramesJson, rxFramesJson);
  Serial.println("[DBG: handleStatus-json done]");
  

  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Connection", "close");
  Serial.println("[DBG: handleStatus-header done]");
  
  server.send(200, "application/json", json);
  Serial.println("[DBG: handleStatus-send done]");
  
}

void logPeriodicStatus(uint32_t now) {
  const bool canActive = (now - g_lastCanRxMs) <= CAN_ACTIVE_WINDOW_MS;
  const uint32_t interval = canActive ? STATUS_ACTIVE_MS : STATUS_IDLE_MS;
  if ((now - g_lastStatusLogMs) < interval) return;
  g_lastStatusLogMs = now;
  Serial.printf("[STATUS] UI=%u MCP=%s | 250kRX=%lu 500kRX=%lu TX=%lu | Firefly=%s %uF | AP=%s\n",
                static_cast<unsigned>(g_phase), mcpPhaseName(),
                static_cast<unsigned long>(g_250kRxCount),
                static_cast<unsigned long>(g_500kRxCount),
                static_cast<unsigned long>(g_500kTxCount),
                modeText(g_fireflyDesiredMode), g_fireflySetpointF,
                WiFi.softAPIP().toString().c_str());
}

// ============================================================================
// HTML Pages (embedded PROGMEM)
// ============================================================================
const char HOME_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Firefly -> Espar Bridge — Home</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:16px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;margin-bottom:16px}
  .badge{display:inline-block;padding:4px 9px;border-radius:999px;font-size:12px;font-weight:700}
  .ok{background:#065f46;color:#a7f3d0}.warn{background:#92400e;color:#fde68a}.live{background:#1d4ed8;color:#dbeafe}.bad{background:#7f1d1d;color:#fecaca}
  button{border:0;border-radius:10px;padding:28px 40px;font-weight:900;cursor:pointer;font-size:20px;min-height:72px;min-width:200px;display:block;width:100%;margin:10px 0}
  button:active{transform:scale(0.97)}
  .btn-pri{background:#2563eb;color:#fff}.btn-sec{background:#4f46e5;color:#fff}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:12px 0}
  .kv{background:#111827;padding:10px 12px;border-radius:8px;font-size:13px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase}
  .status-row{background:#111827;border:1px solid #374151;border-radius:8px;padding:14px;margin:14px 0}
  .sticky{position:sticky;top:0;background:#1f2937;border:1px solid #374151;border-radius:10px;padding:12px;margin-bottom:16px;z-index:10}
  .row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;justify-content:space-between}
  #homeLiveBtn{width:auto;min-width:180px}
  p{font-size:13px;color:#9ca3af;margin:8px 0}
  a{color:#93c5fd;text-decoration:none}
  a:hover{text-decoration:underline}
</style>
</head>
<body>
<div class="sticky">
  <div class="row">
    <div><span id="homeLiveLabel" class="badge bad">IDLE</span> — Bridge TX</div>
    <button id="homeLiveBtn" class="btn-live">GO LIVE</button>
  </div>
</div>
<div class="card">
  <h2 style="margin-top:0">Firefly &rarr; Espar Bridge</h2>
  <p>Main landing page. Status summary and links to every sub-page.</p>
</div>
<div class="status-row" id="homeStatus">
  <div class="grid">
    <div class="kv"><b>Phase</b><span id="homePhase" class="badge warn">-</span></div>
    <div class="kv"><b>Bridge TX</b><span id="homeTx" class="badge bad">IDLE</span></div>
    <div class="kv"><b>250k Firefly RX</b><span id="home250" class="badge bad">-</span></div>
    <div class="kv"><b>500k Heater RX/TX</b><span id="home500" class="badge bad">-</span></div>
    <div class="kv"><b>Errors</b><span id="homeErr" class="badge bad">-</span></div>
  </div>
</div>
<div class="card">
  <h3>Bridge Commissioning UI</h3>
  <p>Main control page: GO LIVE / STOP LIVE, telemetry, commissioning steps, recent TX/RX frames. No test buttons here.</p>
  <button class="btn-pri" onclick="location.href='/bridge'">Open Bridge UI</button>
</div>
<div class="card">
  <h3>500k Heater CAN Test</h3>
  <p>Test buttons send a single frame on the 500k TWAI heater bus. Disabled when LIVE BRIDGE is active.</p>
  <button class="btn-sec" onclick="location.href='/test-500k'">Open 500k Test Page</button>
</div>
<div class="card">
  <h3>250k Firefly CAN Test</h3>
  <p>Listen-only page showing primary Firefly frame status. No TX possible on 250k bus.</p>
  <button class="btn-sec" onclick="location.href='/test-250k'">Open 250k Test Page</button>
</div>
<div class="card">
  <h3>Access Point Settings</h3>
  <p>Change Wi-Fi AP name (SSID) and password. Saved in ESP32 NVS.</p>
  <button class="btn-sec" onclick="location.href='/settings'">Open Settings</button>
</div>
<div class="card">
  <h3>Debug &amp; Status API</h3>
  <p>Debug page and raw JSON status endpoint for testing.</p>
  <button class="btn-sec" onclick="location.href='/debug'">Open Debug Page</button>
  <button class="btn-sec" onclick="location.href='/api/status'">View /api/status JSON</button>
</div>
<script>
async function act(cmd){
  const btn = document.getElementById('homeLiveBtn');
  btn.disabled = true;
  await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
  btn.disabled = false;
  refresh();
}
async function refresh(){
  try{
    const r = await fetch('/api/status');
    const s = await r.json();
    const p = s.phase;
    document.getElementById('homePhase').textContent = (p === 6) ? 'LIVE BRIDGE' : ('Step ' + p);
    document.getElementById('homePhase').className = 'badge ' + (p === 6 ? 'live' : 'warn');
    document.getElementById('homeTx').textContent = s.liveMode === 'true' ? 'LIVE' : 'IDLE';
    document.getElementById('homeTx').className = 'badge ' + (s.liveMode === 'true' ? 'live' : 'bad');
    const liveBtn = document.getElementById('homeLiveBtn');
    const liveLabel = document.getElementById('homeLiveLabel');
    if (s.liveMode === 'true') {
      liveLabel.textContent = 'LIVE BRIDGE';
      liveLabel.className = 'badge live';
      liveBtn.textContent = 'STOP LIVE BRIDGE';
      liveBtn.className = 'btn-red';
      liveBtn.onclick = function(){ act('pause'); };
    } else {
      liveLabel.textContent = 'IDLE';
      liveLabel.className = 'badge bad';
      liveBtn.textContent = 'GO LIVE';
      liveBtn.className = 'btn-live';
      liveBtn.onclick = function(){ act('golive'); };
    }
    document.getElementById('home250').textContent = s.rx250 + ' (miss=' + s.twaiMiss + ' err=' + s.twaiErr + ' ovf=' + s.rxOverflows + ')';
    document.getElementById('home250').className = 'badge ' + (s.rx250 > 0 ? 'ok' : 'bad');
    document.getElementById('home500').textContent = (s.rx500||0) + ' / ' + (s.tx500||0);
    document.getElementById('home500').className = 'badge ' + ((s.rx500||0) > 0 ? 'ok' : 'bad');
    document.getElementById('homeErr').textContent = s.errTotal + (s.errRep > 1 ? ' (x' + s.errRep + ')' : '');
  } catch(e){}
}
setInterval(refresh, 5000);
refresh();
</script>
</body>
</html>
)rawliteral";

const char BRIDGE_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Firefly -> Espar Bridge — Bridge UI</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:12px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:14px;margin-bottom:12px}
  .badge{display:inline-block;padding:4px 9px;border-radius:999px;font-size:12px;font-weight:700}
  .ok{background:#065f46;color:#a7f3d0}.warn{background:#92400e;color:#fde68a}.live{background:#1d4ed8;color:#dbeafe}.bad{background:#7f1d1d;color:#fecaca}
  button{border:0;border-radius:10px;padding:24px 36px;font-weight:900;cursor:pointer;font-size:19px;min-height:64px;min-width:140px}
  button:active{transform:scale(0.97)}
  .btn-sec{background:#4f46e5;color:#fff}.btn-pri{background:#2563eb;color:#fff}.btn-live{background:#16a34a;color:#fff}.btn-red{background:#dc2626;color:#fff}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:8px;margin-top:8px}
  .kv{background:#111827;padding:8px 10px;border-radius:8px;font-size:13px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase}
  pre{background:#111827;padding:10px;border-radius:8px;overflow:auto;font-size:12px;margin:8px 0 0;min-height:120px;max-height:400px}
  h2{margin:0 0 8px;font-size:17px}
  h3{margin:0 0 8px;font-size:15px;color:#9ca3af}
  p{font-size:13px;color:#d1d5db;margin:8px 0}
  .sticky{position:sticky;top:0;background:#1f2937;border:1px solid #374151;border-radius:10px;padding:12px;margin-bottom:12px;z-index:10}
  .row{display:flex;flex-wrap:wrap;gap:8px;align-items:center;justify-content:space-between}
  .msg{margin-top:8px;font-size:13px;color:#d1d5db}
  .entity-box{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:8px;margin-top:8px}
  .entity-box h3{grid-column:1/-1}
</style>
</head>
<body>

<div class="sticky">
  <div class="row">
    <div>
      <span id="phaseBadge" class="badge warn">LOADING</span>
      <span id="txBadge" class="badge bad">IDLE</span>
      <span id="b250Badge" class="badge bad">250k: 0</span>
      <span id="b500Badge" class="badge bad">500k: 0</span>
    </div>
    <div style="display:flex;gap:8px">
      <button class="btn-sec" onclick="location.href='/'">Home</button>
      <button class="btn-sec" onclick="history.back()">Back</button>
      <button id="btnGoLiveTop" class="btn-live" style="font-size:18px;padding:20px 32px;min-height:60px">GO LIVE (Skip Tests)</button>
    </div>
  </div>
  <div class="msg" id="msgLine">Listening passively on both buses. TX is locked until you approve it via the web UI.</div>
</div>

<div class="card">
  <h2>Heater Status (500k TWAI)</h2>
  <div class="entity-box">
    <div class="kv"><b>Phase</b><span id="hPhase">-</span></div>
    <div class="kv"><b>Mode</b><span id="hMode">-</span></div>
    <div class="kv"><b>Setpoint</b><span id="hSpF">-</span> °F</div>
    <div class="kv"><b>State</b><span id="hState">-</span></div>
    <div class="kv"><b>Fault</b><span id="hFault">-</span></div>
    <div class="kv"><b>Cooling Active</b><span id="hCool">-</span></div>
    <div class="kv"><b>Sim Cooling</b><span id="hCoolSim">-</span></div>
    <div class="kv"><b>Settle Remaining</b><span id="hSettle">-</span> s</div>
    <div class="kv"><b>500k RX / TX</b><span id="h500RxTx">- / -</span></div>
    <div class="kv"><b>Failed TX</b><span id="hTxFailed">-</span></div>
    <div class="kv"><b>Last 500k ID</b><span id="hLast500">-</span></div>
    <div class="kv"><b>TWAI Miss / Err</b><span id="hTwai">- / -</span></div>
  </div>
</div>

<div class="card">
  <h2>Firefly Status (250k MCP2515 Listen-Only)</h2>
  <div class="entity-box">
    <div class="kv"><b>Mode</b><span id="fMode">-</span></div>
    <div class="kv"><b>Setpoint</b><span id="fSpF">-</span> °F</div>
    <div class="kv"><b>Ambient Temp</b><span id="fRoom">-</span> °F</div>
    <div class="kv"><b>Ambient Fresh?</b><span id="fRoomFresh">-</span></div>
    <div class="kv"><b>Mode Last Updated</b><span id="fLastMode">-</span></div>
    <div class="kv"><b>Setpoint Last Updated</b><span id="fLastSp">-</span></div>
    <div class="kv"><b>Ambient Last Updated</b><span id="fLastRoom">-</span></div>
    <div class="kv"><b>Last 250k Frame</b><span id="fLast250Rx">-</span></div>
    <div class="kv"><b>250k RX Count</b><span id="fRx250">-</span></div>
    <div class="kv"><b>RX Overflows</b><span id="fOvr">-</span></div>
  </div>
</div>

<div class="card">
  <h2>Live Telemetry</h2>
  <div class="grid">
    <div class="kv"><b>250k Firefly RX</b><span id="t250">-</span></div>
    <div class="kv"><b>500k Heater RX / TX</b><span id="t500">-</span></div>
    <div class="kv"><b>Firefly Command</b><span id="tFf">-</span></div>
    <div class="kv"><b>Ambient Temp</b><span id="tRoom">-</span></div>
    <div class="kv"><b>Heater Core</b><span id="tHeat">-</span></div>
    <div class="kv"><b>30s Settle / Cool</b><span id="tRules">-</span></div>
  </div>
</div>

<div class="card">
  <h2>Commissioning Step</h2>
  <p id="stepTitle" style="font-size:16px;color:#9ca3af">Step 1: Passive Listen (Zero TX)</p>
  <p id="stepDesc" style="font-size:14px;color:#d1d5db;margin:6px 0 12px">Listening passively on 250k MCP2515 Firefly and 500k TWAI. No frame will be sent until you click GO LIVE.</p>
</div>

<div class="card">
  <h2>Recent 250k Firefly Frames (MCP2515 Listen-Only)</h2>
  <pre id="recent250">Waiting for frames...</pre>
</div>

<div class="card">
  <h2>Recent TX / RX Frames (500k TWAI)</h2>
  <pre id="txFrames">No frames sent yet...</pre>
</div>

<div class="mock" style="margin-top:24px;color:#6b7280;font-size:12px">Preview mode — click between pages to simulate navigation. Flash the sketch and open http://192.168.4.1/ for live data.</div>

<script>
function el(id){return document.getElementById(id);}
async function act(cmd){
  const isOff = cmd.includes('test_off');
  document.querySelectorAll('button:not([onclick*="test_off"])').forEach(b=>{b.classList.add('sent');b.disabled=true});
  try {
    const res = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await res.text();
  } finally {
    document.querySelectorAll('button.sent').forEach(b=>{b.classList.remove('sent');b.disabled=false});
    refresh();
  }
}
async function refresh(){
  try{
    const r = await fetch('/api/status');
    const s = await r.json();
    const p = s.phase;
    const isLive = (p === 6);

    el('phaseBadge').textContent = isLive ? 'LIVE BRIDGE' : ('TEST STEP ' + p);
    el('phaseBadge').className = 'badge ' + (isLive ? 'live' : 'warn');

    el('txBadge').textContent = s.liveMode === 'true' ? 'LIVE BRIDGE' : 'IDLE';
    el('txBadge').className = 'badge ' + (s.liveMode === 'true' ? 'live' : 'bad');

    el('b250Badge').textContent = '250k RX: ' + s.rx250;
    el('b250Badge').className = 'badge ' + (s.rx250 > 0 ? 'ok' : 'bad');

    el('b500Badge').textContent = '500k RX: ' + (s.rx500||0);
    el('b500Badge').className = 'badge bad';

    const topBtn = el('btnGoLiveTop');
    topBtn.style.display = 'inline-block';
    if(isLive){
      topBtn.textContent = 'STOP LIVE BRIDGE';
      topBtn.className = 'btn-red';
      topBtn.onclick = function(){ act('pause'); };
    } else {
      topBtn.textContent = 'GO LIVE (Skip Tests)';
      topBtn.className = 'btn-live';
      topBtn.onclick = function(){ act('golive'); };
    }
    el('msgLine').textContent = s.msg;

    el('hPhase').textContent = s.corePhase;
    el('hPhase').className = 'badge ' + (s.corePhase === 'Running' ? 'ok' : (s.corePhase === 'Idle' ? 'bad' : 'warn'));
    el('hMode').textContent = s.heaterMode;
    el('hMode').className = 'badge ' + (s.heaterMode === 'OFF' ? 'bad' : (s.heaterMode === 'HEAT' ? 'ok' : 'warn'));
    el('hSpF').textContent = s.heaterSpF;
    el('hState').textContent = '0x' + s.stateHex;
    el('hFault').textContent = '0x' + s.faultHex;
    el('hCool').textContent = s.cool === 'true' ? 'YES' : 'NO';
    el('hCool').className = 'badge ' + (s.cool === 'true' ? 'bad' : 'ok');
    el('hCoolSim').textContent = s.coolSim === 'true' ? 'YES' : 'NO';
    el('hSettle').textContent = s.settleRemS;
    el('h500RxTx').textContent = s.rx500 + ' / ' + s.tx500;
    el('hTxFailed').textContent = s.txFailed;
    el('hLast500').textContent = s.last500 ? '0x' + s.last500 : '-';
    el('hTwai').textContent = s.twaiMiss + ' / ' + s.twaiErr;

    el('fMode').textContent = s.ffMode;
    el('fMode').className = 'badge ' + (s.ffMode === 'OFF' ? 'bad' : (s.ffMode === 'HEAT' ? 'ok' : 'warn'));
    el('fSpF').textContent = s.ffSpF;
    el('fRoom').textContent = s.roomFresh === 'true' ? s.roomF : 'STALE';
    el('fRoom').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : 'bad');
    el('fRoomFresh').textContent = s.roomFresh === 'true' ? 'FRESH' : 'STALE';
    el('fRoomFresh').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : 'bad');
    el('fLastMode').textContent = s.lastModeMs ? Math.floor((Date.now() - s.lastModeMs) / 1000) + 's ago' : 'never';
    el('fLastSp').textContent = s.lastSetpointMs ? Math.floor((Date.now() - s.lastSetpointMs) / 1000) + 's ago' : 'never';
    el('fLastRoom').textContent = s.lastRoomMs ? Math.floor((Date.now() - s.lastRoomMs) / 1000) + 's ago' : 'never';
    el('fLast250Rx').textContent = s.last250RxMs ? Math.floor((Date.now() - s.last250RxMs) / 1000) + 's ago' : 'never';
    el('fRx250').textContent = s.rx250;
    el('fOvr').textContent = s.rxOverflows;

    el('t250').textContent = s.rx250 + ' (miss=' + s.twaiMiss + ' err=' + s.twaiErr + ' ovf=' + s.rxOverflows + ')';
    el('t500').textContent = (s.rx500||0) + ' / ' + (s.tx500||0) + (s.last500 ? ' (0x'+s.last500+')' : '');
    el('tFf').textContent = s.ffMode + ' @ ' + s.ffSpF + ' F';
    el('tRoom').textContent = (s.roomFresh === 'true' ? 'FRESH ' : 'STALE ') + s.roomF + ' F';
    el('tHeat').textContent = s.corePhase + '/' + s.heaterMode + ' @ ' + s.heaterSpF + 'F' +
      ' | St=0x' + s.stateHex + ' Flt=0x' + s.faultHex;
    el('tRules').textContent = 'Settle ' + s.settleRemS + 's | Cool=' + (s.cool === 'true' ? 'ON' : 'OFF') +
      ' | Err=' + s.errTotal + (s.errRep > 1 ? ' (x' + s.errRep + ')' : '');

    const STEPS = [
      {t:"Step 1: Passive Listen (Zero TX)", d:"Listening passively on 250k MCP2515 Firefly and 500k TWAI heater."},
      {t:"Step 2: Wake Verify", d:"Manual probe step."},
      {t:"Step 3: Verify 250k Firefly Decoding", d:"Tap Furnace, Setpoint +/-, Cool, Heat Pump on Firefly and verify decoded values above."},
      {t:"Step 4: Test Safe 500k OFF Command", d:"Send a benign OFF command to the 500k heater and confirm TX/RX increments."},
      {t:"Step 5: Verify 30s Setpoint Settle & Cooling Override", d:"Adjust Firefly setpoint to watch the 30s settle countdown; toggle Simulated Cooling."},
      {t:"Step 6: Optional Live Heat / Off Check", d:"Optionally send a live HEAT command (requires fresh ambient temp and Cooling=OFF)."},
      {t:"Step 7: LIVE BRIDGE ACTIVE", d:"Automatic bridging is active with all safety rules."}
    ];
    const info = STEPS[p] || STEPS[0];
    el('stepTitle').textContent = info.t;
    el('stepDesc').textContent = info.d;

    el('recent250').textContent = s.frames && s.frames.length ? s.frames.join('\n') : 'No 250k frames yet...';
    const txLines = s.txFrames && s.txFrames.length ? s.txFrames : [];
    const rxLines = s.rxFrames && s.rxFrames.length ? s.rxFrames : [];
    const allLines = [...txLines, ...rxLines];
    let html = '';
    if (allLines.length === 0) {
      html = 'No frames yet...';
    } else {
      if (s.txFailed > 0) {
        html += '<span style="color:#fecaca">FAILED TX: ' + s.txFailed + '</span>\n';
      }
      allLines.forEach(function(line){
        if (line.startsWith('TX')) {
          html += '<span style="color:#a7f3d0">' + line + '</span>\n';
        } else if (line.startsWith('RX')) {
          html += '<span style="color:#93c5fd">' + line + '</span>\n';
        } else {
          html += line + '\n';
        }
      });
    }
    el('txFrames').innerHTML = html;
  } catch(e){}
}
setInterval(refresh, 5000);
refresh();
</script>
</body>
</html>
)rawliteral";

const char TEST_250K_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>250k Firefly CAN Test — Firefly -> Espar Bridge</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:16px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;margin-bottom:16px}
  .badge{display:inline-block;padding:4px 9px;border-radius:999px;font-size:12px;font-weight:700}
  .ok{background:#065f46;color:#a7f3d0}.warn{background:#92400e;color:#fde68a}.live{background:#1d4ed8;color:#dbeafe}.bad{background:#7f1d1d;color:#fecaca}
  button{border:0;border-radius:10px;padding:24px 36px;font-weight:900;cursor:pointer;font-size:19px;min-height:64px;min-width:140px;display:block;width:100%;margin:10px 0}
  button:active{transform:scale(0.97)}
  .btn-sec{background:#4f46e5;color:#fff}.btn-live{background:#16a34a;color:#fff}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:12px 0}
  .kv{background:#111827;padding:10px 12px;border-radius:8px;font-size:13px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase}
  pre{background:#111827;padding:10px;border-radius:8px;overflow:auto;font-size:12px;margin:8px 0 0}
  h2{margin:0 0 8px;font-size:17px}
  h3{margin:0 0 8px;font-size:15px;color:#9ca3af}
  p{font-size:13px;color:#d1d5db;margin:8px 0}
  .nav-row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:12px}
  .result{padding:8px 12px;border-radius:8px;margin:10px 0;font-size:13px}
  .result.ok{background:#065f46;color:#a7f3d0}
  .result.bad{background:#7f1d1d;color:#fecaca}
  .result.none{background:#374151;color:#9ca3af}
  .result.warn{background:#92400e;color:#fde68a}
  .live-toggle{background:#1f2937;border:1px solid #374151;border-radius:8px;padding:12px;margin-bottom:16px;display:flex;gap:8px;align-items:center;justify-content:space-between}
</style>
</head>
<body>

<div class="card">
  <h2 style="margin-top:0">250k Firefly CAN Test</h2>
  <p>Listen-only page showing the status of primary Firefly frames decoded from the 250k MCP2515 bus. No TX possible on 250k bus.</p>
</div>

<div class="nav-row">
  <button class="btn-sec" onclick="location.href='/'">Home</button>
  <button class="btn-sec" onclick="history.back()">Back</button>
</div>

<div class="live-toggle" id="liveToggle250k">
  <span><strong id="liveLabel250k">IDLE</strong> — Bridge TX</span>
  <button id="liveBtn250k" class="btn-live" onclick="act('golive')">GO LIVE</button>
</div>

<div class="card">
  <h3>MCP2515 (250k) Self-Test</h3>
  <p id="mcpTestDesc">Stub build: MCP2515 hardware is disabled; the test is not run.</p>
  <button id="mcpTestBtn" class="btn-sec" onclick="runMcpTest()">Run MCP Test (15s)</button>
  <div id="mcpTestResult" class="result none">No test run yet.</div>
  <p style="font-size:13px">Comms: <span id="mcpTestComms">-</span> | CANSTAT=<span id="mcpTestCanStat">-</span> | EFLG=<span id="mcpTestEflg">-</span></p>
  <pre id="mcpTestLog">No test log yet.</pre>
</div>

<div class="card">
  <h3>Primary Firefly Frame Status (250k MCP2515 Listen-Only)</h3>
  <div class="grid">
    <div class="kv"><b>Heater Mode</b><span id="ffMode250k">-</span></div>
    <div class="kv"><b>Mode Last Updated</b><span id="lastModeMs250k">never</span></div>
    <div class="kv"><b>Setpoint</b><span id="ffSpF250k">-</span> °F</div>
    <div class="kv"><b>Setpoint Last Updated</b><span id="lastSetpointMs250k">never</span></div>
    <div class="kv"><b>Ambient Temp</b><span id="roomF250k">-</span> °F</div>
    <div class="kv"><b>Ambient Last Updated</b><span id="lastRoomMs250k">never</span></div>
    <div class="kv"><b>Last 250k Frame</b><span id="last250RxMs250k">never</span></div>
    <div class="kv"><b>250k RX Count</b><span id="rx250250k">0</span></div>
    <div class="kv"><b>RX Overflows</b><span id="ovf250k">0</span></div>
  </div>
  <p style="font-size:12px;color:#9ca3af">Mode values: OFF=heater off, COOL=cooling active (forces heater OFF), HEAT=heater heating, AUTO/FAN_ONLY/AUX_HEAT=heater OFF</p>
</div>

<div class="card">
  <h3>Recent 250k Firefly Frames (MCP2515 Listen-Only)</h3>
  <pre id="recent250250k">Waiting for frames...</pre>
</div>

<div class="mock" style="margin-top:24px;color:#6b7280;font-size:12px">Preview mode — click between pages to simulate navigation. Flash the sketch and open http://192.168.4.1/ for live data.</div>

<script>
async function act(cmd){
  const isOff = cmd.includes('test_off');
  document.querySelectorAll('button:not([onclick*="test_off"])').forEach(b=>{b.classList.add('sent');b.disabled=true});
  try {
    const res = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await res.text();
  } finally {
    document.querySelectorAll('button.sent').forEach(b=>{b.classList.remove('sent');b.disabled=false});
    refresh();
  }
}
function el(id){return document.getElementById(id);}
function fmtMs(ms){
  if(!ms || ms === 0) return 'never';
  const s = Math.floor((Date.now() - ms) / 1000);
  if(s < 60) return s + 's ago';
  if(s < 3600) return Math.floor(s/60) + 'm ago';
  return Math.floor(s/3600) + 'h ago';
}
async function runMcpTest(){
  const btn = document.getElementById('mcpTestBtn');
  const res = document.getElementById('mcpTestResult');
  btn.disabled = true;
  res.className = 'result none';
  res.textContent = 'MCP2515 hardware disabled in stub build; test not run.';
  document.getElementById('mcpTestLog').textContent = '';
  await fetch('/api/action?cmd=mcp_test', {method:'POST'});
  const poll = setInterval(async () => {
    try{
      const r = await fetch('/api/status');
      const s = await r.json();
      document.getElementById('mcpTestComms').textContent = s.mcpTestComms || '-';
      document.getElementById('mcpTestCanStat').textContent = '0x' + (s.mcpTestCanStat||0).toString(16).toUpperCase().padStart(2,'0');
      document.getElementById('mcpTestEflg').textContent = '0x' + (s.mcpTestEflg||0).toString(16).toUpperCase().padStart(2,'0');
      if(s.mcpTestActive === 'true'){
        res.className = 'result warn';
        res.textContent = 'Testing... attempt ' + s.mcpTestAttempts + ', fail streak ' + s.mcpTestFailStreak + ', recovery ' + s.mcpTestRecovery;
        document.getElementById('mcpTestLog').textContent = s.mcpTestMsg || '';
      } else {
        clearInterval(poll);
        btn.disabled = false;
        const ok = s.mcpTestOk === 'true';
        res.className = 'result ' + (ok ? 'ok' : 'bad');
        res.textContent = (ok ? 'PASS' : 'FAIL') + ' — ' + (s.mcpTestMsg || '');
        document.getElementById('mcpTestLog').textContent = s.mcpTestMsg || '';
      }
    } catch(e){}
  }, 500);
}
async function refresh(){
  try{
    const r = await fetch('/api/status');
    const s = await r.json();
    const liveMode = s.liveMode === 'true';

    const liveBtn = el('liveBtn250k');
    const liveLabel = el('liveLabel250k');
    if(liveMode){
      liveLabel.textContent = 'LIVE BRIDGE';
      liveLabel.className = 'badge live';
      liveBtn.textContent = 'STOP LIVE BRIDGE';
      liveBtn.className = 'btn-red';
      liveBtn.onclick = function(){ act('pause'); };
    } else {
      liveLabel.textContent = 'IDLE';
      liveLabel.className = 'badge bad';
      liveBtn.textContent = 'GO LIVE';
      liveBtn.className = 'btn-live';
      liveBtn.onclick = function(){ act('golive'); };
    }

    el('ffMode250k').textContent = s.ffMode;
    el('ffMode250k').className = 'badge ' + (s.ffMode === 'OFF' ? 'bad' : (s.ffMode === 'HEAT' ? 'ok' : 'warn'));
    el('lastModeMs250k').textContent = fmtMs(s.lastModeMs);
    el('ffSpF250k').textContent = s.ffSpF;
    el('lastSetpointMs250k').textContent = fmtMs(s.lastSetpointMs);
    el('roomF250k').textContent = s.roomFresh === 'true' ? s.roomF : 'STALE';
    el('roomF250k').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : 'bad');
    el('lastRoomMs250k').textContent = fmtMs(s.lastRoomMs);
    el('last250RxMs250k').textContent = fmtMs(s.last250RxMs);
    el('rx250250k').textContent = s.rx250;
    el('ovf250k').textContent = s.rxOverflows;
    el('mcpTestComms').textContent = s.mcpTestComms || '-';
    el('mcpTestCanStat').textContent = '0x' + (s.mcpTestCanStat||0).toString(16).toUpperCase().padStart(2,'0');
    el('mcpTestEflg').textContent = '0x' + (s.mcpTestEflg||0).toString(16).toUpperCase().padStart(2,'0');

    el('recent250250k').textContent = s.frames && s.frames.length ? s.frames.join('\n') : 'No 250k frames yet...';
  } catch(e){}
}
setInterval(refresh, 5000);
refresh();
</script>
</body>
</html>
)rawliteral";

const char TEST_500K_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>500k Heater CAN Test — Firefly -> Espar Bridge</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:16px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;margin-bottom:16px}
  .badge{display:inline-block;padding:4px 9px;border-radius:999px;font-size:12px;font-weight:700}
  .ok{background:#065f46;color:#a7f3d0}.warn{background:#92400e;color:#fde68a}.live{background:#1d4ed8;color:#dbeafe}.bad{background:#7f1d1d;color:#fecaca}
  button{border:0;border-radius:10px;padding:24px 36px;font-weight:900;cursor:pointer;font-size:19px;min-height:64px;min-width:140px;display:block;width:100%;margin:10px 0}
  button:active{transform:scale(0.97)}
  button.sent{background:#6b7280!important;color:#e5e7eb!important;opacity:1;pointer-events:none}
  button.sent:after{content:" ▪"}
  button:disabled{opacity:.4;cursor:not-allowed}
  .btn-pri{background:#2563eb;color:#fff}.btn-sec{background:#4f46e5;color:#fff}
  .btn-warn{background:#d97706;color:#fff}.btn-red{background:#dc2626;color:#fff}
  .btn-live{background:#16a34a;color:#fff}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:12px 0}
  .kv{background:#111827;padding:10px 12px;border-radius:8px;font-size:13px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase}
  pre{background:#111827;padding:10px;border-radius:8px;overflow:auto;font-size:12px;margin:8px 0 0}
  h2{margin:0 0 8px;font-size:17px}
  h3{margin:0 0 8px;font-size:15px;color:#9ca3af}
  p{font-size:13px;color:#d1d5db;margin:8px 0}
  .nav-row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:12px}
  .result{padding:8px 12px;border-radius:8px;margin:10px 0;font-size:13px}
  .result.ok{background:#065f46;color:#a7f3d0}
  .result.bad{background:#7f1d1d;color:#fecaca}
  .result.none{background:#374151;color:#9ca3af}
  .live-toggle{background:#1f2937;border:1px solid #374151;border-radius:8px;padding:12px;margin-bottom:16px;display:flex;gap:8px;align-items:center;justify-content:space-between}
</style>
</head>
<body>

<div class="card">
  <h2 style="margin-top:0">500k Heater CAN Test</h2>
  <p>Test buttons send a single frame on the 500k TWAI heater bus. Disabled when LIVE BRIDGE is active.</p>
</div>

<div class="nav-row">
  <button class="btn-sec" onclick="location.href='/'">Home</button>
  <button class="btn-sec" onclick="history.back()">Back</button>
</div>

<div class="live-toggle" id="liveToggle500k">
  <span><strong id="liveLabel500k">IDLE</strong> — Bridge TX</span>
  <button id="liveBtn500k" class="btn-live" onclick="act('golive')">GO LIVE</button>
</div>

<div class="card">
  <h3>Last Test Result</h3>
  <div id="testResult500k" class="result none">No test run yet.</div>
</div>

<div class="card">
  <h3>Test Buttons (500k CAN)</h3>
  <p id="testButtonsDesc500k" style="font-size:13px;color:#d1d5db;margin:6px 0 12px">Bridge is IDLE. Test buttons are enabled.</p>
  <div id="testControls500k" style="display:flex;flex-wrap:wrap;gap:12px">
    <button class="btn-warn" onclick="act('test_off')">Test OFF — Cancels All Tests</button>
    <div style="display:flex;gap:8px;align-items:center">
      <input type="number" id="heatSetpointF" min="45" max="99" value="80" style="width:70px">
      <button class="btn-red" onclick="act('test_heat ' + el('heatSetpointF').value)">Test Live HEAT (500k TWAI) @ <span id="heatSpVal">80</span>°F</button>
    </div>
    <button class="btn-sec" onclick="act('wake500')">Send 1x Safe OFF Probe (500k TWAI)</button>
    <button class="btn-sec" onclick="act('temp-only-bridge')">Temp-Only Bridge (250k ambient -> 500k)</button>
  </div>
</div>

<div class="card">
  <h3>Sent Test / Control Frames (500k TWAI)</h3>
  <pre id="txFrames500k">No frames sent yet...</pre>
</div>

<script>
async function act(cmd){
  const isOff = cmd.includes('test_off');
  document.querySelectorAll('button:not([onclick*="test_off"])').forEach(b=>{b.classList.add('sent');b.disabled=true});
  try {
    const res = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await res.text();
  } finally {
    document.querySelectorAll('button.sent').forEach(b=>{b.classList.remove('sent');b.disabled=false});
    refresh();
  }
}
function el(id){return document.getElementById(id);}
el('heatSetpointF').addEventListener('input', function(){
  el('heatSpVal').textContent = this.value;
});
async function refresh(){
  try{
    const r = await fetch('/api/status');
    const s = await r.json();
    const liveMode = s.liveMode === 'true';
    const heatRunning = s.heatTestRunning === 'true';

    const liveBtn = el('liveBtn500k');
    const liveLabel = el('liveLabel500k');
    if(liveMode){
      liveLabel.textContent = 'LIVE BRIDGE';
      liveLabel.className = 'badge live';
      liveBtn.textContent = 'STOP LIVE BRIDGE';
      liveBtn.className = 'btn-red';
      liveBtn.onclick = function(){ act('pause'); };
    } else {
      liveLabel.textContent = 'IDLE';
      liveLabel.className = 'badge bad';
      liveBtn.textContent = 'GO LIVE';
      liveBtn.className = 'btn-live';
      liveBtn.onclick = function(){ act('golive'); };
    }

    const resDiv = el('testResult500k');
    if(s.lastTestMs > 0){
      const ok = s.lastTestOk === 'true';
      resDiv.className = 'result ' + (ok ? 'ok' : 'bad');
      resDiv.textContent = s.lastTestCmd + ' — ' + (ok ? 'OK (frame queued)' : 'FAILED (blocked or not accepted)');
    } else {
      resDiv.className = 'result none';
      resDiv.textContent = 'No test run yet.';
    }

    const disabled = liveMode ? 'disabled' : '';
    const disabledTip = liveMode ? ' (bridge is live — tests disabled)' : '';
    el('testButtonsDesc500k').textContent = liveMode
      ? 'LIVE BRIDGE is active. Test buttons are disabled.'
      : 'Bridge is IDLE. Test buttons are enabled.';

    const btns = document.querySelectorAll('#testControls500k button');
    btns.forEach(b => { 
      const isOff = b.getAttribute('onclick') && b.getAttribute('onclick').includes('test_off');
      if (liveMode) {
        b.disabled = true;
        b.title = disabledTip.trim();
      } else if (heatRunning && !isOff) {
        b.disabled = true;
        b.title = 'Heat test running — press Test OFF to stop';
      } else {
        b.disabled = false;
        b.title = '';
      }
    });

    el('txFrames500k').textContent = s.txFrames && s.txFrames.length ? s.txFrames.join('\n') : 'No frames sent yet...';
  } catch(e){}
}
setInterval(refresh, 5000);
refresh();
</script>
</body>
</html>
)rawliteral";

const char SETTINGS_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Bridge Settings — Firefly -> Espar</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:12px;max-width:560px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;margin-bottom:12px}
  label{font-size:12px;color:#9ca3af;display:block;margin-bottom:4px;text-transform:uppercase}
input{background:#111827;border:1px solid #374151;color:#f3f4f6;padding:8px 10px;border-radius:6px;width:100%;box-sizing:border-box}
button{border:0;border-radius:10px;padding:24px 36px;font-weight:900;cursor:pointer;font-size:19px;min-height:64px;min-width:140px}
button:active{transform:scale(0.97)}
.btn-pri{background:#2563eb;color:#fff}.btn-sec{background:#4f46e5;color:#fff}
.btn-red{background:#dc2626;color:#fff}
p{font-size:13px;color:#9ca3af;margin:8px 0}
.warn{color:#fde68a}
a{color:#93c5fd;text-decoration:none}
a:hover{text-decoration:underline}
</style>
</head>
<body>
<div class="nav-row">
  <button class="btn-sec" onclick="location.href='/'">Home</button>
  <button class="btn-sec" onclick="history.back()">Back</button>
</div>
<div class="card">
  <h2 style="margin-top:0">Access Point Settings</h2>
  <form id="settingsForm">
    <label>AP Name (SSID)</label>
    <input id="ssid" name="ssid" maxlength="32" required>
    <label>AP Password (leave blank to keep current)</label>
    <input id="pass" name="pass" type="password" maxlength="63">
    <p class="warn">Changing the AP will disconnect this page. Reconnect to the new network and reopen the bridge URL after saving.</p>
    <div style="display:flex;gap:8px;margin-top:12px">
      <button class="btn-pri" type="submit">Save & Apply</button>
      <button type="button" class="btn-sec" onclick="location.href='/'">Cancel</button>
      <button type="button" class="btn-red" style="margin-left:auto" onclick="if(confirm('Reset AP settings to defaults?')){fetch('/settings/reset',{method:'POST'}).then(()=>location.reload())}">Reset to Defaults</button>
    </div>
  </form>
  <div class="card">
  <h2 style="margin-top:0">Serial Debug</h2>
  <p style="font-size:13px;color:#d1d5db;margin:8px 0">Serial debug mode lets you run all bridge commands from the serial console (COM19, 115200) without using the web pages.</p>
  <div id="debugStatus" style="margin:8px 0;padding:8px 12px;border-radius:8px;background:#111827;border:1px solid #374151"></div>
  <div style="display:flex;gap:8px;margin-top:12px">
    <button id="debugBtn" class="btn-sec" onclick="toggleDebug()">Loading...</button>
    <button type="button" class="btn-sec" onclick="location.href='/debug'">Open Debug Page</button>
  </div>
  </div>
  <p id="msg" style="margin-top:10px"></p>
</div>
<script>
async function load(){
  const r = await fetch('/api/settings');
  const j = await r.json();
  document.getElementById('ssid').value = j.ssid || '';
  document.getElementById('msg').textContent = j.msg || '';
  const dr = await fetch('/api/debug');
  const dj = await dr.json();
  updateDebugUI(dj.debug === 'true');
}
async function toggleDebug(){
  const r = await fetch('/api/debug',{method:'POST'});
  const dj = await r.json();
  updateDebugUI(dj.debug === 'true');
}
function updateDebugUI(on){
  const btn = document.getElementById('debugBtn');
  const status = document.getElementById('debugStatus');
  if(on){
    btn.textContent = 'DEBUG: ON — Turn Off';
    btn.className = 'btn-sec';
    status.innerHTML = '<strong>Serial debug: ON</strong> — serial commands are active. Use DEBUG OFF to disable.';
    status.style.color = '#a7f3d0';
  } else {
    btn.textContent = 'DEBUG: OFF — Turn On';
    btn.className = 'btn-sec';
    status.innerHTML = '<strong>Serial debug: OFF</strong> — serial commands are disabled. Use DEBUG ON to enable.';
    status.style.color = '#fecaca';
  }
}
document.getElementById('settingsForm').addEventListener('submit', async (e)=>{
  e.preventDefault();
  const ssid = document.getElementById('ssid').value;
  const pass = document.getElementById('pass').value;
  const form = new FormData();
  form.append('ssid', ssid);
  form.append('pass', pass);
  const r = await fetch('/settings/save', {method:'POST', body:form});
  const t = await r.text();
  const msg = document.getElementById('msg');
  if(r.ok){ msg.style.color='#a7f3d0'; msg.textContent = 'Saved. Reconnect to AP "' + ssid + '" and reload.'; setTimeout(()=>location.href='/', 1500); }
  else { msg.style.color='#fecaca'; msg.textContent = 'Save failed: ' + t; }
});
load();
</script>
</body>
</html>
)rawliteral";

const char DEBUG_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Serial Debug — Firefly Bridge</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:16px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;margin-bottom:16px}
  .badge{display:inline-block;padding:4px 9px;border-radius:999px;font-size:12px;font-weight:700}
  .ok{background:#065f46;color:#a7f3d0}.warn{background:#92400e;color:#fde68a}.live{background:#1d4ed8;color:#dbeafe}.bad{background:#7f1d1d;color:#fecaca}
  button{border:0;border-radius:10px;padding:12px 20px;font-weight:700;cursor:pointer;font-size:15px;min-height:44px;min-width:120px;display:block;width:100%;margin:8px 0}
  button:active{transform:scale(0.97)}
  button:disabled{opacity:.4;cursor:not-allowed}
  .btn-pri{background:#2563eb;color:#fff}.btn-sec{background:#4f46e5;color:#fff}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:12px 0}
  .kv{background:#111827;padding:10px 12px;border-radius:8px;font-size:13px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase}
  pre{background:#111827;padding:10px;border-radius:8px;overflow:auto;font-size:12px;margin:8px 0 0}
  h2{margin:0 0 8px;font-size:17px}
  h3{margin:0 0 8px;font-size:15px;color:#9ca3af}
  p{font-size:13px;color:#d1d5db;margin:8px 0}
  .nav-row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:12px}
  .mono{font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:12px}
  input{background:#111827;border:1px solid #374151;border-radius:6px;color:#f3f4f6;padding:8px 10px;width:100%;box-sizing:border-box}
  label{font-size:12px;color:#9ca3af;display:block;margin-bottom:4px}
</style>
</head>
<body>
<div class="card">
  <h2 style="margin-top:0">Serial Debug (hidden orphan page)</h2>
  <p>Debug mode is currently <strong id="dbgState">loading...</strong>. Serial commands are accepted when debug mode is ON.</p>
  <div class="nav-row">
    <button class="btn-sec" onclick="toggleDbg('on')">DEBUG ON</button>
    <button class="btn-sec" onclick="toggleDbg('off')">DEBUG OFF</button>
  </div>
  <div class="card">
    <h3>Send Serial Command</h3>
    <label for="dbgCmd">Command (e.g. STATUS, FRAMES 250K, GO LIVE, PAUSE, HELLO, HEAT, OFF)</label>
    <input type="text" id="dbgCmd" placeholder="TYPE COMMAND HERE">
    <button class="btn-pri" onclick="sendDbg()">Send</button>
  </div>
  <div class="card">
    <h3>Serial Output</h3>
    <pre id="dbgOut">Waiting for commands...</pre>
  </div>
</div>
<div class="nav-row">
  <button class="btn-sec" onclick="location.href='/'">Home</button>
</div>
<script>
function el(id){return document.getElementById(id);}
async function toggleDbg(state){
  el('dbgState').textContent = state.toUpperCase();
  el('dbgOut').textContent = 'DEBUG ' + state.toUpperCase() + ' — serial commands ' + (state==='on'?'accepted':'blocked') + '.';
}
async function sendDbg(){
  const cmd = el('dbgCmd').value.trim();
  if(!cmd) return;
  el('dbgOut').textContent = '> ' + cmd + '\n(send via Serial Monitor — this page is a UI placeholder)';
  el('dbgCmd').value = '';
}
async function refresh(){
  try{
    const r = await fetch('/api/status');
    const s = await r.json();
    el('dbgState').textContent = s.debugMode === 'true' ? 'ON' : 'OFF';
  }catch(e){}
}
setInterval(refresh, 5000);
refresh();
</script>
</body>
</html>
)rawliteral";

const char BARE_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html><html><head><meta charset="utf-8"><title>Bare</title></head>
<body style="font-family:sans-serif;background:#111;color:#eee;padding:20px">
<h2>Bare page (no polling)</h2>
<p>This page makes no background requests. Refresh it to test whether the AP drops without JS polling.</p>
<p><a href="/" style="color:#9cf">Home</a></p>
</body></html>
)rawliteral";

// ============================================================================
// setup & loop
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(1000);
  boot_ms = millis();
  Serial.println("Kilo-Bridge starting...");
  Serial.printf("[DBG: reset reason=%d]\n", esp_reset_reason());

  loadApSettings();
  loadLiveState();

  // --- Hardware disabled: MCP2515/TWAI stubs (no SPI, no TWAI init) ---
  Serial.println("[STUB] MCP2515 (250k Firefly) disabled; no SPI probe.");
  Serial.println("[STUB] TWAI (500k heater) disabled; no TWAI init.");
  g_fireflyTwaiReady = false;
  mcpProbeComms();
  Serial.println("[STUB] Serial test commands are accepted; no CAN TX occurs.");

  if (g_liveMode) startLiveRun(true);

  WiFi.mode(WIFI_AP);
  applyApSettings();

  server.on("/", HTTP_GET, handleRoot);
  server.on("/bare", HTTP_GET, handleBare);
  server.on("/debug", HTTP_GET, handleDebug);
  server.on("/bridge", HTTP_GET, handleBridge);
  server.on("/test-250k", HTTP_GET, handleTest250k);
  server.on("/test-500k", HTTP_GET, handleTest500k);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/settings", HTTP_GET, handleSettings);
  server.on("/api/debug", HTTP_GET, handleApiDebug);
  server.on("/api/debug", HTTP_POST, handleApiDebug);
  server.on("/settings", HTTP_GET, handleSettingsPage);
  server.on("/settings/save", HTTP_POST, handleSettingsSave);
  server.on("/settings/reset", HTTP_POST, handleSettingsReset);
  server.on("/api/action", HTTP_POST, handleAction);
  server.onNotFound([]() {
    g_httpReqCount++;
    Serial.printf("[DBG: 404 %s %s]\n", server.method() == HTTP_GET ? "GET" : "POST", server.uri().c_str());
    server.send(404, "text/plain", "Not found");
  });
  server.begin();
  Serial.println("[DBG: setup-server-begin done]");

  Serial.printf("Kilo-Bridge ready at http://%s/ (SSID: %s)\n",
                WiFi.softAPIP().toString().c_str(), g_ap_ssid);
}

void loop() {
  Serial.println("[DBG: loop top]");
  const uint32_t now = millis();

  // Serve WiFi/HTTP FIRST so the WiFi task is never starved by CAN/TWAI work.
  // No Serial.flush()/delay() here: those block the loop and hurt WiFi.
  server.handleClient();
  yield();

  // Hardware disabled: MCP2515/TWAI stubs. The MCP test still completes immediately.
  serviceMcpTest(now);

  static String serialLine;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialLine.length() > 0) {
        processBridgeCmd(serialLine.c_str(), "serial");
        serialLine = "";
      }
    } else {
      serialLine += c;
    }
  }

  logPeriodicStatus(now);

  if ((now - g_lastWifiLogMs) >= 5000) {
    g_lastWifiLogMs = now;
    Serial.printf("[DBG: wifi mode=%d apIP=%s stations=%u heap=%lu http=%lu]\n",
                  WiFi.getMode(), WiFi.softAPIP().toString().c_str(),
                  WiFi.softAPgetStationNum(),
                  static_cast<unsigned long>(ESP.getFreeHeap()),
                  static_cast<unsigned long>(g_httpReqCount));
  }

  // WiFi auto-recovery: if AP mode is lost, restart it
  if (WiFi.getMode() != WIFI_AP || WiFi.softAPIP() == IPAddress(0, 0, 0, 0)) {
    if (g_wifiLastOkMs == 0) {
      g_wifiLastOkMs = now;
    } else if (now - g_wifiLastOkMs >= 5000) {
      Serial.println("[WIFI] AP lost — restarting WiFi AP and server");
      WiFi.mode(WIFI_AP);
      applyApSettings();
      server.begin();
      g_wifiLastOkMs = 0;
    }
  } else {
    g_wifiLastOkMs = 0;
  }

  delay(1);
}
