// === BUFFY-BRIDGE 32E — NEW BOARD PROJECT (2026-12-29) ===
// Copy of Buffy-bridgeV2 for the ESP32-DevKit-32E V2.0 board (ESP32-WROOM-32E,
// dual-core 240 MHz, 30-pin header, CH340G USB-UART, no PSRAM).
// New pin map and wiring: WIRING_ESP32_32E.md.
// The S3 wiring and old pin map do not fit this board: GPIO 6, 7 and 10 are not
// on the 30-pin header, and GPIO 1 is the UART0 TX/flash pin.
// Firmware logic is unchanged from Buffy-bridgeV2 (2026-12-26).
// === BUFFY EDIT MARKER v6: MCP2515 NORMAL-mode filters (listen-only bypasses filters) + real RV-C DGN decode + Firefly bridge ===
#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <driver/twai.h>
#include <esp_system.h>
#include <mcp2515.h>
#include <OneWire.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

// Forward declarations for PROGMEM HTML pages (defined near end of file)
extern const char HOME_HTML[] PROGMEM;
extern const char BRIDGE_HTML[] PROGMEM;
extern const char DEBUG_HTML[] PROGMEM;
extern const char TEST_250K_HTML[] PROGMEM;
extern const char MCP_SAFETY_HTML[] PROGMEM;
extern const char TEST_500K_HTML[] PROGMEM;
extern const char SETTINGS_HTML[] PROGMEM;

// ============================================================================
// Kilo-Bridge — ESP32-DevKit-32E + MCP2515 (250k Firefly RX; one heat OFF frame on LIVE heater failure) + TWAI (500k heater)
// Per WIRING_ESP32_32E.md:
//   MCP2515 (SPI, CS=23) -> 250k Firefly bus, receives extended frames; sends panel-style heat OFF after LIVE heater failure (Rule 21)
//   TWAI  (internal, TX=26 RX=25) -> 500k heater bus, normal mode, TX+RX standard frames
// Transceiver: SN65HVD230 on TWAI GPIO 26/25 (direct 3.3V, no shifter) for 500k heater.
//   Wiring confirmed by listen test 2026-12-30: GPIO 26 (TWAI TX) -> CTX, GPIO 25 (TWAI RX) <- CRX.
//   MCP2515 on TXS0108E (A8/B8 INT GPIO 18, A7/B7 SCK 19, A6/B6 MOSI 21, A5/B5 MISO 22, A4/B4 CS 23) for 250k Firefly.
// ============================================================================

// ============================================================================
// Wi-Fi Access Point
// ============================================================================
// The WPA2 access point needs the passphrase in RAM to start. BRIDGE_AP_PASS
// is the factory default. The settings page can save a new AP password in NVS
// (key "ap_pass"). It is never returned by an API and never printed. The BLE
// pair code is a separate value with its own NVS key ("ble_code").
#ifndef BRIDGE_AP_SSID
#define BRIDGE_AP_SSID "EsparFireflyBridge"
#endif
#ifndef BRIDGE_AP_PASS
#define BRIDGE_AP_PASS "abcdefgh"
#endif

// Wireless master switch on D35 (GPIO 35, input only, no internal pull-up).
// External 10 kOhm pull-up from D35 to 3V3, switch from D35 to GND.
// Logic reversed 2027-01-01: HIGH (switch open) = BLE and Wi-Fi ON.
// LOW (switch closed to GND) = both OFF.
#ifndef WIRELESS_SWITCH_PIN
#define WIRELESS_SWITCH_PIN 35
#endif
#define WIRELESS_SWITCH_ACTIVE_LOW 0
// Temporary override: switch input is not working, so wireless stays ON.
// Set to 0 when the switch hardware is fixed.
#define WIRELESS_SWITCH_FORCE_ON 1
static constexpr uint32_t WIRELESS_SWITCH_POLL_MS = 5000UL;

// ============================================================================
// Hardware pin map (ESP32-DevKit-32E V2.0, 30-pin ESP32-WROOM-32E)
// Per WIRING_ESP32_32E.md (board-specific wiring):
// ============================================================================
// MCP2515 (250k Firefly bus, normal mode with filters) — via TXS0108E level shifter
// MCP pins grouped on the bottom-right header: INT=18, SCK=19, MOSI=21,
// MISO=22, CS=23. These are plain GPIO pins; SPI uses the ESP32 GPIO matrix.
#ifndef CAN_CS_PIN
#define CAN_CS_PIN 23
#endif
#ifndef CAN_INT_PIN
#define CAN_INT_PIN 18
#endif
#ifndef CAN_SCK_PIN
#define CAN_SCK_PIN 19
#endif
#ifndef CAN_MISO_PIN
#define CAN_MISO_PIN 22
#endif
#ifndef CAN_MOSI_PIN
#define CAN_MOSI_PIN 21
#endif
#ifndef CAN_CRYSTAL
#define CAN_CRYSTAL MCP_8MHZ
#endif
#ifndef CAN_BAUDRATE
#define CAN_BAUDRATE CAN_250KBPS
#endif

// Internal TWAI (500k heater bus, normal mode) via SN65HVD230 — direct 3.3V
#ifndef FIREFLY_TWAI_TX_PIN
#define FIREFLY_TWAI_TX_PIN 26
#endif
#ifndef FIREFLY_TWAI_RX_PIN
#define FIREFLY_TWAI_RX_PIN 25
#endif
#ifndef FIREFLY_TWAI_BAUDRATE
#define FIREFLY_TWAI_BAUDRATE TWAI_TIMING_CONFIG_500KBITS()
#endif

// ============================================================================
// 500k TWAI constants (heater normal mode)
// ============================================================================
namespace mcp250k {

constexpr uint32_t ID_FIREFLY_AMBIENT_STATUS = 0x1FFE0UL; // legacy ambient / RV-C AIR_CONDITIONER_COMMAND
constexpr uint32_t ID_FIREFLY_THERMOSTAT_CMD = 0x1FFE2UL; // RV-C THERMOSTAT_STATUS_1
constexpr uint32_t ID_FIREFLY_THERMOSTAT_STATUS = 0x1FF9CUL; // RV-C THERMOSTAT_AMBIENT_STATUS
constexpr uint32_t ID_FIREFLY_AC_COMMAND = 0x1FFF9UL;
constexpr uint32_t ID_FIREFLY_AC_STATUS = 0x1FFE3UL; // RV-C FURNACE_COMMAND

// RV-C DGNs from the real 250k capture (firefly250kheat70heat75offheat.asc).
constexpr uint32_t DGN_THERMOSTAT_COMMAND_1 = 0x1FEF9UL;      // panel command
constexpr uint32_t DGN_THERMOSTAT_STATUS_1 = 0x1FFE2UL;       // mode + setpoints
constexpr uint32_t DGN_THERMOSTAT_AMBIENT_STATUS = 0x1FF9CUL; // ambient temp

constexpr uint8_t FIREFLY_HEATER_INSTANCE = 0;
constexpr uint8_t FIREFLY_COOLING_INSTANCES = 3;
static constexpr bool BRIDGE_FIREFLY_FAN_TO_HEATER_FAN = false;

constexpr uint32_t ROOM_STALE_MS = 20000UL;
// LIVE room ambient: use the last known value from 20 s up to 60 s, then
// turn heat off (stops a running heater).
constexpr uint32_t ROOM_TIMEOUT_MS = 60000UL;
// Firefly ambient status arrives about every 5 s. Missing about 3 in a row
// (15 s) during a heat test stops the test with a warning popup.
constexpr uint32_t TEST_HEAT_ROOM_LOST_MS = 15000UL;
// LIVE 250k Firefly loss: wait, then test accept-all, then decide.
constexpr uint32_t LIVE_250K_START_WAIT_MS = 60000UL; // just went LIVE, no Firefly yet
constexpr uint32_t LIVE_250K_LOSS_WAIT_MS = 30000UL;  // had Firefly frames, now missing
constexpr uint32_t LIVE_250K_ACCEPT_ALL_MS = 12000UL; // filter-off test window
constexpr uint32_t LIVE_250K_ANY_WAIT_MS = 60000UL;   // any frames seen: wait longer
constexpr uint32_t LIVE_250K_RETEST_MS = 60000UL;     // retest while Firefly still missing
constexpr uint32_t THERMOSTAT_STALE_MS = 120000UL;   // wait longer for mode/setpoint
constexpr uint32_t CMD_STATUS_SUPPRESS_MS = 500UL;

constexpr uint32_t SETPOINT_SETTLE_MS = 30000UL;
constexpr uint32_t OFF_SETTLE_MS = 15000UL;      // Firefly OFF settle before OFF
constexpr uint16_t TEST_SETPOINT_MIN_F = 41;     // OEM controller range (user-confirmed)
constexpr uint16_t TEST_SETPOINT_MAX_F = 100;
constexpr uint16_t TEST_AMBIENT_MIN_F = 41;      // same OEM controller range for fake ambient
constexpr uint16_t TEST_AMBIENT_MAX_F = 100;
constexpr uint32_t MIN_OFF_DWELL_MS = 12000UL;
constexpr uint32_t MIN_CONTROL_INTERVAL_MS = 15000UL;
constexpr uint32_t RATE_WINDOW_MS = 60000UL;
constexpr uint8_t MAX_CONTROL_CHANGES_PER_MIN = 2;
// LIVE heater-failure rule (user, 2026-12-25): wait through several heater
// start tries, then turn the Firefly UI heat OFF and allow a new try after 30 s.
constexpr uint32_t LIVE_HEAT_START_TIMEOUT_MS = 240000UL; // 4 min without HEATING
constexpr uint32_t LIVE_HEATER_FAULT_GRACE_MS = 15000UL;  // fault must last 15 s
constexpr uint32_t LIVE_HEATER_LOST_TIMEOUT_MS = 240000UL; // 4 min no heater status
constexpr uint32_t FF_HEAT_OFF_RETRY_MS = 30000UL;        // new Firefly HEAT after 30 s

constexpr uint8_t RVC_MODE_OFF      = 0;
constexpr uint8_t RVC_MODE_COOL     = 1;
constexpr uint8_t RVC_MODE_HEAT     = 2;
constexpr uint8_t RVC_MODE_AUTO     = 3;
constexpr uint8_t RVC_MODE_FAN_ONLY = 4;
constexpr uint8_t RVC_MODE_AUX_HEAT = 5;

enum class Phase : uint8_t { Monitor, Hello, Running, Stopping };

struct QueuedFrame {
  twai_message_t msg;
  const char* label;
};

struct SeenId {
  uint32_t id = 0;
  uint8_t dlc = 0;
  uint8_t data[8] = {0};
  uint32_t last_logged_ms = 0;
};

MCP2515 can100k(CAN_CS_PIN, 100000, &SPI);
MCP2515 can500k(CAN_CS_PIN, 500000, &SPI);
MCP2515 can1M(CAN_CS_PIN, 1000000, &SPI);
MCP2515 can10M(CAN_CS_PIN, 10000000, &SPI);
MCP2515* can = &can100k;
Phase phase = Phase::Monitor;

constexpr size_t TX_QUEUE_SIZE = 40;
constexpr size_t SEEN_IDS = 24;
constexpr uint32_t TX_GAP_MS = 3;
constexpr uint8_t MAX_TX_FAILURES = 20;
constexpr uint32_t HEATER_STALE_MS = 5000;
constexpr uint32_t HEATER_LOST_MS = 30000;       // lost while awake/heating: show issue
constexpr uint32_t WAKE_GROUP_GAP_MS = 150;     // gap between the 4 config-set groups
constexpr uint32_t WAKE_ISSUE_MS = 60000;       // no heater answer after 60 s of wake tries
constexpr uint32_t HEAT_RETURN_DELAY_MS = 30000; // after 250k returns or Force OFF
constexpr uint32_t HEARTBEAT_MS = 100;
constexpr uint32_t COMMAND_MS = 200;
constexpr uint32_t STATUS_BURST_MS = 38500;   // OEM round 1: 38.1 to 38.9 s between bursts
constexpr uint32_t STATUS_FRAME_GAP_MS = 150;
constexpr uint32_t STATUS_FIRST_BURST_US = 100000; // OEM: first 065 burst about 0.1 s after start/wake
constexpr uint32_t LIVE_WAKE_BURST_US = 87000;  // OEM: 327 x 0x60D in 86.5 to 86.9 ms
constexpr uint32_t BUS_QUIET_MS = 2000;         // OEM burst only after a quiet bus
// OEM timing from the round 1 captures (2026-12-24).
constexpr uint32_t LIVE_INIT_DELAY_MS = 2000;   // config set starts about 1.95 s after first frame
constexpr uint32_t LIVE_IDLE_SLEEP_MS = 10000;  // stop all 500k TX when idle like the OEM
constexpr uint32_t HB_COLD_A_MS = 4000;         // cold start: 10 78 for 4.0 s
constexpr uint32_t HB_COLD_B_MS = 6100;         // then 11 78 for 6.1 s
constexpr uint32_t HB_COLD_C_MS = 1800;         // then 11 79 for 1.8 s
constexpr uint32_t OFF_WAIT_MAX_MS = 420000;
constexpr uint16_t HEAT_SETPOINT_X10 = 267;   // 80 F

QueuedFrame tx_queue[TX_QUEUE_SIZE];
size_t tx_head = 0;
size_t tx_count = 0;
uint32_t last_tx_ms = 0;
uint8_t tx_failures = 0;

SeenId seen[SEEN_IDS];
size_t seen_count = 0;

uint32_t boot_ms = 0;
uint32_t run_started_ms = 0;
uint32_t stop_started_ms = 0;
uint32_t last_heartbeat_ms = 0;
uint32_t last_command_ms = 0;
uint32_t last_burst_ms = 0;
uint32_t last_burst_frame_ms = 0;
uint32_t rx_total = 0;
uint32_t rx_overflows = 0;
uint8_t burst_index = 0;
uint8_t g_statusSeq = 0;   // OEM: 1..3, same in one burst, next on next burst
uint16_t status_counter = 0x0269;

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
// 250k MCP2515 constants (Firefly RX; one heat OFF TX on LIVE heater failure)
// ============================================================================
static constexpr uint8_t MAX_RX_PER_LOOP = 24;

static constexpr uint32_t CAN_ACTIVE_WINDOW_MS = 30000UL;
static constexpr uint32_t STATUS_ACTIVE_MS = 5000UL;
static constexpr uint32_t STATUS_IDLE_MS = 60000UL;

// Firefly decoded state (from 250k MCP2515)
bool g_fireflyRoomValid = false;
uint16_t g_fireflyRoomRaw = 0;
uint32_t g_fireflyRoomRxMs = 0;
uint32_t g_setpointRxMs = 0;       // last 1FFE2 frame that carried a valid setpoint
bool g_thermostatValid = false;
uint32_t g_lastThermostatRxMs = 0;
uint32_t g_lastCommand1RxMs = 0;
uint8_t g_fireflyDesiredMode = RVC_MODE_OFF;
uint16_t g_fireflySetpointF = 70;
bool g_hasFireflySetpoint = false;
uint32_t g_setpointLastChangedMs = 0;
static uint16_t g_fireflyRequestedSetpointF = 0; // raw Firefly setpoint value
static bool g_fireflyRequestedSetpointValid = false;
static uint16_t g_activeSetpointF = 0;   // setpoint applied to LIVE HEAT frames
static uint16_t g_pendingSetpointF = 0;  // new Firefly setpoint in 30 s hold
static bool g_setpointHoldActive = false;
static uint32_t g_setpointHoldStartMs = 0;
static bool g_offHoldActive = false;     // Firefly OFF in 15 s settle
static uint32_t g_offHoldStartMs = 0;
static uint8_t g_holdPrevMode = 0xFF;
uint16_t g_heatSetpointRaw = 0;   // setpoint raw for test_heat heat commands
uint16_t g_heatSetpointF = 70;    // setpoint F used for test_heat (not the Firefly value)
bool g_heatTestRunning = false;   // true while test_heat is actively running
// Fake ambient for test_heat: lets a test run without the Firefly 250k bus.
bool g_fakeAmbientActive = false;
uint16_t g_fakeAmbientF = 65;
uint16_t g_testRoomRaw = 0;       // room word used by the active heat test
// DS18B20 temperature sensor on D27 (GPIO 27). Sampled in loop by
// serviceDs18b20(). Used as ambient by the OEM DS heat test and by /api.
static constexpr uint8_t DS18B20_PIN = 27;
static constexpr uint32_t DS18B20_STALE_MS = 15000UL;
static uint8_t g_ds18b20Addr[8] = {0};
static bool g_ds18b20HaveAddr = false;
static bool g_ds18b20ConvPending = false;
static uint32_t g_ds18b20ConvStartMs = 0;
static uint32_t g_ds18b20NextSearchMs = 0;
static uint32_t g_ds18b20NextStartMs = 0;
static bool g_ds18b20Valid = false;
static uint8_t g_ds18b20FailCount = 0;
static float g_ds18b20TempC = 0.0f;
static float g_ds18b20TempF = 0.0f;
static uint16_t g_ds18b20RoomRaw = 0;   // heater room word from the sensor
static uint32_t g_ds18b20Ms = 0;
static uint32_t g_ds18b20Updates = 0;
static constexpr uint32_t TEST_HEAT_WAKE_GRACE_MS = 15000UL; // wait for heater after OEM test TX starts
static uint32_t g_testTxStartMs = 0;       // OEM test TX start (after the 2 s listen)
static constexpr uint32_t BURST500_RESPONSE_MS = 1500UL;   // wake response listen window
bool g_pendingLiveAfterTestStop = false; // GO LIVE during heat test: wait for OFF stop, then LIVE
bool g_zoneCoolingActive[FIREFLY_COOLING_INSTANCES] = {false, false, false};
uint32_t g_zoneCoolingRxMs[FIREFLY_COOLING_INSTANCES] = {0, 0, 0};

// Bridge arbitration & rate-limit state
uint32_t g_lastOffIssuedMs = 0;
uint32_t g_lastControlActionMs = 0;
uint32_t g_controlHistoryMs[MAX_CONTROL_CHANGES_PER_MIN] = {0};
uint8_t g_controlHistoryCount = 0;
uint8_t g_controlHistoryHead = 0;
uint32_t g_lastStatusLogMs = 0;

// Error deduplication
char g_lastErrText[96] = "";
uint32_t g_lastErrRepeatCount = 0;
uint32_t g_totalErrorCount = 0;

// Last test result
char g_lastTestCmd[32] = "";
char g_testWarnMsg[160] = "";
uint32_t g_testWarnSeq = 0;
bool g_lastTestOk = false;
uint32_t g_lastTestMs = 0;
char g_lastTestMsg[256] = "";

// ============================================================================
// ============================================================================
// DUAL CORE CAN DATA FILE (CAN core -> app/UI core)
// ============================================================================
// Core 0 runs the CAN task. It owns MCP2515 (250k) and TWAI (500k) runtime
// read/write and software-filters all 250k frames into this shared RAM table.
// Core 1 runs the Arduino loop: web, Wi-Fi, serial, UI and bridge logic. It
// reads new entries from this table each loop.
//
// The table is RAM only (not flash): flash writes per CAN frame would wear
// the flash and add latency. One spinlock guards short copies only.
// Battery voltage is parsed by the CAN core from RV-C DGN 0x1FFFD
// (DC_SOURCE_STATUS_1): bytes 2-3, little-endian uint16, scale 0.05 V.
struct CanFrameRecord {
  uint32_t ms;
  uint32_t id;      // 250k: raw MCP2515 can_id with flags; 500k: 11-bit id
  uint8_t dlc;
  uint8_t data[8];
};

// Latest raw frame + source info for one read-only API DC value.
struct ApiDcSnapshot {
  uint8_t valid;
  uint8_t sa;
  uint8_t dlc;
  uint8_t data[8];
  uint32_t ms;
  uint32_t updates;
};

static constexpr uint16_t CAN_RX250_RING_SIZE = 128; // power of 2
static constexpr uint16_t CAN_RX500_RING_SIZE = 64;  // power of 2

struct SharedCanFile {
  uint32_t version;

  // 250k frame ring. CAN core stores only DGNs of interest, or all IDs while
  // listen250k (accept-all) is active. Bridge/UI core drains this ring.
  CanFrameRecord rx250[CAN_RX250_RING_SIZE];
  uint16_t rx250Head;
  uint16_t rx250Tail;
  uint32_t rx250Dropped;

  // 500k heater frames. Bridge/UI core drains this ring.
  CanFrameRecord rx500[CAN_RX500_RING_SIZE];
  uint16_t rx500Head;
  uint16_t rx500Tail;
  uint32_t rx500Dropped;

  // Counters and health from the CAN core (all 250k frames, even filtered).
  uint32_t canCoreLoops;
  uint32_t canCoreLastMs;
  uint32_t canCoreCore;
  uint32_t rx250AllCount;
  uint32_t any250LastMs;
  uint32_t last250Id;
  uint32_t last250Dgn;
  uint32_t rx500AllCount;
  uint8_t mcpErrFlags;
  uint32_t mcpOvrEventCount;

  // Shared-file ring and TX queue test counters.
  uint32_t rx250Queued;
  uint32_t rx250Popped;
  uint32_t rx500Queued;
  uint32_t rx500Popped;
  uint32_t twaiTxQueued;
  uint32_t twaiTxSent;
  uint32_t twaiTxQueueDrops;
  uint32_t mcpTxRequests;
  uint32_t mcpTxOk;
  uint32_t mcpTxFail;

  // Battery voltage, first extra data point (not used by bridge logic).
  uint8_t batteryValid;
  uint16_t batteryRaw;       // 0.05 V units (capture example 252 = 12.60 V)
  uint8_t batterySa;         // source address of the frame
  uint8_t batteryPriority;   // RV-C device priority byte (120 = battery device)
  uint32_t batteryMs;
  uint32_t batteryUpdates;

  // Read-only API DC snapshots decoded by the CAN core.
  ApiDcSnapshot dcHouse;      // 1FFFD house bank voltage/current (SA 0x46)
  ApiDcSnapshot dcSoc;        // 1FFFC house SOC/temperature (SA 0x46)
  ApiDcSnapshot dcBmsCharger; // 0FF83 BMS-reported charger voltage/current
  ApiDcSnapshot dcCharger;    // 1FEA3 charger measured DC output
  ApiDcSnapshot dcInverter;   // 1FEE8 inverter DC voltage/amperage

  // Latest TWAI status snapshot for the app core.
  uint8_t twaiStatusValid;
  uint32_t twaiMsgsToTx;
  uint32_t twaiTxFailedCount;
  uint32_t twaiTxErrorCounter;
  uint32_t twaiRxMissedCount;
  uint32_t twaiBusErrorCount;
};
static SharedCanFile g_sharedCan;
static portMUX_TYPE g_sharedCanMux = portMUX_INITIALIZER_UNLOCKED;

// Copy of the shared counters for serial tests/printing (no big rings).
struct CanCoreStats {
  uint32_t version, loops, lastMs, core;
  uint32_t rx250All, any250LastMs, last250Id, last250Dgn, rx500All;
  uint32_t q250, p250, d250, q500, p500, d500;
  uint8_t mcpErr; uint32_t mcpOvr;
  uint8_t battValid, battSa, battPri; uint16_t battRaw; uint32_t battMs, battUpdates;
  uint8_t twaiValid; uint32_t twaiQueued, twaiSent, twaiDrops;
  uint32_t mcpReq, mcpOk, mcpFail;
  uint32_t twaiMsgsToTx, twaiTxFailed, twaiTxErr, twaiRxMiss, twaiBusErr;
};
static void sharedCanGetStats(CanCoreStats& s);

// Hardware ownership / TX handoff between cores.
static SemaphoreHandle_t g_canHwMutex = nullptr;
static TaskHandle_t g_canCoreTaskHandle = nullptr;
static QueueHandle_t g_twaiTxQueue = nullptr;
static SemaphoreHandle_t g_mcpTxReqSem = nullptr;
static SemaphoreHandle_t g_mcpTxDoneSem = nullptr;
static can_frame g_mcpTxReqFrame;
static volatile int g_mcpTxResultInt = -1;
static bool g_twaiClearReq = false;

static bool canHwLock();
static void canHwUnlock();
struct CanHwGuard {
  bool locked;
  CanHwGuard();
  ~CanHwGuard();
};

// CAN core helpers (defined later in this file).
static bool canDgnIsInteresting(uint32_t dgn);
static bool sharedCanPop250(CanFrameRecord& out);
static bool sharedCanPop500(CanFrameRecord& out);
static void canCoreStart();
static esp_err_t canCoreTwaiTransmit(const twai_message_t* msg, TickType_t ticks);
static esp_err_t canCoreTwaiGetStatus(twai_status_info_t* out);
static void canCoreTwaiClearTx();
static bool canCoreMcpSendFrame(const can_frame* frame, TickType_t ticks);

// ============================================================================
// Globals
// ============================================================================
WebServer server(80);

// Defer AP reconfiguration until after the settings HTTP response is sent.
static bool g_apReconfigurePending = false;
static uint32_t g_apReconfigureAtMs = 0;
static constexpr uint32_t AP_RECONFIGURE_DELAY_MS = 1200;
Preferences g_prefs;

// AP settings (NVS)
char g_ap_ssid[33] = BRIDGE_AP_SSID;
char g_ap_pass[65] = BRIDGE_AP_PASS;
static constexpr char PREFS_NAMESPACE[] = "bridge";
static constexpr char PREFS_KEY_SSID[] = "ap_ssid";
static constexpr char PREFS_KEY_PASS[] = "ap_pass"; // AP password (WPA2, 8-63 chars), saved from /settings
static constexpr char PREFS_KEY_LIVE[] = "live";
static constexpr char PREFS_KEY_DEBUG[] = "debug";
static constexpr char PREFS_KEY_NOTIFY_RATE[] = "led_rate"; // notify LED rate, ms per blink cycle
static constexpr char PREFS_KEY_WIFI[] = "wifi_on";     // Wi-Fi state saved across boots
static constexpr char PREFS_KEY_BLE_CODE[] = "ble_code"; // 6-digit BLE pairing passkey (text, leading zeros kept)
static constexpr char PREFS_KEY_SEND_STATS[] = "send_stats"; // persistent 250k stats receive state

// BLE pairing passkey: 6 digits (Bluetooth limit). Default 222333 is the phone
// keypad form of the AP default "abcdef" (a,b,c=2; d,e,f=3). Change on /settings
// or with serial command "paircode 123456".
static constexpr uint32_t BLE_PAIR_CODE_DEFAULT = 222333;
static uint32_t g_blePairCode = BLE_PAIR_CODE_DEFAULT;

// Wi-Fi on/off state (saved in NVS) and delayed apply so replies leave first.
// g_wifiPreference is the saved user choice (NVS wifi_on). g_wifiOn is the
// actual radio state: it is false also when the D35 wireless switch is OFF.
static constexpr uint32_t WIFI_CHANGE_DELAY_MS = 1200;
static bool g_wifiOn = true;
static bool g_wifiPreference = true;
static bool g_wifiChangePending = false;
static bool g_wifiChangeTo = true;
static uint32_t g_wifiChangeAtMs = 0;

// D35 wireless master switch (BLE + Wi-Fi together).
static bool g_wirelessSwitchOn = true;
static uint32_t g_wirelessSwitchNextMs = 0;

// Persistent "Send stats" state. When ON, the 250k MCP2515 receives data even
// when the bridge is not LIVE. Saved in NVS like the bridge LIVE state.
static volatile bool g_sendStats = false;
static uint32_t g_lastPassiveStatsInitMs = 0;
static volatile bool g_bleStatsReqValid = false;
static volatile bool g_bleStatsReqOn = false;

// Request from the BLE control write callback to the loop task.
static volatile bool g_bleWifiReqValid = false;
static volatile bool g_bleWifiReqOn = false;
static volatile bool g_bleStarted = false;
static uint8_t g_blePeerBda[6] = {0};
static uint8_t g_blePeerBdaType = 0;
static bool g_blePeerBdaValid = false;

static bool parseBleCode(const String& s, uint32_t& out);
static void applyBlePairCode(uint32_t code);
static void bleStart();
static void bleStop();

// Notify LED flash rate (seconds per blink cycle; saved in NVS). Default 0.5 s.
constexpr uint16_t NOTIFY_RATE_DEFAULT_MS = 500;
constexpr uint16_t NOTIFY_RATE_MIN_MS = 100;
constexpr uint16_t NOTIFY_RATE_MAX_MS = 5000;
static uint16_t g_notifyRateMs = NOTIFY_RATE_DEFAULT_MS;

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

// Hardware ownership guard (defined after BridgePhase so Arduino prototypes
// are generated after the enum types).
static bool canHwLock() {
  if (g_canHwMutex == nullptr) return false;
  return xSemaphoreTakeRecursive(g_canHwMutex, pdMS_TO_TICKS(250)) == pdTRUE;
}
static void canHwUnlock() {
  if (g_canHwMutex != nullptr) xSemaphoreGiveRecursive(g_canHwMutex);
}
CanHwGuard::CanHwGuard() : locked(canHwLock()) {}
CanHwGuard::~CanHwGuard() { if (locked) canHwUnlock(); }

static void sharedCanGetStats(CanCoreStats& s) {
  portENTER_CRITICAL(&g_sharedCanMux);
  s.version = g_sharedCan.version;
  s.loops = g_sharedCan.canCoreLoops;
  s.lastMs = g_sharedCan.canCoreLastMs;
  s.core = g_sharedCan.canCoreCore;
  s.rx250All = g_sharedCan.rx250AllCount;
  s.any250LastMs = g_sharedCan.any250LastMs;
  s.last250Id = g_sharedCan.last250Id;
  s.last250Dgn = g_sharedCan.last250Dgn;
  s.rx500All = g_sharedCan.rx500AllCount;
  s.q250 = g_sharedCan.rx250Queued;
  s.p250 = g_sharedCan.rx250Popped;
  s.d250 = g_sharedCan.rx250Dropped;
  s.q500 = g_sharedCan.rx500Queued;
  s.p500 = g_sharedCan.rx500Popped;
  s.d500 = g_sharedCan.rx500Dropped;
  s.mcpErr = g_sharedCan.mcpErrFlags;
  s.mcpOvr = g_sharedCan.mcpOvrEventCount;
  s.battValid = g_sharedCan.batteryValid;
  s.battRaw = g_sharedCan.batteryRaw;
  s.battSa = g_sharedCan.batterySa;
  s.battPri = g_sharedCan.batteryPriority;
  s.battMs = g_sharedCan.batteryMs;
  s.battUpdates = g_sharedCan.batteryUpdates;
  s.twaiValid = g_sharedCan.twaiStatusValid;
  s.twaiQueued = g_sharedCan.twaiTxQueued;
  s.twaiSent = g_sharedCan.twaiTxSent;
  s.twaiDrops = g_sharedCan.twaiTxQueueDrops;
  s.mcpReq = g_sharedCan.mcpTxRequests;
  s.mcpOk = g_sharedCan.mcpTxOk;
  s.mcpFail = g_sharedCan.mcpTxFail;
  s.twaiMsgsToTx = g_sharedCan.twaiMsgsToTx;
  s.twaiTxFailed = g_sharedCan.twaiTxFailedCount;
  s.twaiTxErr = g_sharedCan.twaiTxErrorCounter;
  s.twaiRxMiss = g_sharedCan.twaiRxMissedCount;
  s.twaiBusErr = g_sharedCan.twaiBusErrorCount;
  portEXIT_CRITICAL(&g_sharedCanMux);
}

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
static bool g_mcpListening = false;
static bool g_liveHeatOn = false;
static uint32_t g_liveOffSinceMs = 0;
static bool g_mcpFiltered = false;
bool g_bussesConfirmed = false;
bool g_simCoolingTest = false;
char g_lastActionMsg[96] = "Listening passively on both buses. TX is locked until you approve it via the web UI.";

// Result of the last web command (filled by processBridgeCmd for /api/action).
char g_webReplyMsg[192] = "";
bool g_webReplyOk = true;
// True after mcpInitOn() succeeded at least once (chip configured by this sketch).
bool g_mcpConfigured = false;

// LIVE bus-issue wait state (see serviceLiveIssues()).
static bool g_liveHold = false;
static bool g_issue250 = false;
static bool g_issue500 = false;
static char g_issue250Msg[80] = "";
static char g_issue500Msg[80] = "";
static uint32_t g_lastMcpRetryMs = 0;
static uint32_t g_lastTwaiRetryMs = 0;
static uint32_t g_liveStartMs = 0;   // LIVE start time; gives the 250k side 5 s for first frames
// One-shot LIVE timeout logs: log once when a problem starts, reset when it clears.
static bool g_loggedRoomGrace = false;
static bool g_loggedRoomTimeout = false;
static bool g_loggedThermostatTimeout = false;

// Heater quiet / wake / force-OFF state.
static uint32_t g_lastHeaterFrameMs = 0;  // last 0x625 or 0x2C4 frame
static uint8_t g_lastHeaterState = 0xFF;  // last state from 0x2C4
static uint8_t g_lastHeaterSub = 0xFF;
static uint32_t g_otherCtrlLastMs = 0;    // controller frames heard from another node
static uint32_t g_heatBlockUntilMs = 0;   // hold HEAT after 250k return / Force OFF / FF heat OFF
static uint32_t g_liveHeatAttemptStartMs = 0; // Firefly HEAT ask start time
static bool g_liveHeatAttemptHeating = false; // heater reported HEATING in this ask
static uint32_t g_liveHeatFaultSinceMs = 0;   // fault first seen in this ask
static uint32_t g_liveHeatLostSinceMs = 0;    // heater status lost after HEATING
static uint32_t g_ffHeatOffLastMs = 0;        // last Firefly heat OFF frame sent
static uint32_t g_ffHeatOffCount = 0;         // Firefly heat OFF frames sent
static bool g_wakeActive = false;
static uint32_t g_wakeStartMs = 0;
static bool g_wakeBurstActive = false;   // OEM quiet-bus 0x60D wake burst
static uint32_t g_wakeBurstEndUs = 0;
static uint32_t g_wakeBurstSent = 0;
static uint32_t g_wakeBurstStartMs = 0;
static uint32_t g_500kBusLastMs = 0;     // last frame seen or sent on the 500k bus
static bool g_forceOffActive = false;
static uint32_t g_forceOffStartMs = 0;
// Set when a fresh heater fault forces a stop. The bridge stays closed (passive
// listen, no auto LIVE) until the operator sends GO LIVE again, a reset event
// happens, or the board reboots.
static bool g_heaterFaultLockout = false;
static uint8_t g_bootBurstLeft = 0;      // GO LIVE init: 4 groups, 150 ms apart
static uint32_t g_bootBurstNextMs = 0;
static bool g_liveSleeping = false;      // OEM-like idle sleep: no 500k TX
static uint32_t g_liveIdleSinceMs = 0;
static bool g_liveColdStart = false;     // OEM cold-start heartbeat handshake
static bool g_cmdRunLatch = false;       // OEM 0x08 flag: set by first HEAT, cleared at GO LIVE
static uint16_t g_latchedRoomRaw = 0;    // OEM: room word held between 065 bursts

// OEM-like LIVE transmit scheduler (microsecond timing).
static bool g_liveSchedInit = false;
static uint32_t g_liveHbNextUs = 0;
static uint32_t g_liveCmdNextUs = 0;
static uint32_t g_statusBurstNextUs = 0;
static uint32_t g_statusFrameNextUs = 0;
static uint8_t g_statusLeft = 0;
static bool g_initGroupActive = false;
static uint8_t g_initGroupIdx = 0;
// Non-LIVE heat test: OEM quiet-bus wake burst and 4 config-set groups.
static bool g_testWakeBurstActive = false;
static uint32_t g_testWakeBurstEndUs = 0;
static uint32_t g_testWakeBurstStartMs = 0;
static uint32_t g_testWakeBurstSent = 0;
static uint8_t g_testInitGroupIdx = 0;
static uint32_t g_testInitNextMs = 0;
static uint32_t g_initFrameNextUs = 0;

// OEM start heat test: listen first, then send the OEM start sequence
// (same frames and timing as the OEM captures; only setpoint and fake ambient
// come from the test inputs).
static constexpr uint32_t OEM_LISTEN_MS = 2000UL;
static bool g_oemHeatTest = false;
static char g_oemTestCmd[24] = "oem_heat";  // lastTestCmd for the OEM heat run
static bool g_oemFfAmbientTest = false;      // OEM heat with FF (Firefly) ambient
static bool g_oemDsAmbientTest = false;      // OEM heat with DS18B20 ambient (D27)
static const char* oemTestLabel() {
  if (strcmp(g_oemTestCmd, "test_heat") == 0) return "Test Live HEAT";
  if (strcmp(g_oemTestCmd, "oem_heat_ff") == 0) return "OEM heat with FF ambient";
  if (strcmp(g_oemTestCmd, "oem_heat_ds") == 0) return "OEM heat with DS18B20 ambient";
  return "OEM start heat";
}
static bool g_oemListenActive = false;
static uint32_t g_oemListenStartMs = 0;
static uint32_t g_oemListenEndMs = 0;
static uint32_t g_oemListenFrames = 0;
static bool g_oemWakeBurstActive = false;
static uint32_t g_oemWakeBurstEndUs = 0;
static uint32_t g_oemWakeBurstStartMs = 0;
static uint32_t g_oemWakeBurstSent = 0;
static bool g_oemColdStart = false;
static uint32_t g_oemTxStartMs = 0;
static uint32_t g_oemHbNextUs = 0;
static uint32_t g_oemCmdNextUs = 0;
static uint32_t g_oemStatusBurstNextUs = 0;
static uint32_t g_oemStatusFrameNextUs = 0;
static uint32_t g_oemInitNextMs = 0;
static uint8_t g_oemStatusLeft = 0;
static uint8_t g_oemStatusSeq = 0;
static uint8_t g_oemInitGroupIdx = 0;
static uint16_t g_oemRoomRaw = 0;

static constexpr uint32_t MCP_TEST_MS = 15000UL;
bool g_mcpTestActive = false;
bool g_listen500Active = false;
static uint32_t g_listen500StartMs = 0;
static uint32_t g_listen500Frames = 0;
static uint32_t g_listen500Status = 0;
static uint32_t g_listen500Alive = 0;
static uint32_t g_listen500Other = 0;
static bool g_burst500Listening = false;
static uint32_t g_burst500Frames = 0;
static uint32_t g_burst500Status = 0;
static uint32_t g_burst500Alive = 0;
static uint32_t g_burst500Other = 0;
uint32_t g_mcpTestStartMs = 0;
uint32_t g_mcpTestNextTryMs = 0;
uint32_t g_mcpTestAttempts = 0;
uint8_t g_mcpTestFailStreak = 0;
uint8_t g_mcpTestRecovery = 0;
bool g_mcpTestOk = false;
bool g_mcpTestLastOk = false;
char g_mcpTestMsg[192] = "No test run yet.";
char g_mcpTestComms[16] = "none";
uint8_t g_mcpTestCanStat = 0;
uint8_t g_mcpTestEflg = 0;
bool g_mcpTestRwOk = false;

// MCP2515 bus error tracking (Normal mode can send error frames if it sees
// bad frames). g_mcpErrEvents counts each new non-overflow error-flag episode.
uint32_t g_mcpErrEvents = 0;
uint8_t g_mcpLastErrFlags = 0;
static bool g_mcpErrActive = false;

// Serial debug mode (ON by default until final release)
static bool g_debugMode = true;

// TWAI (500k heater) bus counters
bool g_fireflyTwaiReady = false;   // TWAI driver ready
uint32_t g_250kRxCount = 0;        // MCP2515 Firefly RX count
uint32_t g_250kLastRxMs = 0;
uint32_t g_fireflyDgnLastMs = 0;   // last Firefly DGN frame (any of the 6 DGNs)
uint32_t g_any250LastMs = 0;       // last 250k frame read in any mode (even standard)
static bool g_live250AcceptAllActive = false;
static uint32_t g_live250AcceptAllStartMs = 0;
static uint32_t g_live250NextTestMs = 0;
static bool g_live250AnySeen = false;
static bool g_250StopHeat = false;  // 250k timeout: turn/stay heat off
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
uint32_t g_500kLastTxMs = 0;
uint32_t g_500kLastId = 0;
uint32_t g_txFailedCount = 0;
uint32_t g_noAckSeq = 0;            // increments once per command when a sent test frame got no ACK
bool g_noAckLatched = false;        // one "No frame ACK" event per command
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

// One plain result sentence for every test. UI shows it in Last Test Result.
void setTestResult(const char* cmd, bool ok, const char* fmt, ...) {
  snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "%s", cmd);
  g_lastTestOk = ok;
  g_lastTestMs = millis();
  va_list args;
  va_start(args, fmt);
  vsnprintf(g_lastTestMsg, sizeof(g_lastTestMsg), fmt, args);
  va_end(args);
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

// 0x54 HEAT setpoint word: Celsius x 10, rounded. 80 F -> 267 (same as
// heater_control_core and HEAT_SETPOINT_X10). The room word uses a different
// scale: (C + 50) * 10.
uint16_t fahrenheitToHeaterSetpointRaw(uint16_t tempF) {
  // OEM captures match ceiling to the next 0.1 C (65 F -> 184, 70 F -> 212).
  const int32_t setpoint_c10 = (static_cast<int32_t>(tempF) - 32) * 50;
  int32_t raw = (setpoint_c10 + 8) / 9;
  return static_cast<uint16_t>(raw);
}

// Every setpoint source is checked against the real OEM controller range.
// This is a guard, not a clamp: an out-of-range setpoint is rejected.
bool setpointInRange(int spF) {
  return spF >= static_cast<int>(TEST_SETPOINT_MIN_F) &&
         spF <= static_cast<int>(TEST_SETPOINT_MAX_F);
}

bool ambientInRange(int ambF) {
  return ambF >= static_cast<int>(TEST_AMBIENT_MIN_F) &&
         ambF <= static_cast<int>(TEST_AMBIENT_MAX_F);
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

// True when the DS18B20 on D27 has a recent, CRC-valid reading.
static bool ds18b20Fresh(uint32_t now) {
  return g_ds18b20Valid && g_ds18b20Ms != 0 &&
         (now - g_ds18b20Ms) <= DS18B20_STALE_MS;
}

// Non-blocking DS18B20 sampler (D27). It searches the 1-Wire bus, starts a
// conversion, and reads the scratchpad 750 ms later. No CAN TX.
static void serviceDs18b20(uint32_t now) {
  OneWire ow(DS18B20_PIN);
  if (!g_ds18b20HaveAddr) {
    if (g_ds18b20NextSearchMs != 0 &&
        static_cast<int32_t>(now - g_ds18b20NextSearchMs) < 0) return;
    g_ds18b20NextSearchMs = now + 2000UL;
    uint8_t addr[8];
    ow.reset_search();
    while (ow.search(addr)) {
      if (addr[0] == 0x28 && OneWire::crc8(addr, 7) == addr[7]) {
        memcpy(g_ds18b20Addr, addr, 8);
        g_ds18b20HaveAddr = true;
        g_ds18b20NextStartMs = now;
        Serial.printf("[DS18B20] Sensor found on D27, ROM %02X%02X%02X%02X%02X%02X%02X%02X. Ambient sampling ON.\n",
                      addr[0], addr[1], addr[2], addr[3], addr[4], addr[5], addr[6], addr[7]);
        break;
      }
      delay(1);
    }
    if (!g_ds18b20HaveAddr) return;
  }
  if (g_ds18b20ConvPending) {
    if ((now - g_ds18b20ConvStartMs) < 750UL) return;
    g_ds18b20ConvPending = false;
    uint8_t data[9] = {0};
    ow.reset();
    ow.select(g_ds18b20Addr);
    ow.write(0xBE);
    for (uint8_t j = 0; j < 9; j++) data[j] = ow.read();
    const bool crcOk = (OneWire::crc8(data, 8) == data[8]);
    if (crcOk) {
      const int16_t raw = static_cast<int16_t>((data[1] << 8) | data[0]);
      const float c = static_cast<float>(raw) * 0.0625f;
      g_ds18b20TempC = c;
      g_ds18b20TempF = c * 9.0f / 5.0f + 32.0f;
      g_ds18b20RoomRaw = celsiusToHeaterRaw(c);
      g_ds18b20Valid = true;
      g_ds18b20FailCount = 0;
      g_ds18b20Ms = now;
      g_ds18b20Updates++;
    } else {
      if (g_ds18b20FailCount < 255) g_ds18b20FailCount++;
      if (g_ds18b20FailCount >= 2) g_ds18b20Valid = false;
    }
    g_ds18b20NextStartMs = now + 1000UL;
    return;
  }
  if (static_cast<int32_t>(now - g_ds18b20NextStartMs) < 0) return;
  ow.reset();
  ow.select(g_ds18b20Addr);
  ow.write(0x44);
  g_ds18b20ConvPending = true;
  g_ds18b20ConvStartMs = now;
}

// LIVE may use the last known Firefly ambient value during the grace period.
bool controlRoomUsable(uint32_t now) {
  return g_fireflyRoomValid && (now - g_fireflyRoomRxMs) <= ROOM_TIMEOUT_MS;
}

bool isCoolingActive(uint32_t now) {
  if (g_simCoolingTest) return true;
  for (uint8_t i = 0; i < FIREFLY_COOLING_INSTANCES; ++i) {
    if (g_zoneCoolingActive[i] && (now - g_zoneCoolingRxMs[i]) <= THERMOSTAT_STALE_MS) return true;
  }
  return false;
}

void pruneRateHistory(uint32_t now) {
  while (g_controlHistoryCount > 0) {
    uint8_t oldestIdx = (g_controlHistoryHead + MAX_CONTROL_CHANGES_PER_MIN - g_controlHistoryCount) % MAX_CONTROL_CHANGES_PER_MIN;
    if ((now - g_controlHistoryMs[oldestIdx]) >= RATE_WINDOW_MS) {
      g_controlHistoryCount--;
    } else {
      break;
    }
  }
}

bool canMakeControlChange(uint32_t now) {
  if (g_lastControlActionMs != 0 && (now - g_lastControlActionMs) < MIN_CONTROL_INTERVAL_MS) return false;
  pruneRateHistory(now);
  return g_controlHistoryCount < MAX_CONTROL_CHANGES_PER_MIN;
}

void recordControlChange(uint32_t now) {
  pruneRateHistory(now);
  g_controlHistoryMs[g_controlHistoryHead] = now;
  g_controlHistoryHead = (g_controlHistoryHead + 1) % MAX_CONTROL_CHANGES_PER_MIN;
  if (g_controlHistoryCount < MAX_CONTROL_CHANGES_PER_MIN) g_controlHistoryCount++;
  g_lastControlActionMs = now;
}

// ============================================================================
// AP Settings (NVS)
// ============================================================================
void loadApSettings() {
  snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", BRIDGE_AP_PASS);
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) {
    snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", BRIDGE_AP_SSID);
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
  if (pass.length() >= 8 && pass.length() <= 63) {
    snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", pass.c_str());
  } else {
    snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", BRIDGE_AP_PASS);
  }
}

bool saveApSsid(const char* ssid) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  g_prefs.putString(PREFS_KEY_SSID, ssid);
  g_prefs.end();
  snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", ssid);
  return true;
}

bool saveApPassword(const char* pass) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  g_prefs.putString(PREFS_KEY_PASS, pass);
  g_prefs.end();
  snprintf(g_ap_pass, sizeof(g_ap_pass), "%s", pass);
  return true;
}

bool parseBleCode(const String& s, uint32_t& out) {
  if (s.length() != 6) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < s.length(); ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + static_cast<uint32_t>(s[i] - '0');
  }
  out = v;
  return true;
}

void loadWifiState() {
  g_wifiPreference = true;
  g_blePairCode = BLE_PAIR_CODE_DEFAULT;
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return;
  g_wifiPreference = g_prefs.getBool(PREFS_KEY_WIFI, true);
  String code = g_prefs.getString(PREFS_KEY_BLE_CODE, "");
  g_prefs.end();
  uint32_t parsed = 0;
  if (parseBleCode(code, parsed)) g_blePairCode = parsed;
  g_wifiOn = g_wifiPreference && g_wirelessSwitchOn;
  Serial.printf("[WIFI] Saved state: %s\n", g_wifiPreference ? "ON" : "OFF");
  Serial.printf("[BLE] Pair code: %06lu\n", static_cast<unsigned long>(g_blePairCode));
}

bool saveWifiState(bool on) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  g_prefs.putBool(PREFS_KEY_WIFI, on);
  g_prefs.end();
  return true;
}

bool saveBlePairCode(uint32_t code) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  char buf[8];
  snprintf(buf, sizeof(buf), "%06lu", static_cast<unsigned long>(code));
  g_prefs.putString(PREFS_KEY_BLE_CODE, buf);
  g_prefs.end();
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
  g_sendStats = false;
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return;
  g_liveMode = g_prefs.getBool(PREFS_KEY_LIVE, false);
  g_debugMode = g_prefs.getBool(PREFS_KEY_DEBUG, true);
  g_notifyRateMs = g_prefs.getUShort(PREFS_KEY_NOTIFY_RATE, NOTIFY_RATE_DEFAULT_MS);
  g_sendStats = g_prefs.getBool(PREFS_KEY_SEND_STATS, false);
  g_prefs.end();
  if (g_notifyRateMs < NOTIFY_RATE_MIN_MS || g_notifyRateMs > NOTIFY_RATE_MAX_MS) {
    g_notifyRateMs = NOTIFY_RATE_DEFAULT_MS;
  }
  if (g_liveMode) {
    g_phase = BridgePhase::LIVE;
    Serial.println("[NVS] Restored LIVE bridge state.");
  }
  Serial.printf("[STATS] Saved send stats state: %s\n", g_sendStats ? "ON" : "OFF");
}

bool saveSendStats(bool on) {
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  g_prefs.putBool(PREFS_KEY_SEND_STATS, on);
  g_prefs.end();
  return true;
}

bool saveNotifyRateMs(uint16_t ms) {
  if (ms < NOTIFY_RATE_MIN_MS || ms > NOTIFY_RATE_MAX_MS) return false;
  if (!g_prefs.begin(PREFS_NAMESPACE, false)) return false;
  g_prefs.putUShort(PREFS_KEY_NOTIFY_RATE, ms);
  g_prefs.end();
  return true;
}

// ============================================================================
// Persistent error log (NVS "elog", 100 entries, rate limited)
// ============================================================================
enum ErrorLogId : uint16_t {
  ERR_SETPOINT_RANGE = 1,
  ERR_HEATER_FAULT = 2,
  ERR_250K_LOST = 3,
  ERR_500K_ISSUE = 4,
  ERR_OTHER = 5,
  ERR_TEST_ROOM_LOST = 6,
  ERR_250K_FILTER_TEST = 7,
  ERR_250K_ANY_FRAMES = 8,
  ERR_250K_NO_FRAMES = 9,
  ERR_250K_RESTORED = 10,
  ERR_ROOM_GRACE = 11,
  ERR_ROOM_TIMEOUT = 12,
  ERR_THERMOSTAT_TIMEOUT = 13,
  ERR_HEATER_START_FAIL = 14,
  ERR_FF_HEAT_OFF = 15,
  ERR_MCP_INIT = 16,
  ERR_MCP_BUS = 17,
  ERR_MCP_OVR = 18,
  ERR_TWAI_INIT = 19,
  ERR_TWAI_RESET = 20,
  ERR_WIFI_AP = 21,
  ERR_LOW_HEAP = 22,
  ERR_ESP_RESET = 23,
};
constexpr size_t ERR_LOG_MAX = 100;
constexpr size_t ERR_DETAIL_MAX = 24;
constexpr uint16_t ERR_LOG_MAGIC = 0xE109;
constexpr uint32_t ERR_RATE_LIMIT_MS = 60000UL; // same id updates at most once per minute
constexpr uint16_t ERR_ID_RATE_MAX = 32; // ids 0..31 have a rate-limit slot
struct ErrorLogEntry {
  uint16_t id;
  uint16_t count;
  uint16_t boot;
  uint16_t spare;
  uint32_t firstUpS;
  uint32_t lastUpS;
  char detail[ERR_DETAIL_MAX];
};
struct ErrorLogBlob {
  uint16_t magic;
  uint16_t boot;
  uint16_t count;
  uint16_t spare;
  ErrorLogEntry entries[ERR_LOG_MAX];
};
static ErrorLogEntry g_errLog[ERR_LOG_MAX];
static ErrorLogBlob g_errBlob;
static size_t g_errLogCount = 0;
static uint16_t g_errBoot = 0;
static uint32_t g_errLastCallMs[ERR_ID_RATE_MAX] = {0};
static Preferences g_errPrefs;

const char* errorLogName(uint16_t id) {
  switch (id) {
    case ERR_SETPOINT_RANGE: return "Setpoint out of range";
    case ERR_HEATER_FAULT:   return "Heater fault";
    case ERR_250K_LOST:      return "250k Firefly loss/hold";
    case ERR_500K_ISSUE:     return "500k bus issue";
    case ERR_OTHER:          return "Other error";
    case ERR_TEST_ROOM_LOST: return "Test room ambient lost";
    case ERR_250K_FILTER_TEST: return "250k filter-off test";
    case ERR_250K_ANY_FRAMES:  return "250k frames but no Firefly";
    case ERR_250K_NO_FRAMES:   return "250k bus silent/timeout";
    case ERR_250K_RESTORED:    return "250k Firefly frames back";
    case ERR_ROOM_GRACE:       return "Room ambient old, last value";
    case ERR_ROOM_TIMEOUT:     return "Room ambient timeout, heat off";
    case ERR_THERMOSTAT_TIMEOUT: return "Mode/setpoint timeout, heat off";
    case ERR_HEATER_START_FAIL: return "Heater failed to start, FF off";
    case ERR_FF_HEAT_OFF:     return "Firefly heat set OFF (heater fail)";
    case ERR_MCP_INIT:        return "MCP2515 init failed";
    case ERR_MCP_BUS:         return "MCP2515 bus error";
    case ERR_MCP_OVR:         return "MCP2515 RX overflow";
    case ERR_TWAI_INIT:       return "TWAI 500k init failed";
    case ERR_TWAI_RESET:      return "TWAI 500k reset failed";
    case ERR_WIFI_AP:         return "WiFi AP failed";
    case ERR_LOW_HEAP:        return "ESP32 low memory";
    case ERR_ESP_RESET:       return "ESP32 abnormal reset";
  }
  return "Unknown";
}

void errorLogSave() {
  if (!g_errPrefs.begin("elog", false)) return;
  g_errBlob.magic = ERR_LOG_MAGIC;
  g_errBlob.boot = g_errBoot;
  g_errBlob.count = static_cast<uint16_t>(g_errLogCount);
  g_errBlob.spare = 0;
  memcpy(g_errBlob.entries, g_errLog, sizeof(g_errLog));
  g_errPrefs.putBytes("log", &g_errBlob, sizeof(g_errBlob));
  g_errPrefs.end();
}

void errorLogLoad() {
  g_errLogCount = 0;
  if (!g_errPrefs.begin("elog", false)) return;
  if (g_errPrefs.getBytesLength("log") == sizeof(g_errBlob)) {
    g_errPrefs.getBytes("log", &g_errBlob, sizeof(g_errBlob));
    if (g_errBlob.magic == ERR_LOG_MAGIC && g_errBlob.count <= ERR_LOG_MAX) {
      memcpy(g_errLog, g_errBlob.entries, sizeof(g_errLog));
      g_errLogCount = g_errBlob.count;
      g_errBoot = g_errBlob.boot;
    }
  }
  g_errPrefs.end();
}

void errorLogBegin() {
  errorLogLoad();
  g_errBoot = (g_errBoot < 0xFFFF) ? static_cast<uint16_t>(g_errBoot + 1) : 1;
  errorLogSave();
  Serial.printf("[ERRLOG] Ready: %u entries, boot %u\n",
                static_cast<unsigned>(g_errLogCount), static_cast<unsigned>(g_errBoot));
}

void notifyNote(uint16_t id);
void notifyOverflowActivity(uint32_t nowMs);
void addErrorId(uint16_t id, const char* message);

// Same error id within 60 s is ignored (rate limit). A repeat in the same boot
// bumps count and last time on that boot's entry. A repeat in a later boot
// adds a new entry, so old entries keep their first boot number and times.
// The log is saved only when an entry really changes.
bool logError(uint16_t id, const char* detail) {
  const uint32_t nowMs = millis();
  if (id == ERR_MCP_OVR) notifyOverflowActivity(nowMs);
  if (id < ERR_ID_RATE_MAX && g_errLastCallMs[id] != 0 &&
      (nowMs - g_errLastCallMs[id]) < ERR_RATE_LIMIT_MS) return false;
  if (id < ERR_ID_RATE_MAX) g_errLastCallMs[id] = nowMs;
  const uint32_t nowS = nowMs / 1000UL + 1; // 1-based uptime seconds within this boot
  const char* detailStr = detail != nullptr ? detail : "";
  ErrorLogEntry* found = nullptr;
  // Only merge with an entry from this same boot.
  for (size_t i = g_errLogCount; i > 0; --i) {
    if (g_errLog[i - 1].id == id && g_errLog[i - 1].boot == g_errBoot) {
      found = &g_errLog[i - 1];
      break;
    }
  }
  uint16_t cnt = 1;
  bool changed = false;
  if (found != nullptr) {
    const ErrorLogEntry before = *found;
    if (found->count < 0xFFFF) found->count++;
    found->lastUpS = nowS;
    snprintf(found->detail, ERR_DETAIL_MAX, "%s", detailStr);
    changed = (memcmp(&before, found, sizeof(ErrorLogEntry)) != 0);
    cnt = found->count;
  } else {
    if (g_errLogCount >= ERR_LOG_MAX) {
      memmove(&g_errLog[0], &g_errLog[1], sizeof(ErrorLogEntry) * (ERR_LOG_MAX - 1));
      g_errLogCount = ERR_LOG_MAX - 1;
    }
    ErrorLogEntry& e = g_errLog[g_errLogCount++];
    memset(&e, 0, sizeof(e));
    e.id = id;
    e.count = 1;
    e.boot = g_errBoot;
    e.firstUpS = nowS;
    e.lastUpS = nowS;
    snprintf(e.detail, ERR_DETAIL_MAX, "%s", detailStr);
    cnt = 1;
    changed = true;
  }
  if (changed) errorLogSave();
  notifyNote(id);  // notify LED: called for every logged error even if unchanged
  Serial.printf("[ERRLOG] %s x%u (boot %u +%lus): %s\n", errorLogName(id),
                static_cast<unsigned>(cnt), static_cast<unsigned>(g_errBoot),
                static_cast<unsigned long>(nowS - 1), detailStr);
  return true;
}

// Notify LED on notify_pin (GPIO 33 on the ESP32-DevKit-32E; active-high LED
// with a 330 ohm resistor to GND). Each error type has a blink count. Current errors
// (logged in this boot) are flashed in order, oldest first. A blink cycle is
// 2 x half-rate (ON then OFF), or g_notifyRateMs total (default 0.5 s, set on
// the Settings page). With one error the gap is 2 x rate (1 s at default).
// With more than one error the gap is 6 x rate (3 s at default = 3x normal).
// The sequence repeats until ERRLOG_CLEAR or reboot. Exception: the RX
// overflow blink (code 12) auto-clears after 5 minutes with no new RX overflow;
// its error log entry stays. No active blink: solid when LIVE is healthy,
// otherwise one short flash every 10 s.
constexpr int8_t notify_pin = 33;
constexpr uint8_t NOTIFY_SEQ_MAX = 24;
constexpr uint8_t NOTIFY_GAP_FACTOR = 2;        // 2 x rate = 1.0 s at default
constexpr uint8_t NOTIFY_MULTI_GAP_FACTOR = 6;  // 6 x rate = 3.0 s = 3x normal
constexpr uint32_t NOTIFY_OVR_AUTO_CLEAR_MS = 5UL * 60UL * 1000UL; // 5 min quiet
static uint32_t g_notifyOvrLastMs = 0;
static bool g_notifyOvrQuiet = false;
static uint8_t g_notifySeq[NOTIFY_SEQ_MAX] = {0};
static uint8_t g_notifySeqLen = 0;
static uint8_t g_notifySeqIdx = 0;
static uint8_t g_notifyBlinks = 0;
static uint8_t g_notifyBlinkNo = 0;
static uint8_t g_notifyPhase = 0;  // 0=gap, 1=LED on, 2=off between blinks
static uint32_t g_notifyStepMs = 0;
static uint32_t g_notifyGapMs = 0;
static bool g_notifyState = false;

uint8_t notifyBlinkCount(uint16_t id) {
  switch (id) {
    case ERR_SETPOINT_RANGE: return 1;
    case ERR_OTHER: return 2;
    case ERR_HEATER_FAULT: return 3;
    case ERR_HEATER_START_FAIL: return 3;
    case ERR_250K_LOST: return 4;
    case ERR_500K_ISSUE: return 5;
    case ERR_TEST_ROOM_LOST: return 6;
    case ERR_250K_NO_FRAMES: return 7;
    case ERR_ROOM_TIMEOUT: return 8;
    case ERR_THERMOSTAT_TIMEOUT: return 9;
    case ERR_MCP_INIT: return 10;
    case ERR_MCP_BUS: return 11;
    case ERR_MCP_OVR: return 12;
    case ERR_TWAI_INIT: return 13;
    case ERR_TWAI_RESET: return 14;
    case ERR_WIFI_AP: return 15;
    case ERR_LOW_HEAP: return 16;
    case ERR_ESP_RESET: return 17;
    default: return 0;  // info/recovery entries do not blink
  }
}

void notifyWrite(bool on) {
  g_notifyState = on;
  digitalWrite(notify_pin, on ? HIGH : LOW);
}

// Build the blink-code list from current-boot error log entries, in the order
// they were first logged. Same blink code is kept once.
void notifyBuildSequence() {
  g_notifySeqLen = 0;
  for (size_t i = 0; i < g_errLogCount && g_notifySeqLen < NOTIFY_SEQ_MAX; ++i) {
    const ErrorLogEntry& e = g_errLog[i];
    if (e.boot != g_errBoot) continue;
    if (e.id == ERR_MCP_OVR && g_notifyOvrQuiet) continue;
    const uint8_t n = notifyBlinkCount(e.id);
    if (n == 0) continue;
    bool dup = false;
    for (uint8_t j = 0; j < g_notifySeqLen; ++j) {
      if (g_notifySeq[j] == n) { dup = true; break; }
    }
    if (!dup) g_notifySeq[g_notifySeqLen++] = n;
  }
}

void notifyStartCode() {
  g_notifyBlinks = g_notifySeq[g_notifySeqIdx];
  g_notifyBlinkNo = 0;
  g_notifyPhase = 1;
  g_notifyStepMs = millis();
  notifyWrite(true);
}

void notifyOverflowActivity(uint32_t nowMs) {
  g_notifyOvrLastMs = (nowMs == 0) ? 1 : nowMs;
  g_notifyOvrQuiet = false;
}

void notifyNote(uint16_t id) {
  if (notifyBlinkCount(id) == 0) return;
  notifyBuildSequence();
  if (g_notifySeqLen == 0) return;
  g_notifySeqIdx = 0;
  notifyStartCode();
}

void notifyClear() {
  g_notifySeqLen = 0;
  g_notifySeqIdx = 0;
  g_notifyBlinks = 0;
  g_notifyBlinkNo = 0;
  g_notifyPhase = 0;
  g_notifyGapMs = 0;
  g_notifyOvrLastMs = 0;
  g_notifyOvrQuiet = false;
  notifyWrite(false);
}

void notifyService(uint32_t now) {
  if (!g_notifyOvrQuiet && g_notifyOvrLastMs != 0 &&
      (now - g_notifyOvrLastMs) >= NOTIFY_OVR_AUTO_CLEAR_MS) {
    g_notifyOvrQuiet = true;
    Serial.println("[NOTIFY] RX overflow blink auto-cleared after 5 min quiet; error log kept.");
    notifyBuildSequence();
    if (g_notifySeqLen == 0) {
      g_notifySeqIdx = 0;
      g_notifyBlinks = 0;
      g_notifyBlinkNo = 0;
      g_notifyPhase = 0;
      g_notifyGapMs = 0;
      notifyWrite(false);
    } else {
      g_notifySeqIdx = 0;
      notifyStartCode();
    }
  }
  if (g_notifySeqLen == 0) {
    // No active fault blink. Solid when LIVE and healthy; otherwise one short
    // flash every 10 s (bridge off / passive / waiting / fault lockout).
    const bool healthyLive = g_liveMode && phase == Phase::Running &&
                             !g_heaterFaultLockout && !g_liveHold &&
                             !g_issue250 && !g_issue500 && !g_forceOffActive;
    if (healthyLive) {
      notifyWrite(true);
    } else {
      constexpr uint32_t OFF_PULSE_MS = 200;
      constexpr uint32_t OFF_PERIOD_MS = 10000;
      const bool on = ((now % OFF_PERIOD_MS) < OFF_PULSE_MS);
      if (on != g_notifyState) notifyWrite(on);
    }
    return;
  }
  const uint32_t elapsed = now - g_notifyStepMs;
  const uint32_t halfMs = g_notifyRateMs / 2;  // ON time and OFF time per blink
  if (g_notifyPhase == 1) {
    // LED is ON. Wait for the ON half of the blink.
    if (elapsed < halfMs) return;
    g_notifyBlinkNo++;
    notifyWrite(false);
    g_notifyStepMs = now;
    if (g_notifyBlinkNo >= g_notifyBlinks) {
      g_notifyPhase = 0;  // gap after this code
      g_notifyGapMs = static_cast<uint32_t>(g_notifyRateMs) *
                      (g_notifySeqLen > 1 ? NOTIFY_MULTI_GAP_FACTOR : NOTIFY_GAP_FACTOR);
    } else {
      g_notifyPhase = 2;  // OFF half between blinks
    }
  } else if (g_notifyPhase == 2) {
    // LED is OFF between two blinks of the same code.
    if (elapsed < halfMs) return;
    notifyWrite(true);
    g_notifyPhase = 1;
    g_notifyStepMs = now;
  } else {
    // Gap after a code. With more than one error this is 3x the normal gap.
    if (elapsed < g_notifyGapMs) return;
    g_notifySeqIdx++;
    if (g_notifySeqIdx >= g_notifySeqLen) g_notifySeqIdx = 0;
    notifyStartCode();
  }
}

// ESP32 low memory watch. Log once when free heap drops below 20 kB; re-arm
// after it recovers above 30 kB.
static bool g_lowHeapActive = false;
static uint32_t g_lowHeapNextMs = 0;
void serviceHeapCheck(uint32_t now) {
  if (static_cast<int32_t>(now - g_lowHeapNextMs) < 0) return;
  g_lowHeapNextMs = now + 5000UL;
  const uint32_t freeHeap = ESP.getFreeHeap();
  if (!g_lowHeapActive && freeHeap < 20480UL) {
    g_lowHeapActive = true;
    char detail[ERR_DETAIL_MAX];
    snprintf(detail, sizeof(detail), "free heap %lu B", static_cast<unsigned long>(freeHeap));
    logError(ERR_LOW_HEAP, detail);
  } else if (g_lowHeapActive && freeHeap > 30720UL) {
    g_lowHeapActive = false;
  }
}

void applyApSettings() {
  // Disable modem sleep for a more reliable always-on softAP.
  WiFi.setSleep(false);
  const bool apOk = WiFi.softAP(g_ap_ssid, g_ap_pass, 1, 0, 4);
  const IPAddress apIp = WiFi.softAPIP();
  if (!apOk || apIp == IPAddress(0, 0, 0, 0)) {
    logError(ERR_WIFI_AP, apOk ? "softAP has no IP" : "softAP start failed");
  }
  Serial.printf("[AP] SSID=%s URL=http://%s/\n",
                g_ap_ssid, apIp.toString().c_str());
}

// Start or stop the Wi-Fi access point and web server at runtime. BLE and
// USB serial keep working when Wi-Fi is off.
void setWifiRadio(bool on) {
  if (on == g_wifiOn) return;
  g_wifiOn = on;
  if (on) {
    WiFi.mode(WIFI_AP);
    applyApSettings();
    server.begin();
    Serial.printf("[WIFI] ON: AP %s http://%s/\n", g_ap_ssid,
                  WiFi.softAPIP().toString().c_str());
  } else {
    server.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);  // core: esp_wifi_stop() + esp_wifi_deinit() -> radio off, no beacon
    Serial.printf("[WIFI] OFF: web server stopped; WiFi mode=%d (0=off), free heap %lu. BLE and serial still work.\n",
                  static_cast<int>(WiFi.getMode()), static_cast<unsigned long>(ESP.getFreeHeap()));
  }
}

// Save the new Wi-Fi state and apply it after a short delay, so the reply
// (HTTP, serial or BLE) can leave the device first.
void requestWifiChange(bool on, uint32_t delayMs) {
  if (on && !g_wirelessSwitchOn) return; // switch OFF blocks Wi-Fi and BLE
  g_wifiPreference = on;
  if (!saveWifiState(on)) Serial.println("[WIFI] NVS save failed; state not kept across reboot.");
  if (on == g_wifiOn) return;
  g_wifiChangeTo = on;
  g_wifiChangePending = true;
  g_wifiChangeAtMs = millis() + delayMs;
}

// Read the D35 wireless master switch. HIGH = ON, LOW = OFF.
bool readWirelessSwitchOn() {
  pinMode(WIRELESS_SWITCH_PIN, INPUT);
#if WIRELESS_SWITCH_FORCE_ON
  return true; // temporary: ignore D35 until the switch hardware is fixed
#elif WIRELESS_SWITCH_ACTIVE_LOW
  return digitalRead(WIRELESS_SWITCH_PIN) == LOW;
#else
  return digitalRead(WIRELESS_SWITCH_PIN) == HIGH;
#endif
}

// Poll D35 every 5 seconds. OFF stops BLE and Wi-Fi; ON restarts BLE and the
// saved Wi-Fi state. The saved Wi-Fi choice (g_wifiPreference) does not change.
void serviceWirelessSwitch(uint32_t now) {
  if (static_cast<int32_t>(now - g_wirelessSwitchNextMs) < 0) return;
  g_wirelessSwitchNextMs = now + WIRELESS_SWITCH_POLL_MS;
  const bool on = readWirelessSwitchOn();
  if (on == g_wirelessSwitchOn) return;
  g_wirelessSwitchOn = on;
  g_wifiChangePending = false;
  if (on) {
    Serial.println("[SWITCH] D35 wireless switch ON: starting BLE and saved Wi-Fi state.");
    bleStart();
    if (g_wifiPreference) setWifiRadio(true);
  } else {
    Serial.println("[SWITCH] D35 wireless switch OFF: stopping BLE and Wi-Fi.");
    bleStop();
    if (g_wifiOn) setWifiRadio(false);
  }
}

// ============================================================================
// TWAI (500k heater) functions
// ============================================================================
bool initFireflyTwai() {
  twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(
      static_cast<gpio_num_t>(FIREFLY_TWAI_TX_PIN),
      static_cast<gpio_num_t>(FIREFLY_TWAI_RX_PIN),
      TWAI_MODE_NORMAL);
  g_config.tx_queue_len = 5;
  g_config.rx_queue_len = 32;
  twai_timing_config_t t_config = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g_config, &t_config, &f_config) != ESP_OK) return false;
  return twai_start() == ESP_OK;
}

// 500k TWAI: stop, uninstall and install again -> known idle state:
// NORMAL mode, 500k, accept-all, empty TX/RX queues, zero error counters,
// out of bus-off. Aborts any frame still retrying after a no-ACK test.
bool twaiResetToIdle() {
  {
    CanHwGuard guard;
    if (g_twaiTxQueue != nullptr) xQueueReset(g_twaiTxQueue);
    g_twaiClearReq = false;
    twai_stop();
    twai_driver_uninstall();
    g_fireflyTwaiReady = false;
    g_fireflyTwaiReady = initFireflyTwai();
    portENTER_CRITICAL(&g_sharedCanMux);
    g_sharedCan.twaiStatusValid = 0;
    portEXIT_CRITICAL(&g_sharedCanMux);
  }
  if (g_fireflyTwaiReady) {
    Serial.println("[TWAI] Reset to idle (500k normal, queues clear).");
  } else {
    Serial.println("[TWAI] Reset to idle FAILED.");
    addErrorId(ERR_TWAI_RESET, "TWAI reset failed");
  }
  return g_fireflyTwaiReady;
}

void recordRecent250(uint32_t canId, uint8_t dlc, const uint8_t* data, uint32_t now) {
  for (uint8_t i = 0; i < RECENT_250K_SLOTS; ++i) {
    if (g_recent250[i].id == canId) {
      g_recent250[i].dlc = dlc;
      g_recent250[i].ms = now;
      memcpy(g_recent250[i].data, data, dlc <= 8 ? dlc : 8);
      return;
    }
  }
  g_recent250[g_recent250Head].id = canId;
  g_recent250[g_recent250Head].dlc = dlc;
  g_recent250[g_recent250Head].ms = now;
  memcpy(g_recent250[g_recent250Head].data, data, dlc <= 8 ? dlc : 8);
  g_recent250Head = (g_recent250Head + 1) % RECENT_250K_SLOTS;
}

void recordRecentTx(uint32_t canId, uint8_t dlc, const uint8_t* data, uint32_t now) {
  for (uint8_t i = 0; i < RECENT_TX_SLOTS; ++i) {
    if (g_recentTx[i].id == canId) {
      g_recentTx[i].dlc = dlc;
      g_recentTx[i].ms = now;
      memcpy(g_recentTx[i].data, data, dlc <= 8 ? dlc : 8);
      return;
    }
  }
  g_recentTx[g_recentTxHead].id = canId;
  g_recentTx[g_recentTxHead].dlc = dlc;
  g_recentTx[g_recentTxHead].ms = now;
  memcpy(g_recentTx[g_recentTxHead].data, data, dlc <= 8 ? dlc : 8);
  g_recentTxHead = (g_recentTxHead + 1) % RECENT_TX_SLOTS;
}

void recordRecentRx(uint32_t canId, uint8_t dlc, const uint8_t* data, uint32_t now) {
  for (uint8_t i = 0; i < RECENT_RX_SLOTS; ++i) {
    if (g_recentRx[i].id == canId) {
      g_recentRx[i].dlc = dlc;
      g_recentRx[i].ms = now;
      memcpy(g_recentRx[i].data, data, dlc <= 8 ? dlc : 8);
      return;
    }
  }
  g_recentRx[g_recentRxHead].id = canId;
  g_recentRx[g_recentRxHead].dlc = dlc;
  g_recentRx[g_recentRxHead].ms = now;
  memcpy(g_recentRx[g_recentRxHead].data, data, dlc <= 8 ? dlc : 8);
  g_recentRxHead = (g_recentRxHead + 1) % RECENT_RX_SLOTS;
}

// --- TWAI receive (500k heater) ---
void decodeFireflyFrame(const twai_message_t& msg);
void receiveFireflyFrames() {
  CanFrameRecord rec;
  uint8_t count = 0;
  while (count < MAX_RX_PER_LOOP && sharedCanPop500(rec)) {
    twai_message_t rxMsg{};
    rxMsg.identifier = rec.id;
    rxMsg.data_length_code = rec.dlc;
    memcpy(rxMsg.data, rec.data, rec.dlc <= 8 ? rec.dlc : 8);
    rx_total++;
    count++;
    uint32_t id = rxMsg.identifier;
    uint32_t now = millis();
    if ((rxMsg.flags & TWAI_MSG_FLAG_RTR) != 0) continue; // skip remote frames just in case
    g_500kBusLastMs = now;                           // any 500k frame = bus not quiet
    if (g_listen500Active) {
      g_listen500Frames++;
      if (id == 0x2C4) g_listen500Status++;
      else if (id == 0x625) g_listen500Alive++;
      else g_listen500Other++;
    }
    if (g_burst500Listening) {
      g_burst500Frames++;
      if (id == 0x2C4) g_burst500Status++;
      else if (id == 0x625) g_burst500Alive++;
      else g_burst500Other++;
    }
    if (g_oemListenActive) g_oemListenFrames++;
    if (id == 0x625) last_alive_ms = now;            // heater alive
    if (id == 0x2C4) decodeFireflyFrame(rxMsg);       // heater status
    if (id == 0x625 || id == 0x2C4) g_lastHeaterFrameMs = now;
    // Controller frames heard while LIVE must come from another controller
    // (the bridge does not receive its own TX). EasyStart Pro must be off.
    if (g_liveMode && (id == 0x60D || (id >= 0x54 && id <= 0x57))) g_otherCtrlLastMs = now;
    if (id == 0x2C4 || id == 0x625) {
      g_500kRxCount++;
      g_500kLastRxMs = now;
      g_500kLastId = id;
      g_lastCanRxMs = now;
      recordRecentRx(id, rxMsg.data_length_code, rxMsg.data, now);
    }
  }
}

void decodeFireflyFrame(const twai_message_t& msg) {
  if (msg.data_length_code < 6) return;
  heater_state = msg.data[0];
  heater_substate = msg.data[1];
  heater_fault = msg.data[2];
  heater_temp_raw = msg.data[4] | (static_cast<uint16_t>(msg.data[5]) << 8);
  g_lastHeaterState = heater_state;
  g_lastHeaterSub = heater_substate;
  have_status = true;
  last_status_ms = millis();
  if (heater_state == 0x09 && g_liveMode && !g_heatTestRunning &&
      !g_liveHeatAttemptHeating && g_liveHeatAttemptStartMs != 0) {
    g_liveHeatAttemptHeating = true;
    Serial.println("[LIVE] Heater reports HEATING (0x09): start attempt confirmed.");
  }
  if (heater_state == 0x09 && !fan_confirmed && phase == Phase::Running) {
    fan_confirmed = true;
    Serial.println("*** Heater reports HEATING (0x09): heat confirmed ***");
    if (g_oemHeatTest) {
      setTestResult(g_oemTestCmd, true,
                    "%s: heater reports HEATING (0x09), fault 0x%02X. Test is running.",
                    oemTestLabel(), heater_fault);
    }
  }
}

// --- TWAI transmit queue (500k heater) ---
bool enqueue(uint32_t id, const uint8_t* data, uint8_t dlc, const char* label) {
  if (tx_count >= TX_QUEUE_SIZE) return false;
  QueuedFrame& q = tx_queue[(tx_head + tx_count) % TX_QUEUE_SIZE];
  q.msg = {};
  q.msg.identifier = id;
  q.msg.data_length_code = dlc;
  q.msg.flags = 0; // standard 11-bit frame
  memcpy(q.msg.data, data, dlc <= 8 ? dlc : 8);
  q.label = label;
  tx_count++;
  return true;
}

void clearTxQueue() {
  tx_head = 0;
  tx_count = 0;
}

// OEM command flags: HEAT uses 09 05. OFF uses 08 00 after the first HEAT in
// this controller run, else 00 00 before any run.
uint8_t heaterFlag0(bool heat) {
  if (heat) {
    g_cmdRunLatch = true;
    return 0x09;
  }
  return g_cmdRunLatch ? 0x08 : 0x00;
}

uint8_t heaterFlag1(bool heat) {
  return heat ? 0x05 : 0x00;
}

void queueCommandGroup(bool heat, uint16_t setpointRaw, uint16_t roomRaw) {
  uint16_t room = roomRaw != 0 ? roomRaw : 0x0258;
  uint16_t spRaw = heat ? setpointRaw : 0xFFFF;
  // OEM sends its room temperature in every command, OFF included. Use the
  // fresh Firefly room value when we have one; else send "not available".
  const bool roomFresh = controlRoomFresh(millis());
  const uint16_t offRoom = roomFresh ? g_fireflyRoomRaw : 0xFFFE;
  const uint8_t roomLo = heat ? static_cast<uint8_t>(room & 0xFF)
                              : static_cast<uint8_t>(roomFresh ? (offRoom & 0xFF) : 0xFE);
  const uint8_t roomHi = heat ? static_cast<uint8_t>(room >> 8)
                              : static_cast<uint8_t>(roomFresh ? (offRoom >> 8) : 0xFF);
  const uint8_t cmd[8] = {
      heaterFlag0(heat), heaterFlag1(heat),
      static_cast<uint8_t>(heat ? (spRaw & 0xFF) : 0xFE),
      static_cast<uint8_t>(heat ? (spRaw >> 8) : 0xFF),
      roomLo, roomHi, 0x00, 0x00};
  static const uint8_t cfg_a[8] = {0x10, 0x27, 0, 0, 0, 0, 0, 0};
  static const uint8_t cfg_c[8] = {0x00, 0x00, 0xFE, 0xFF, 0xFE, 0xFF, 0, 0};
  enqueue(0x54, cmd, 8, heat ? "0x54 HEAT" : "0x54 OFF");
  enqueue(0x55, cfg_a, 8, "0x55");
  enqueue(0x56, cfg_a, 8, "0x56");
  enqueue(0x57, cfg_c, 8, "0x57");
}

void queueHeartbeat() {
  // OEM steady heartbeat identity (round 1 captures).
  static const uint8_t hb[8] = {0x0D, 0x10, 0x79, 0xAC, 0x0A, 0x20, 0x70, 0x00};
  enqueue(0x60D, hb, 8, "0x60D");
}

void queueColdWakeHeartbeat() {
  // OEM cold-start wake heartbeat (first wake step from the proven oem_heat test).
  static const uint8_t hb[8] = {0x0D, 0x10, 0x78, 0xAC, 0x0A, 0x20, 0x70, 0x00};
  enqueue(0x60D, hb, 8, "0x60D wake");
}

// Full 18-message configuration set from the round 1 OEM cold-start captures
// (1305 hot-plug and 1324 power-up): order starts 062,063,066,06D,10A, then
// 05C..061,064,067..06C. Sent as 4 groups, 150 ms apart, starting about 2 s
// after GO LIVE, and only at GO LIVE. 0x62 and 0x63 can vary between OEM
// events; see TODO 2 in BRIDGE_RULES.md.
struct InitFrame {
  uint32_t id;
  uint8_t dlc;
  uint8_t d[8];
};
static const InitFrame kInitBurst[] = {
    {0x62, 8, {0x12, 0, 0, 0, 0, 0, 0x01, 0xF1}},
    {0x63, 8, {0x32, 0x01, 0x01, 0, 0, 0, 0, 0}},
    {0x66, 8, {0, 0, 0, 0, 0, 0, 0, 0}},
    {0x6D, 8, {0x12, 0, 0, 0, 0, 0, 0, 0xF0}},
    {0x10A, 6, {0x10, 0x00, 0x01, 0x20, 0x10, 0x01, 0, 0}},
    {0x5C, 8, {0x1E, 0, 0x1E, 0, 0, 0, 0, 0}},
    {0x5D, 8, {0, 0, 0, 0, 0, 0, 0xFE, 0xFF}},
    {0x5E, 8, {0, 0, 0, 0, 0, 0, 0, 0}},
    {0x5F, 8, {0x1E, 0, 0x1E, 0, 0, 0, 0, 0}},
    {0x60, 8, {0, 0, 0, 0, 0, 0, 0xFE, 0xFF}},
    {0x61, 8, {0, 0, 0, 0, 0, 0, 0, 0}},
    {0x64, 8, {0x3C, 0x00, 0x05, 0x00, 0xC8, 0x00, 0xFF, 0x03}},
    {0x67, 8, {0xBE, 0x3E, 0x27, 0x00, 0x01, 0x1E, 0, 0}},
    {0x68, 8, {0xBE, 0x3E, 0x27, 0x00, 0x01, 0x1E, 0, 0}},
    {0x69, 8, {0xBE, 0x3E, 0x27, 0x00, 0x01, 0x1E, 0, 0}},
    {0x6A, 8, {0xBE, 0x3E, 0x27, 0x00, 0x01, 0x1E, 0, 0}},
    {0x6B, 8, {0xBE, 0x3E, 0x27, 0x00, 0x01, 0x1E, 0, 0}},
    {0x6C, 8, {0xBE, 0x3E, 0x27, 0x00, 0x01, 0x1E, 0, 0}},
};
constexpr size_t INIT_BURST_FRAMES = sizeof(kInitBurst) / sizeof(kInitBurst[0]);
void queueInitBurst() {
  for (const InitFrame& i : kInitBurst) enqueue(i.id, i.d, i.dlc, "init");
}

void pumpTx(uint32_t now) {
  if (g_liveHold && !g_forceOffActive) {
    if (tx_count != 0) clearTxQueue();
    return;
  }
  if (tx_count == 0 || now - last_tx_ms < TX_GAP_MS) return;
  last_tx_ms = now;
  QueuedFrame& q = tx_queue[tx_head];
  // ACK check only for test/control frames (not LIVE bridge traffic).
  twai_status_info_t txBefore{};
  const bool checkAck = !g_liveMode && (canCoreTwaiGetStatus(&txBefore) == ESP_OK);
  // Non-blocking transmit: do not wait if TX queue is full internally.
  esp_err_t r = canCoreTwaiTransmit(&q.msg, pdMS_TO_TICKS(10));
  if (r == ESP_OK) {
    tx_failures = 0;
    tx_head = (tx_head + 1) % TX_QUEUE_SIZE;
    tx_count--;
    g_500kTxCount++;
    g_500kLastTxMs = now;
    recordRecentTx(q.msg.identifier, q.msg.data_length_code, q.msg.data, now);
    // The frame is sent even if no node ACKs it. After a short wait, no ACK
    // shows up as a rising TX error/failed counter or a still-pending frame.
    if (checkAck) {
      delay(4);
      twai_status_info_t txAfter{};
      if (canCoreTwaiGetStatus(&txAfter) == ESP_OK) {
        const bool noAck = (txAfter.tx_error_counter > txBefore.tx_error_counter) ||
                           (txAfter.tx_failed_count > txBefore.tx_failed_count) ||
                           (txAfter.msgs_to_tx > txBefore.msgs_to_tx);
        if (noAck && !g_noAckLatched) {
          g_noAckLatched = true;
          g_noAckSeq++;
          Serial.printf("[NO ACK] Frame 0x%03lX (%s) was sent but NOT acknowledged on the 500k bus.\n",
                        static_cast<unsigned long>(q.msg.identifier), q.label);
        }
      }
    }
    // One-shot test finished sending its frames while idle: reset the TWAI so
    // no un-ACKed frame keeps retrying in the driver for the next command.
    if (tx_count == 0 && !g_liveMode && phase == Phase::Monitor && !g_forceOffActive) {
      twaiResetToIdle();
    }
    return;
  }
  Serial.printf("TX %s id=0x%03lX failed: %d\n", q.label,
                static_cast<unsigned long>(q.msg.identifier), static_cast<int>(r));
  if (++tx_failures >= MAX_TX_FAILURES) {
    tx_failures = 0;
    clearTxQueue();
    phase = Phase::Monitor;
    g_txFailedCount++;
    twaiResetToIdle();
  }
}

void checkErrorFlags(uint32_t now) {
  (void)now;
  uint8_t flags = 0;
  uint32_t ovrEvents = 0;
  portENTER_CRITICAL(&g_sharedCanMux);
  flags = g_sharedCan.mcpErrFlags;
  ovrEvents = g_sharedCan.mcpOvrEventCount;
  portEXIT_CRITICAL(&g_sharedCanMux);
  static uint32_t lastOvrEvents = 0;
  g_mcpLastErrFlags = flags;
  const uint8_t ovrBits = MCP2515::EFLG_RX0OVR | MCP2515::EFLG_RX1OVR;
  const uint8_t errBits = flags & ~ovrBits;
  if (errBits != 0) {
    if (!g_mcpErrActive) {
      g_mcpErrEvents++;
      g_mcpErrActive = true;
      Serial.printf("WARN: MCP2515 bus error flags=0x%02X (events=%lu); see /mcp-safety\n",
                    flags, static_cast<unsigned long>(g_mcpErrEvents));
      char detail[ERR_DETAIL_MAX];
      snprintf(detail, sizeof(detail), "EFLG=0x%02X", flags);
      logError(ERR_MCP_BUS, detail);
    }
  } else {
    g_mcpErrActive = false;
  }
  if (ovrEvents != lastOvrEvents) {
    const uint32_t diff = ovrEvents - lastOvrEvents;
    lastOvrEvents = ovrEvents;
    rx_overflows += diff;
    Serial.printf("WARN: MCP2515 RX overflow x%lu (flags=0x%02X); frames were lost.\n",
                  static_cast<unsigned long>(diff), flags);
    logError(ERR_MCP_OVR, "RX overflow");
  }
  if (flags & MCP2515::EFLG_TXBO) {
    Serial.printf("WARN: MCP2515 bus-off (flags=0x%02X).\n", flags);
  }
}

void mcpResetToIdle();

// Stop-path markers: print each step and flush, so a hang leaves the last
// reached step in the serial log.
static void stopMark(const char* step) {
  Serial.printf("[STOP PATH] %s\n", step);
  Serial.flush();
}
static void stopMarkf(const char* fmt, ...) {
  char b[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  stopMark(b);
}

void beginStopping(const char* reason) {
  if (phase != Phase::Running) return;
  stopMarkf("beginStopping: enter reason=%s", reason != nullptr ? reason : "(null)");
  Serial.printf("Stopping: %s. Sending OFF until heater reports IDLE.\n", reason);
  if (reason != nullptr && strstr(reason, "fault") != nullptr) {
    logError(ERR_HEATER_FAULT, reason);
    g_heaterFaultLockout = true;
    setActionMsg("Heater fault: bridge stopped and closed. GO LIVE retries after the stop.");
  }
  stopMark("beginStopping: clearing state flags");
  g_liveMode = false;
  g_phase = BridgePhase::PASSIVE_LISTEN;
  g_heatTestRunning = false;
  g_heatSetpointRaw = 0;
  g_oemHeatTest = false;
  g_oemFfAmbientTest = false;
  g_oemDsAmbientTest = false;
  g_oemListenActive = false;
  g_oemWakeBurstActive = false;
  g_testWakeBurstActive = false;
  g_liveHeatOn = false;
  g_wakeActive = false;
  g_liveSleeping = false;
  g_liveOffSinceMs = millis();
  g_liveHold = false;
  g_mcpListening = false;
  g_mcpFiltered = false;
  if (g_mcpConfigured) {
    stopMark("beginStopping: before MCP reset");
    mcpResetToIdle();  // every stop path leaves the 250k chip in clean idle
    stopMark("beginStopping: after MCP reset");
  } else {
    stopMark("beginStopping: MCP reset skipped (chip not initialized)");
  }
  stopMark("beginStopping: before saveLiveState");
  saveLiveState(false);
  stopMark("beginStopping: after saveLiveState");
  clearTxQueue();
  burst_index = 0;
  stop_started_ms = millis();
  last_command_ms = stop_started_ms - COMMAND_MS;
  phase = Phase::Stopping;
  stopMark("beginStopping: done, phase=Stopping");
}

// Firefly command settle. Keep the current heater traffic while the Firefly
// value is still changing, then apply the steady value.
//  - Setpoint change while LIVE + Firefly HEAT: keep the old setpoint for
//    30 s. If heating, keep sending HEAT with the old setpoint. If not heating
//    yet, keep sending OFF. On steady 30 s, adopt the new setpoint; if HEAT
//    was on, turn it off first and use the normal OFF gap before new HEAT.
//  - Firefly OFF after HEAT: keep sending as before for 15 s. If Firefly goes
//    back to HEAT inside 15 s, nothing changes. On steady 15 s, accept OFF.
//  - Setpoint changes while Firefly is OFF / cooling / not LIVE are
//    stats-only: they never start a 30 s timer.
void serviceFireflyHolds(uint32_t now) {
  const bool thermostatFresh = g_thermostatValid &&
                               (now - g_lastThermostatRxMs) <= THERMOSTAT_STALE_MS;
  const bool liveRun = g_liveMode && phase == Phase::Running && !g_heatTestRunning;
  if (!liveRun || !thermostatFresh) {
    g_offHoldActive = false;
    g_setpointHoldActive = false;
    g_holdPrevMode = g_fireflyDesiredMode;
    if (!liveRun) {
      g_activeSetpointF = g_fireflySetpointF;
      g_pendingSetpointF = g_fireflySetpointF;
    } else {
      // LIVE with no fresh Firefly thermostat data yet: take the first fresh
      // setpoint as-is, with no 30 s hold.
      g_activeSetpointF = 0;
      g_pendingSetpointF = 0;
    }
    return;
  }
  const uint8_t mode = g_fireflyDesiredMode;
  if (mode != g_holdPrevMode) {
    if (g_holdPrevMode == RVC_MODE_HEAT && mode == RVC_MODE_OFF) {
      g_offHoldActive = true;
      g_offHoldStartMs = now;
      Serial.println("[LIVE] Firefly OFF: 15 s settle, keeping old frames.");
    } else if (mode != RVC_MODE_OFF) {
      g_offHoldActive = false; // back to HEAT, or cooling takes over at once
    }
    g_holdPrevMode = mode;
  }
  if (g_offHoldActive && (now - g_offHoldStartMs) >= OFF_SETTLE_MS) {
    g_offHoldActive = false;
    Serial.println("[LIVE] Firefly OFF settled: OFF accepted.");
  }
  if (g_offHoldActive) {
    // Keep the old heat request; ignore setpoint changes until OFF is settled.
    return;
  }
  if (mode != RVC_MODE_HEAT) {
    g_setpointHoldActive = false;
    g_pendingSetpointF = g_fireflySetpointF;
    g_activeSetpointF = g_fireflySetpointF;
    return;
  }
  // Firefly is in HEAT. Track setpoint changes with a 30 s steady timer.
  if (g_activeSetpointF == 0) {
    g_activeSetpointF = g_fireflySetpointF;
    g_pendingSetpointF = g_fireflySetpointF;
    g_setpointHoldActive = false;
    return;
  }
  if (g_fireflySetpointF != g_pendingSetpointF) {
    g_pendingSetpointF = g_fireflySetpointF;
    if (g_fireflySetpointF == g_activeSetpointF) {
      // Firefly returned to the value already in use: cancel the hold and
      // keep sending the active value. Do not restart the 30 s timer.
      g_setpointHoldActive = false;
      g_setpointHoldStartMs = 0;
      Serial.printf("[LIVE] Setpoint returned to %u F: 30 s hold cancelled, no change.\n",
                    g_activeSetpointF);
    } else {
      g_setpointHoldStartMs = now;
      g_setpointHoldActive = true;
      Serial.printf("[LIVE] Setpoint change to %u F: 30 s hold, sending %u F for now.\n",
                    g_pendingSetpointF, g_activeSetpointF);
    }
  }
  if (g_setpointHoldActive && (now - g_setpointHoldStartMs) >= SETPOINT_SETTLE_MS) {
    g_activeSetpointF = g_pendingSetpointF;
    g_setpointHoldActive = false;
    if (g_liveHeatOn) {
      // New value must start with OFF, then the normal OFF gap and rate limit.
      g_liveHeatOn = false;
      g_liveOffSinceMs = now;
      Serial.printf("[LIVE] Setpoint settled at %u F: HEAT off, OFF gap then HEAT.\n",
                    g_activeSetpointF);
    } else {
      Serial.printf("[LIVE] Setpoint settled at %u F.\n", g_activeSetpointF);
    }
  }
}

// Automatic bridge decision for LIVE mode. HEAT only when the Firefly
// thermostat asks for HEAT, ambient is fresh, and cooling is off. Setpoint
// holds are handled in serviceFireflyHolds().
bool liveBridgeWantsHeat(uint32_t now, uint16_t* spRawOut, uint16_t* roomRawOut) {
  const bool thermostatFresh = g_thermostatValid &&
                               (now - g_lastThermostatRxMs) <= THERMOSTAT_STALE_MS;
  if (!thermostatFresh) return false;
  if (g_250StopHeat) return false;
  const uint8_t effMode = g_offHoldActive ? RVC_MODE_HEAT : g_fireflyDesiredMode;
  if (effMode != RVC_MODE_HEAT) return false;
  if (isCoolingActive(now)) return false;
  if (!controlRoomUsable(now)) return false;
  if (!g_hasFireflySetpoint) return false;
  // A setpoint value can stay the same for hours; its age is the last frame
  // that carried a valid setpoint. If heat is already on, keep using the last
  // valid setpoint until a new valid setpoint or Firefly OFF arrives (no
  // setpoint timeout while heating). To START heat, the setpoint must be fresh
  // (same 120 s window as the thermostat frame).
  if (!g_liveHeatOn && (now - g_setpointRxMs) > THERMOSTAT_STALE_MS) return false;
  if (g_heatBlockUntilMs != 0 && static_cast<int32_t>(now - g_heatBlockUntilMs) < 0) return false;
  // Setpoint is in 30 s hold and HEAT is not running: stay OFF, do not start
  // heating with the old value.
  if (g_setpointHoldActive && !g_liveHeatOn) return false;
  const uint16_t spF = g_activeSetpointF != 0 ? g_activeSetpointF : g_fireflySetpointF;
  if (!setpointInRange(static_cast<int>(spF))) return false;
  *spRawOut = fahrenheitToHeaterSetpointRaw(spF);
  *roomRawOut = g_fireflyRoomRaw;
  return true;
}

// ============================================================================
// OEM-like LIVE 500k transmit scheduler
// Timing measured from OEM captures: heartbeat every 100 ms; command group
// every 200 ms starting about 10 ms after the heartbeat; frames inside a
// group about 0.5 ms apart; init/wake burst frames about 0.85 ms apart.
// Heartbeat and command group keep running during wake groups.
// ============================================================================
void waitUsUntil(uint32_t targetUs) {
  while (true) {
    const int32_t d = static_cast<int32_t>(targetUs - micros());
    if (d <= 0) break;
    if (d > 1000) delayMicroseconds(1000);
    else delayMicroseconds(static_cast<uint32_t>(d));
  }
}

bool sendLiveFrame(uint32_t id, const uint8_t* d, uint8_t dlc, const char* label) {
  if (!g_fireflyTwaiReady) return false;
  twai_message_t m{};
  m.identifier = id;
  m.data_length_code = dlc;
  m.flags = 0;
  memcpy(m.data, d, dlc <= 8 ? dlc : 8);
  const esp_err_t r = canCoreTwaiTransmit(&m, pdMS_TO_TICKS(5));
  const uint32_t nowMs = millis();
  if (r == ESP_OK) {
    tx_failures = 0;
    g_500kTxCount++;
    g_500kLastTxMs = nowMs;
    g_500kBusLastMs = nowMs;
    recordRecentTx(id, dlc, m.data, nowMs);
    return true;
  }
  Serial.printf("LIVE TX %s id=0x%03lX failed: %d\n", label,
                static_cast<unsigned long>(id), static_cast<int>(r));
  if (++tx_failures >= MAX_TX_FAILURES) {
    tx_failures = 0;
    clearTxQueue();
    twaiResetToIdle();
  }
  return false;
}

// OEM heartbeat payload. Steady: 0D 10 79 AC 0A 20 70 00. Cold start after
// GO LIVE into a silent heater: 10 78 for 4.0 s, 11 78 for 6.1 s, 11 79 for
// 1.8 s, then steady 10 79.
void fillLiveHeartbeat(uint8_t hb[8]) {
  static const uint8_t base[8] = {0x0D, 0x10, 0x79, 0xAC, 0x0A, 0x20, 0x70, 0x00};
  memcpy(hb, base, 8);
  if (g_liveColdStart) {
    const uint32_t elapsed = millis() - g_liveStartMs;
    if (elapsed < HB_COLD_A_MS) {
      hb[1] = 0x10; hb[2] = 0x78;
    } else if (elapsed < HB_COLD_A_MS + HB_COLD_B_MS) {
      hb[1] = 0x11; hb[2] = 0x78;
    } else if (elapsed < HB_COLD_A_MS + HB_COLD_B_MS + HB_COLD_C_MS) {
      hb[1] = 0x11; hb[2] = 0x79;
    }
  }
}

void sendLiveHeartbeat() {
  uint8_t hb[8];
  fillLiveHeartbeat(hb);
  sendLiveFrame(0x60D, hb, 8, "0x60D");
}

// One 0x60D frame for the wake burst. Non-blocking: returns false when the
// TWAI TX queue is full or the driver is not ready. No failure count/reset.
bool sendLiveWakeBurstFrame() {
  if (!g_fireflyTwaiReady) return false;
  uint8_t hb[8];
  fillLiveHeartbeat(hb);
  twai_message_t m{};
  m.identifier = 0x60D;
  m.data_length_code = 8;
  m.flags = 0;
  memcpy(m.data, hb, 8);
  if (canCoreTwaiTransmit(&m, 0) != ESP_OK) return false;
  const uint32_t nowMs = millis();
  g_500kTxCount++;
  g_500kLastTxMs = nowMs;
  g_500kBusLastMs = nowMs;
  recordRecentTx(0x60D, 8, m.data, nowMs);
  return true;
}

// Non-LIVE heat test wake burst (same shape as LIVE): 0x60D flat out for
// 87 ms on a quiet bus, then normal test traffic. Returns true while the
// burst is active so the normal test queue waits.
bool serviceTestWakeBurst() {
  if (!g_testWakeBurstActive) return false;
  const uint32_t nowUs = micros();
  if (static_cast<int32_t>(nowUs - g_testWakeBurstEndUs) < 0) {
    if (!g_fireflyTwaiReady) { g_testWakeBurstActive = false; return false; }
    for (uint8_t guard = 0; guard < 16; guard++) {
      if (static_cast<int32_t>(micros() - g_testWakeBurstEndUs) >= 0) break;
      if (!sendLiveWakeBurstFrame()) break;
      g_testWakeBurstSent++;
    }
    return true;
  }
  g_testWakeBurstActive = false;
  if (g_fireflyTwaiReady) {
    twai_status_info_t st{};
    if (canCoreTwaiGetStatus(&st) == ESP_OK && st.msgs_to_tx > 0) {
      canCoreTwaiClearTx();
    }
  }
  Serial.printf("[TEST] Wake burst done: %lu frames in %lu ms.\n",
                static_cast<unsigned long>(g_testWakeBurstSent),
                static_cast<unsigned long>(millis() - g_testWakeBurstStartMs));
  const uint32_t nowMs = millis();
  last_heartbeat_ms = nowMs - HEARTBEAT_MS;
  last_command_ms = nowMs - COMMAND_MS;
  return false;
}

// OEM: the room word in 054 and 065 stays fixed between 065 bursts and
// changes only when the next burst starts. If the Firefly room is stale,
// send FE FF ("not available"), never a stale value as fresh.
uint16_t liveRoomWord(uint32_t nowMs) {
  if (!controlRoomUsable(nowMs)) return 0xFFFE;
  if (g_latchedRoomRaw == 0 || g_latchedRoomRaw == 0xFFFE) return g_fireflyRoomRaw;
  return g_latchedRoomRaw;
}

void sendLiveCommandGroup() {
  static const uint8_t cfg_a[8] = {0x10, 0x27, 0, 0, 0, 0, 0, 0};
  static const uint8_t cfg_c[8] = {0x00, 0x00, 0xFE, 0xFF, 0xFE, 0xFF, 0, 0};
  const uint32_t nowMs = millis();
  const bool heat = g_liveHeatOn && !g_forceOffActive && !g_wakeActive;
  const uint16_t spF = g_activeSetpointF != 0 ? g_activeSetpointF : g_fireflySetpointF;
  const uint16_t spRaw = heat ? fahrenheitToHeaterSetpointRaw(spF) : 0xFFFF;
  const uint16_t room = liveRoomWord(nowMs);
  const uint8_t roomLo = static_cast<uint8_t>(room & 0xFF);
  const uint8_t roomHi = static_cast<uint8_t>(room >> 8);
  const uint8_t cmd[8] = {
      heaterFlag0(heat), heaterFlag1(heat),
      static_cast<uint8_t>(heat ? (spRaw & 0xFF) : 0xFE),
      static_cast<uint8_t>(heat ? (spRaw >> 8) : 0xFF),
      roomLo, roomHi, 0x00, 0x00};
  const uint32_t ids[4] = {0x54, 0x55, 0x56, 0x57};
  const uint8_t* datas[4] = {cmd, cfg_a, cfg_a, cfg_c};
  const char* labels[4] = {heat ? "0x54 HEAT" : "0x54 OFF", "0x55", "0x56", "0x57"};
  uint32_t t = micros();
  for (uint8_t i = 0; i < 4; i++) {
    waitUsUntil(t);
    sendLiveFrame(ids[i], datas[i], 8, labels[i]);
    t += 550;   // frames about 0.5 ms apart (OEM)
  }
}

void sendLiveStatusFrame() {
  const uint16_t room = liveRoomWord(millis());
  const uint8_t d[8] = {static_cast<uint8_t>(room & 0xFF),
                        static_cast<uint8_t>(room >> 8), g_statusSeq,
                        0, 0, 0, 0, 0};
  sendLiveFrame(0x65, d, 8, "0x65");
}

void liveStartInitGroup() {
  if (g_initGroupActive) return;
  g_initGroupActive = true;
  g_initGroupIdx = 0;
  g_initFrameNextUs = micros();
}

// Send one 18-message group back-to-back (about 0.85 ms apart). Urgent
// heartbeat and command group are inserted between burst frames like the OEM.
void sendLiveInitGroup() {
  waitUsUntil(g_initFrameNextUs);
  while (g_initGroupIdx < INIT_BURST_FRAMES) {
    uint32_t nowU = micros();
    if (static_cast<int32_t>(nowU - g_liveHbNextUs) >= 0) {
      sendLiveHeartbeat();
      g_liveHbNextUs += 100000;
      g_initFrameNextUs = micros() + 850;
      waitUsUntil(g_initFrameNextUs);
    }
    nowU = micros();
    if (static_cast<int32_t>(nowU - g_liveCmdNextUs) >= 0) {
      sendLiveCommandGroup();
      g_liveCmdNextUs += 200000;
      g_initFrameNextUs = micros() + 850;
      waitUsUntil(g_initFrameNextUs);
    }
    const InitFrame& f = kInitBurst[g_initGroupIdx++];
    sendLiveFrame(f.id, f.d, f.dlc, "init");
    g_initFrameNextUs = micros() + 850;
    if (g_initGroupIdx < INIT_BURST_FRAMES) waitUsUntil(g_initFrameNextUs);
  }
  g_initGroupActive = false;
}

void serviceLiveTx(uint32_t nowArg) {
  (void)nowArg;
  if (!g_liveMode || phase != Phase::Running || g_heatTestRunning) return;
  if (!g_fireflyTwaiReady) return;
  if (g_liveHold && !g_forceOffActive) return;
  if (g_liveSleeping) return;
  uint32_t nowUs = micros();
  if (!g_liveSchedInit) {
    g_liveHbNextUs = nowUs;
    g_liveCmdNextUs = nowUs + 10000;
    g_statusBurstNextUs = nowUs + STATUS_FIRST_BURST_US;
    g_latchedRoomRaw = controlRoomFresh(millis()) ? g_fireflyRoomRaw : 0xFFFE;
    g_statusLeft = 0;
    g_initGroupActive = false;
    g_wakeBurstActive = false;
    g_liveSchedInit = true;
  }
  // OEM wake burst: whenever LIVE starts to send on a quiet 500k bus (GO LIVE,
  // wake from idle sleep, or after a bus hold clears), with no fresh heater
  // status in 2 s, send 0x60D flat out for 87 ms before normal traffic.
  // The heater knows nothing about the 250k side; it only sees the 500k bus.
  if (!g_wakeBurstActive) {
    const uint32_t startMs = millis();
    const bool busQuiet = (g_500kBusLastMs == 0) ||
                          ((startMs - g_500kBusLastMs) >= BUS_QUIET_MS);
    const bool burstRecent = (g_wakeBurstStartMs != 0) &&
                             ((startMs - g_wakeBurstStartMs) < BUS_QUIET_MS);
    if (busQuiet && !burstRecent && !heaterStatusHeard(startMs, BUS_QUIET_MS)) {
      g_wakeBurstActive = true;
      g_wakeBurstEndUs = micros() + LIVE_WAKE_BURST_US;
      g_wakeBurstSent = 0;
      g_wakeBurstStartMs = startMs;
      Serial.println("[LIVE] Quiet bus: start 87 ms 0x60D wake burst like OEM.");
      return;
    }
  }
  if (g_wakeBurstActive) {
    nowUs = micros();
    if (static_cast<int32_t>(nowUs - g_wakeBurstEndUs) < 0) {
      for (uint8_t guard = 0; guard < 16; guard++) {
        if (static_cast<int32_t>(micros() - g_wakeBurstEndUs) >= 0) break;
        if (!sendLiveWakeBurstFrame()) break;   // queue full: next loop
        g_wakeBurstSent++;
      }
      return;
    }
    // Burst time is over. Drop any frame that got no ACK so the driver does
    // not keep retrying it into the normal traffic.
    g_wakeBurstActive = false;
    if (g_fireflyTwaiReady) {
      twai_status_info_t st{};
      if (canCoreTwaiGetStatus(&st) == ESP_OK && st.msgs_to_tx > 0) {
        canCoreTwaiClearTx();
      }
    }
    Serial.printf("[LIVE] Wake burst done: %lu frames in %lu ms.\n",
                  static_cast<unsigned long>(g_wakeBurstSent),
                  static_cast<unsigned long>(millis() - g_wakeBurstStartMs));
    // OEM: right after the burst send the OFF group and first 0x65 burst,
    // then heartbeat 10 ms later and normal rhythm (next group ~120 ms later).
    nowUs = micros();
    sendLiveCommandGroup();
    g_liveHbNextUs = nowUs + 10000;
    g_liveCmdNextUs = nowUs + 120000;
    g_statusBurstNextUs = nowUs;   // fire the 065 burst at once
    g_statusLeft = 0;
    g_latchedRoomRaw = controlRoomFresh(millis()) ? g_fireflyRoomRaw : 0xFFFE;
    g_initGroupActive = false;
  }
  // If we fell far behind (pause, reset), resync instead of flooding.
  if (static_cast<int32_t>(nowUs - g_liveHbNextUs) > 300000) g_liveHbNextUs = nowUs;
  if (static_cast<int32_t>(nowUs - g_liveCmdNextUs) > 300000) g_liveCmdNextUs = nowUs + 10000;
  // GO LIVE full config set: 4 groups, 150 ms apart.
  const uint32_t nowMs = millis();
  if (g_bootBurstLeft > 0 && !g_initGroupActive &&
      static_cast<int32_t>(nowMs - g_bootBurstNextMs) >= 0) {
    g_bootBurstLeft--;
    g_bootBurstNextMs = nowMs + WAKE_GROUP_GAP_MS;
    liveStartInitGroup();
  }
  if (g_initGroupActive) sendLiveInitGroup();
  for (uint8_t guard = 0; guard < 4; guard++) {
    nowUs = micros();
    bool did = false;
    if (static_cast<int32_t>(nowUs - g_liveHbNextUs) >= 0) {
      sendLiveHeartbeat();
      g_liveHbNextUs += 100000;
      did = true;
    }
    nowUs = micros();
    if (static_cast<int32_t>(nowUs - g_liveCmdNextUs) >= 0) {
      sendLiveCommandGroup();
      g_liveCmdNextUs += 200000;
      did = true;
    }
    nowUs = micros();
    if (g_statusLeft > 0) {
      if (static_cast<int32_t>(nowUs - g_statusFrameNextUs) >= 0) {
        sendLiveStatusFrame();
        g_statusLeft--;
        g_statusFrameNextUs = nowUs + 150000;
        did = true;
      }
    } else if (static_cast<int32_t>(nowUs - g_statusBurstNextUs) >= 0) {
      g_statusSeq = (g_statusSeq >= 3) ? 1 : static_cast<uint8_t>(g_statusSeq + 1);
      // OEM updates the room word at burst time; 054 and 065 hold it after.
      g_latchedRoomRaw = controlRoomFresh(millis()) ? g_fireflyRoomRaw : 0xFFFE;
      g_statusLeft = 4;
      g_statusFrameNextUs = nowUs;
      g_statusBurstNextUs += static_cast<uint32_t>(STATUS_BURST_MS) * 1000UL;
      did = true;
    }
    if (!did) break;
  }
}

// ============================================================================
// OEM start heat test: listen first, then OEM start traffic (same frames and
// timing as the OEM captures; only setpoint and fake ambient change).
// ============================================================================
void fillOemHeartbeat(uint8_t hb[8]) {
  static const uint8_t base[8] = {0x0D, 0x10, 0x79, 0xAC, 0x0A, 0x20, 0x70, 0x00};
  memcpy(hb, base, 8);
  if (g_oemColdStart) {
    const uint32_t elapsed = millis() - g_oemTxStartMs;
    if (elapsed < HB_COLD_A_MS) {
      hb[1] = 0x10; hb[2] = 0x78;
    } else if (elapsed < HB_COLD_A_MS + HB_COLD_B_MS) {
      hb[1] = 0x11; hb[2] = 0x78;
    } else if (elapsed < HB_COLD_A_MS + HB_COLD_B_MS + HB_COLD_C_MS) {
      hb[1] = 0x11; hb[2] = 0x79;
    }
  }
}

bool sendOemWakeBurstFrame() {
  if (!g_fireflyTwaiReady) return false;
  uint8_t hb[8];
  fillOemHeartbeat(hb);
  twai_message_t m{};
  m.identifier = 0x60D;
  m.data_length_code = 8;
  m.flags = 0;
  memcpy(m.data, hb, 8);
  if (canCoreTwaiTransmit(&m, 0) != ESP_OK) return false;
  const uint32_t nowMs = millis();
  g_500kTxCount++;
  g_500kLastTxMs = nowMs;
  g_500kBusLastMs = nowMs;
  recordRecentTx(0x60D, 8, m.data, nowMs);
  return true;
}

void sendOemHeartbeatFrame() {
  uint8_t hb[8];
  fillOemHeartbeat(hb);
  sendLiveFrame(0x60D, hb, 8, "0x60D");
}

void sendOemCommandGroup() {
  static const uint8_t cfg_a[8] = {0x10, 0x27, 0, 0, 0, 0, 0, 0};
  static const uint8_t cfg_c[8] = {0x00, 0x00, 0xFE, 0xFF, 0xFE, 0xFF, 0, 0};
  const uint16_t spRaw = g_heatSetpointRaw;
  if (g_oemDsAmbientTest && ds18b20Fresh(millis())) {
    g_oemRoomRaw = g_ds18b20RoomRaw;   // live DS18B20 ambient update
  } else if (g_oemFfAmbientTest && controlRoomFresh(millis())) {
    g_oemRoomRaw = g_fireflyRoomRaw;   // live Firefly ambient update
  }
  const uint16_t room = g_oemRoomRaw != 0 ? g_oemRoomRaw : 0x0258;
  const uint8_t cmd[8] = {
      heaterFlag0(true), heaterFlag1(true),
      static_cast<uint8_t>(spRaw & 0xFF), static_cast<uint8_t>(spRaw >> 8),
      static_cast<uint8_t>(room & 0xFF), static_cast<uint8_t>(room >> 8), 0x00, 0x00};
  const uint32_t ids[4] = {0x54, 0x55, 0x56, 0x57};
  const uint8_t* datas[4] = {cmd, cfg_a, cfg_a, cfg_c};
  const char* labels[4] = {"0x54 HEAT", "0x55", "0x56", "0x57"};
  uint32_t t = micros();
  for (uint8_t i = 0; i < 4; i++) {
    waitUsUntil(t);
    sendLiveFrame(ids[i], datas[i], 8, labels[i]);
    t += 550;   // frames about 0.5 ms apart (OEM)
  }
}

void sendOemStatusFrame() {
  if (g_oemDsAmbientTest && ds18b20Fresh(millis())) {
    g_oemRoomRaw = g_ds18b20RoomRaw;   // live DS18B20 ambient update
  } else if (g_oemFfAmbientTest && controlRoomFresh(millis())) {
    g_oemRoomRaw = g_fireflyRoomRaw;   // live Firefly ambient update
  }
  const uint16_t room = g_oemRoomRaw != 0 ? g_oemRoomRaw : 0xFFFE;
  const uint8_t d[8] = {static_cast<uint8_t>(room & 0xFF),
                        static_cast<uint8_t>(room >> 8), g_oemStatusSeq,
                        0, 0, 0, 0, 0};
  sendLiveFrame(0x65, d, 8, "0x65");
}

void sendOemInitGroup(uint8_t group) {
  static const uint8_t starts[4] = {0, 5, 10, 14};
  static const uint8_t lens[4] = {5, 5, 4, 4};
  if (group >= 4) return;
  uint32_t t = micros();
  for (uint8_t i = 0; i < lens[group]; ++i) {
    waitUsUntil(t);
    const InitFrame& f = kInitBurst[starts[group] + i];
    sendLiveFrame(f.id, f.d, f.dlc, "init");
    t += 850;   // init burst frames about 0.85 ms apart (OEM)
  }
}

void startOemHeatTraffic(uint32_t now, bool silentBus) {
  g_oemTxStartMs = now;
  // A silent 2 s listen means the heater was asleep: use the OEM cold-start
  // heartbeat steps (10 78 ...), matching the proven oem_heat run.
  g_oemColdStart = silentBus || !(have_status &&
                     static_cast<int32_t>(now - last_status_ms) <= static_cast<int32_t>(HEATER_STALE_MS));
  g_oemRoomRaw = g_oemDsAmbientTest ? g_ds18b20RoomRaw
                : (g_oemFfAmbientTest ? g_fireflyRoomRaw : g_testRoomRaw);
  g_oemInitGroupIdx = 0;
  g_oemInitNextMs = now + LIVE_INIT_DELAY_MS;
  g_oemStatusLeft = 0;
  g_oemStatusSeq = 0;
  g_oemWakeBurstActive = false;
  run_started_ms = now;
  g_testTxStartMs = now;   // safety wake grace starts when test TX starts
  fan_confirmed = false;
  const uint32_t nowUs = micros();
  if (silentBus) {
    g_oemWakeBurstActive = true;
    g_oemWakeBurstEndUs = nowUs + LIVE_WAKE_BURST_US;
    g_oemWakeBurstStartMs = now;
    g_oemWakeBurstSent = 0;
    Serial.println("[OEM HEAT] Bus silent. Start 87 ms 0x60D wake burst like OEM.");
  } else {
    g_oemHbNextUs = nowUs;
    g_oemCmdNextUs = nowUs + 10000;
    g_oemStatusBurstNextUs = nowUs + STATUS_FIRST_BURST_US;
    Serial.println("[OEM HEAT] Bus active. Start OEM heartbeat/command rhythm, no wake burst.");
  }
}

void serviceOemHeat() {
  if (!g_oemHeatTest || phase != Phase::Running) return;
  const uint32_t now = millis();
  if (g_oemListenActive) {
    if (static_cast<int32_t>(now - g_oemListenEndMs) < 0) return;
    g_oemListenActive = false;
    const bool silentBus = (g_oemListenFrames == 0);
    const uint32_t elapsed = now - g_oemListenStartMs;
    Serial.printf("[OEM HEAT] Listen done: %lu 500k frames in %lu ms. %s\n",
                  static_cast<unsigned long>(g_oemListenFrames),
                  static_cast<unsigned long>(elapsed),
                  silentBus ? "Silent bus." : "Bus not silent.");
    if (g_oemFfAmbientTest || g_oemDsAmbientTest) {
      const bool ffOk = g_oemDsAmbientTest ? ds18b20Fresh(now)
                                           : (g_fireflyRoomValid && controlRoomFresh(now));
      Serial.printf("[OEM HEAT %s] %s ambient check: %s.\n",
                    g_oemDsAmbientTest ? "DS" : "FF",
                    g_oemDsAmbientTest ? "DS18B20" : "Firefly",
                    ffOk ? "available" : "NOT available");
      if (!ffOk) {
        char emsg[192];
        if (g_oemDsAmbientTest) {
          snprintf(emsg, sizeof(emsg), "%s did not start: no DS18B20 ambient is available. Check the sensor on D27 and try again.", oemTestLabel());
        } else {
          snprintf(emsg, sizeof(emsg), "%s did not start: no Firefly ambient is available. Check the 250k Firefly connection and try again.", oemTestLabel());
        }
        Serial.printf("[OEM HEAT] FAIL: %s\n", emsg);
        snprintf(g_testWarnMsg, sizeof(g_testWarnMsg), "%s", emsg);
        g_testWarnSeq++;
        setTestResult(g_oemTestCmd, false, "%s", emsg);
        setActionMsg(g_oemDsAmbientTest ? "OEM heat test failed: no DS18B20 ambient."
                                        : "OEM heat test failed: no Firefly ambient.");
        g_heatTestRunning = false;
        g_heatSetpointRaw = 0;
        g_oemHeatTest = false;
        g_oemListenActive = false;
        g_oemFfAmbientTest = false;
        g_oemDsAmbientTest = false;
        g_testTxStartMs = 0;
        g_oemWakeBurstActive = false;
        phase = Phase::Monitor;
        twaiResetToIdle();
        if (g_mcpConfigured) mcpResetToIdle();
        return;
      }
    }
    setTestResult(g_oemTestCmd, true,
                  "%s: listened %lu ms on 500k and heard %lu frames (%s). %s",
                  oemTestLabel(),
                  static_cast<unsigned long>(elapsed),
                  static_cast<unsigned long>(g_oemListenFrames),
                  silentBus ? "silent bus" : "bus active",
                  silentBus ? "Sending the 87 ms 0x60D wake burst first, like the OEM."
                            : "Starting OEM heartbeat and command rhythm, no wake burst.");
    startOemHeatTraffic(now, silentBus);
    return;
  }
  uint32_t nowUs = micros();
  if (g_oemWakeBurstActive) {
    if (static_cast<int32_t>(nowUs - g_oemWakeBurstEndUs) < 0) {
      if (!g_fireflyTwaiReady) { g_oemWakeBurstActive = false; return; }
      for (uint8_t guard = 0; guard < 16; guard++) {
        if (static_cast<int32_t>(micros() - g_oemWakeBurstEndUs) >= 0) break;
        if (!sendOemWakeBurstFrame()) break;
        g_oemWakeBurstSent++;
      }
      return;
    }
    g_oemWakeBurstActive = false;
    if (g_fireflyTwaiReady) {
      twai_status_info_t st{};
      if (canCoreTwaiGetStatus(&st) == ESP_OK && st.msgs_to_tx > 0) {
        canCoreTwaiClearTx();
      }
    }
    Serial.printf("[OEM HEAT] Wake burst done: %lu frames in %lu ms.\n",
                  static_cast<unsigned long>(g_oemWakeBurstSent),
                  static_cast<unsigned long>(millis() - g_oemWakeBurstStartMs));
    setTestResult(g_oemTestCmd, true,
                  "%s: wake burst sent %lu 0x60D frames in %lu ms. Sending OEM HEAT command groups now.",
                  oemTestLabel(),
                  static_cast<unsigned long>(g_oemWakeBurstSent),
                  static_cast<unsigned long>(millis() - g_oemWakeBurstStartMs));
    // OEM: right after the burst send the command group and first 0x65 burst,
    // then heartbeat 10 ms later and normal rhythm.
    nowUs = micros();
    sendOemCommandGroup();
    g_oemHbNextUs = nowUs + 10000;
    g_oemCmdNextUs = nowUs + 120000;
    g_oemStatusBurstNextUs = nowUs;
    g_oemStatusLeft = 0;
    return;
  }
  if (g_oemInitGroupIdx < 4 && static_cast<int32_t>(now - g_oemInitNextMs) >= 0) {
    sendOemInitGroup(g_oemInitGroupIdx++);
    g_oemInitNextMs = millis() + WAKE_GROUP_GAP_MS;
  }
  for (uint8_t guard = 0; guard < 4; guard++) {
    nowUs = micros();
    bool did = false;
    if (static_cast<int32_t>(nowUs - g_oemHbNextUs) >= 0) {
      sendOemHeartbeatFrame();
      g_oemHbNextUs += 100000;
      did = true;
    }
    nowUs = micros();
    if (static_cast<int32_t>(nowUs - g_oemCmdNextUs) >= 0) {
      sendOemCommandGroup();
      g_oemCmdNextUs += 200000;
      did = true;
    }
    nowUs = micros();
    if (g_oemStatusLeft > 0) {
      if (static_cast<int32_t>(nowUs - g_oemStatusFrameNextUs) >= 0) {
        sendOemStatusFrame();
        g_oemStatusLeft--;
        g_oemStatusFrameNextUs = nowUs + 150000;
        did = true;
      }
    } else if (static_cast<int32_t>(nowUs - g_oemStatusBurstNextUs) >= 0) {
      g_oemStatusSeq = (g_oemStatusSeq >= 3) ? 1 : static_cast<uint8_t>(g_oemStatusSeq + 1);
      g_oemStatusLeft = 4;
      g_oemStatusFrameNextUs = nowUs;
      g_oemStatusBurstNextUs += static_cast<uint32_t>(STATUS_BURST_MS) * 1000UL;
      did = true;
    }
    if (!did) break;
  }
  if (static_cast<int32_t>(nowUs - g_oemHbNextUs) > 300000) g_oemHbNextUs = nowUs;
  if (static_cast<int32_t>(nowUs - g_oemCmdNextUs) > 300000) g_oemCmdNextUs = nowUs + 10000;
}

void servicePeriodic(uint32_t now) {
  if (phase == Phase::Monitor) return;
  if (g_liveHold) return;
  if (g_forceOffActive) return;
  // OEM start heat test uses its own OEM microsecond scheduler only.
  if (g_oemHeatTest) return;

  // Non-LIVE heat test: quiet-bus wake burst first (same 87 ms shape as LIVE),
  // then the 4 config-set groups 150 ms apart from about 2 s after start.
  if (!g_liveMode && phase == Phase::Running && g_heatTestRunning) {
    if (serviceTestWakeBurst()) return;
    if (g_testInitGroupIdx < 4 && now >= g_testInitNextMs &&
        tx_count + 5 <= TX_QUEUE_SIZE) {
      queueTestInitGroup(g_testInitGroupIdx++);
      g_testInitNextMs = now + WAKE_GROUP_GAP_MS;
    }
  }

  // LIVE uses the OEM-like microsecond scheduler (serviceLiveTx). This block
  // only updates the HEAT/OFF decision; it does not queue frames.
  if (g_liveMode && phase == Phase::Running && !g_heatTestRunning) {
    uint16_t spRaw = 0;
    uint16_t roomRaw = 0;
    const bool wantHeat = !g_wakeActive && liveBridgeWantsHeat(now, &spRaw, &roomRaw);
    if (wantHeat) {
      if (!g_liveHeatOn) {
        if ((now - g_liveOffSinceMs) >= MIN_OFF_DWELL_MS && canMakeControlChange(now)) {
          g_liveHeatOn = true;
          recordControlChange(now);
          Serial.printf("[BRIDGE] HEAT ON setpoint=%u F spRaw=%u roomRaw=%u\n",
                        g_activeSetpointF != 0 ? g_activeSetpointF : g_fireflySetpointF, spRaw, roomRaw);
        }
      }
    } else if (g_liveHeatOn) {
      g_liveHeatOn = false;
      g_liveOffSinceMs = now;
      Serial.println("[BRIDGE] HEAT OFF (Firefly OFF / cooling / stale / setpoint hold)");
    }
    return;
  }

  if (now - last_heartbeat_ms >= HEARTBEAT_MS) {
    last_heartbeat_ms = now;
    queueHeartbeat();
  }
  if (now - last_command_ms >= COMMAND_MS) {
    last_command_ms = now;
    bool heat = false;
    uint16_t spRaw = 0;
    uint16_t roomRaw = 0;
    if (phase == Phase::Running && g_liveMode && !g_heatTestRunning) {
      // While waking a silent heater, keep sending OFF like the OEM, never HEAT.
      const bool wantHeat = !g_wakeActive && liveBridgeWantsHeat(now, &spRaw, &roomRaw);
      if (wantHeat) {
        if (!g_liveHeatOn) {
          if ((now - g_liveOffSinceMs) >= MIN_OFF_DWELL_MS && canMakeControlChange(now)) {
            g_liveHeatOn = true;
            recordControlChange(now);
            Serial.printf("[BRIDGE] HEAT ON setpoint=%u F spRaw=%u roomRaw=%u\n",
                          g_activeSetpointF != 0 ? g_activeSetpointF : g_fireflySetpointF, spRaw, roomRaw);
          }
        }
      } else if (g_liveHeatOn) {
        g_liveHeatOn = false;
        g_liveOffSinceMs = now;
        Serial.println("[BRIDGE] HEAT OFF (Firefly OFF / cooling / stale / setpoint hold)");
      }
      heat = g_liveHeatOn;
    } else {
      heat = (phase == Phase::Running);
      spRaw = heat ? g_heatSetpointRaw : 0;
      roomRaw = heat ? g_testRoomRaw : 0;
    }
    if (heat) queueCommandGroup(true, spRaw, roomRaw);
    else queueCommandGroup(false, 0, 0);
  }
  if (phase == Phase::Running) {
    if (burst_index == 0 && now - last_burst_ms >= STATUS_BURST_MS) {
      last_burst_ms = now;
      last_burst_frame_ms = now - STATUS_FRAME_GAP_MS;
      burst_index = 1;
      g_statusSeq = (g_statusSeq >= 3) ? 1 : static_cast<uint8_t>(g_statusSeq + 1);
    }
    if (burst_index > 0 && now - last_burst_frame_ms >= STATUS_FRAME_GAP_MS) {
      last_burst_frame_ms = now;
      // OEM status burst: 4 identical frames, 150 ms apart. Payload is
      // roomLo, roomHi, sequence (1..3, constant within one burst).
      const uint16_t room = controlRoomFresh(now) ? g_fireflyRoomRaw : 0xFFFE;
      const uint8_t d[8] = {static_cast<uint8_t>(room & 0xFF),
                            static_cast<uint8_t>(room >> 8), g_statusSeq,
                            0, 0, 0, 0, 0};
      enqueue(0x65, d, 8, "0x65");
      if (++burst_index > 4) {
        burst_index = 0;
        status_counter++;
      }
    }
  }
}

void startPendingLive();
void serviceLiveHeatFailure(uint32_t now);

void serviceSafety(uint32_t now) {
  if (phase == Phase::Hello && now - run_started_ms >= 20000) {
    Serial.println("HELLO finished; monitoring only.");
    clearTxQueue();
    phase = Phase::Monitor;
    twaiResetToIdle();
  } else if (phase == Phase::Running) {
    // OEM start heat listens first with no TX; heater checks start after it.
    if (g_heatTestRunning && g_oemListenActive) return;
    const char* reason = nullptr;
    if (g_liveMode && !g_heatTestRunning) {
      // LIVE: missing 250k/500k data is a WAIT state (serviceLiveIssues holds
      // TX), not a stop. A heater start failure or heater fault is handled by
      // serviceLiveHeatFailure(): wait, then set Firefly heat OFF and stay LIVE.
      serviceLiveHeatFailure(now);
    } else if (!heaterFresh(now) &&
               !(g_heatTestRunning && g_testTxStartMs != 0 &&
                 (now - g_testTxStartMs) < TEST_HEAT_WAKE_GRACE_MS)) {
      reason = "heater status/heartbeat lost";
    } else if (isHeaterFaultNow()) {
      reason = "heater reported a fault";
    } else if (g_heatTestRunning && g_oemDsAmbientTest && !ds18b20Fresh(now)) {
      reason = "DS18B20 ambient missing";
      snprintf(g_testWarnMsg, sizeof(g_testWarnMsg),
               "Test HEAT stopped: the DS18B20 ambient reading is missing (15 s). The bridge sent OFF until the heater is idle.");
      g_testWarnSeq++;
      logError(ERR_TEST_ROOM_LOST, "Test heat: DS18B20 ambient lost");
    } else if (g_heatTestRunning && !g_oemDsAmbientTest && (g_oemFfAmbientTest || !g_fakeAmbientActive) &&
               (!g_fireflyRoomValid || (now - g_fireflyRoomRxMs) >= TEST_HEAT_ROOM_LOST_MS)) {
      reason = "Firefly room ambient missing (about 3 frames in a row)";
      snprintf(g_testWarnMsg, sizeof(g_testWarnMsg),
               "Test HEAT stopped: Firefly room ambient frames are missing (about 3 in a row, 15 s). The bridge sent OFF until the heater is idle.");
      g_testWarnSeq++;
      logError(ERR_TEST_ROOM_LOST, "Test heat: room ambient lost");
    } else if (!fan_confirmed && now - run_started_ms >= 90000) {
      reason = "heater did not report HEATING within 90 s";
    }
    if (reason != nullptr) beginStopping(reason);
  } else if (phase == Phase::Stopping) {
    // Plain IDLE per heater_control_core plainIdle(): state 0x03, substate 0x00, fault 0x00.
    bool idle = heater_state == 0x03 && heater_substate == 0 && heater_fault == 0;
    if (heaterFresh(now) && idle && now - stop_started_ms > 1000) {
      Serial.printf("Heater is IDLE again after %lu ms. Monitoring only.\n",
                    static_cast<unsigned long>(now - stop_started_ms));
      clearTxQueue();
      phase = Phase::Monitor;
      twaiResetToIdle();
      if (g_pendingLiveAfterTestStop) startPendingLive();
      else if (g_heaterFaultLockout) setActionMsg("Heater fault stop done. Bridge closed. GO LIVE to retry, or reset.");
    } else if (now - stop_started_ms >= OFF_WAIT_MAX_MS) {
      Serial.println("WARN: heater did not return to IDLE in 420 s (7 min); monitoring only.");
      clearTxQueue();
      phase = Phase::Monitor;
      twaiResetToIdle();
      if (g_pendingLiveAfterTestStop) startPendingLive();
      else if (g_heaterFaultLockout) setActionMsg("Heater fault stop timeout. Bridge closed. GO LIVE to retry, or reset.");
    }
  }
}

bool heaterFresh(uint32_t now) {
  return have_status &&
         static_cast<int32_t>(now - last_status_ms) < static_cast<int32_t>(HEATER_STALE_MS) &&
         static_cast<int32_t>(now - last_alive_ms) < static_cast<int32_t>(HEATER_STALE_MS);
}

// Heard a fresh heater STATUS frame (0x2C4) within windowMs. A 0x625-only
// cold-boot flood is not a wake answer (round 1 capture 1259).
bool heaterStatusHeard(uint32_t now, uint32_t windowMs) {
  return have_status &&
         static_cast<int32_t>(now - last_status_ms) <= static_cast<int32_t>(windowMs);
}

bool heaterLastPlainIdle() {
  return g_lastHeaterState == 0x03 && g_lastHeaterSub == 0x00;
}

// Fault value 4 in plain idle is the power-up lock, not a real fault.
bool isHeaterFaultNow() {
  if (heater_state == 0x0B) return true;
  if (heater_fault == 0) return false;
  if (heater_state == 0x03 && heater_substate == 0x00 && heater_fault == 0x04) return false;
  return true;
}

bool heaterLockedIdle() {
  return heater_state == 0x03 && heater_substate == 0x00 && heater_fault == 0x04;
}

// Send the proven Firefly panel-style heat OFF frame on the 250k bus.
// ID 0x19FEF99B (DGN 1FEF9, SA 0x9B), data 81 FF FF FF FF FF FF 01.
// This is the only 250k frame the bridge sends in normal firmware, and only
// after a LIVE heater failure.
bool sendFireflyHeatOff() {
  if (!g_mcpConfigured || can == nullptr) {
    Serial.println("[FF UI] FAIL: MCP2515 not configured; cannot send Firefly heat OFF.");
    return false;
  }
  static const uint8_t payload[8] = {0x81, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01};
  for (uint8_t attempt = 0; attempt < 3; ++attempt) {
    can_frame tx = {};
    tx.can_id = 0x19FEF99BUL | CAN_EFF_FLAG;
    tx.can_dlc = 8;
    memcpy(tx.data, payload, 8);
    const bool r = canCoreMcpSendFrame(&tx, pdMS_TO_TICKS(50));
    if (r) {
      g_ffHeatOffLastMs = millis();
      g_ffHeatOffCount++;
      Serial.println("[FF UI] Sent Firefly heat OFF (panel frame 1FEF9: 81 FF FF FF FF FF FF 01).");
      return true;
    }
    delay(2);
  }
  Serial.println("[FF UI] FAIL: could not send Firefly heat OFF frame (MCP2515 TX busy/error).");
  return false;
}

void resetLiveHeatAttempt() {
  g_liveHeatAttemptStartMs = 0;
  g_liveHeatAttemptHeating = false;
  g_liveHeatFaultSinceMs = 0;
  g_liveHeatLostSinceMs = 0;
}

// LIVE heater failure: stop HEAT, send Firefly UI heat OFF, log errors, and
// block a new Firefly HEAT for 30 s. LIVE stays on. After 30 s a new Firefly
// HEAT request is treated as a brand-new attempt and gets a full start window.
void failLiveHeatRequest(uint32_t now, uint16_t errId, const char* logDetail, const char* why) {
  const bool sent = sendFireflyHeatOff();
  g_liveHeatOn = false;
  g_liveOffSinceMs = now;
  g_heatBlockUntilMs = now + FF_HEAT_OFF_RETRY_MS;
  resetLiveHeatAttempt();
  g_offHoldActive = false;
  g_holdPrevMode = RVC_MODE_OFF;
  g_setpointHoldActive = false;
  logError(errId, logDetail);
  logError(ERR_FF_HEAT_OFF, sent ? "FF heat OFF sent" : "FF heat OFF TX failed");
  Serial.printf("[LIVE] HEATER FAIL: %s. Firefly heat OFF %s. New Firefly HEAT allowed in %lu s.\n",
                why, sent ? "sent" : "FAILED",
                static_cast<unsigned long>(FF_HEAT_OFF_RETRY_MS / 1000));
  setActionMsg(sent ? "Heater failed: Firefly heat OFF sent. Retry after 30 s."
                    : "Heater failed: Firefly heat OFF TX failed. Retry after 30 s.");
}

// Watch each LIVE Firefly HEAT request. Wait through heater start attempts
// (up to 4 min without HEATING). A lasting fault (15 s) also ends the request.
// Normal setpoint idle is not a failure. Once HEATING is seen, only a fault or
// a 4 min heater status loss ends it.
void serviceLiveHeatFailure(uint32_t now) {
  if (!g_liveMode || phase != Phase::Running || g_heatTestRunning ||
      g_forceOffActive || g_liveHold) {
    resetLiveHeatAttempt();
    return;
  }
  uint16_t spRaw = 0;
  uint16_t roomRaw = 0;
  if (!liveBridgeWantsHeat(now, &spRaw, &roomRaw)) {
    resetLiveHeatAttempt();
    return;
  }
  if (g_liveHeatAttemptStartMs == 0) {
    g_liveHeatAttemptStartMs = now;
    g_liveHeatAttemptHeating = false;
    g_liveHeatFaultSinceMs = 0;
    g_liveHeatLostSinceMs = 0;
    Serial.println("[LIVE] Heat attempt watch started: waiting for heater HEATING.");
  }
  if (heaterFresh(now) && heater_state == 0x09) g_liveHeatAttemptHeating = true;
  // Fault must last 15 s. A short fault can clear and the heater can retry.
  if (heaterFresh(now) && isHeaterFaultNow()) {
    if (g_liveHeatFaultSinceMs == 0) {
      g_liveHeatFaultSinceMs = now;
      Serial.printf("[LIVE] Heater fault seen (state=0x%02X sub=0x%02X fault=0x%02X); waiting %lu s.\n",
                    heater_state, heater_substate, heater_fault,
                    static_cast<unsigned long>(LIVE_HEATER_FAULT_GRACE_MS / 1000));
    }
    if ((now - g_liveHeatFaultSinceMs) >= LIVE_HEATER_FAULT_GRACE_MS) {
      failLiveHeatRequest(now, ERR_HEATER_FAULT, "LIVE heater fault; FF off",
                          "heater fault did not clear");
      return;
    }
  } else {
    g_liveHeatFaultSinceMs = 0;
  }
  if (!g_liveHeatAttemptHeating &&
      (now - g_liveHeatAttemptStartMs) >= LIVE_HEAT_START_TIMEOUT_MS) {
    failLiveHeatRequest(now, ERR_HEATER_START_FAIL, "No HEATING 4 min; FF off",
                        "heater did not reach HEATING in 4 min");
    return;
  }
  if (g_liveHeatAttemptHeating && !heaterFresh(now)) {
    if (g_liveHeatLostSinceMs == 0) g_liveHeatLostSinceMs = now;
    if ((now - g_liveHeatLostSinceMs) >= LIVE_HEATER_LOST_TIMEOUT_MS) {
      failLiveHeatRequest(now, ERR_HEATER_START_FAIL, "Heater lost 4 min; FF off",
                          "heater stopped answering for 4 min");
      return;
    }
  } else {
    g_liveHeatLostSinceMs = 0;
  }
}

// One of the 4 config-set groups (5, 5, 4, 4 frames) for the non-LIVE
// heat test. Groups are 150 ms apart, starting about 2 s after test start.
void queueTestInitGroup(uint8_t group) {
  static const uint8_t starts[4] = {0, 5, 10, 14};
  static const uint8_t lens[4] = {5, 5, 4, 4};
  if (group >= 4) return;
  for (uint8_t i = 0; i < lens[group]; ++i) {
    const InitFrame& f = kInitBurst[starts[group] + i];
    enqueue(f.id, f.d, f.dlc, "init");
  }
}

// Start traffic for a non-LIVE heat test. Clears the queue, arms the 4
// config-set groups (about 2 s later), and starts the 87 ms quiet-bus wake
// burst when the bus is quiet and no fresh 0x2C4 was heard in 2 s.
void startTestHeaterTraffic(uint32_t now) {
  clearTxQueue();
  g_testInitGroupIdx = 0;
  g_testInitNextMs = now + LIVE_INIT_DELAY_MS;
  g_testTxStartMs = now;
  g_testWakeBurstActive = false;
  const bool busQuiet = (g_500kBusLastMs == 0) ||
                        ((now - g_500kBusLastMs) >= BUS_QUIET_MS);
  const bool burstRecent = (g_testWakeBurstStartMs != 0) &&
                           ((now - g_testWakeBurstStartMs) < BUS_QUIET_MS);
  if (busQuiet && !burstRecent && !heaterStatusHeard(now, BUS_QUIET_MS)) {
    g_testWakeBurstActive = true;
    g_testWakeBurstEndUs = micros() + LIVE_WAKE_BURST_US;
    g_testWakeBurstStartMs = now;
    g_testWakeBurstSent = 0;
    Serial.println("[TEST] Quiet bus: start 87 ms 0x60D wake burst like OEM.");
  }
}

// Common setup for all 500k heat tests. It uses the proven OEM start routine:
// listen 2 s on 500k, quiet-bus 87 ms 0x60D wake burst, microsecond OEM
// scheduler, OEM heartbeat/command/status frames, and the 4 config groups.
// cmdName selects the result label (test_heat, oem_heat, oem_heat_ff);
// useFfAmbient=true forwards live Firefly room temp, false uses fake ambient.
void beginOemHeatRun(const char* cmdName, uint16_t spF, bool useFfAmbient, bool useDsAmbient) {
  const uint32_t cmdNow = millis();
  snprintf(g_oemTestCmd, sizeof(g_oemTestCmd), "%s", cmdName);
  g_oemFfAmbientTest = useFfAmbient;
  g_oemDsAmbientTest = useDsAmbient;
  g_heatSetpointF = spF;
  g_heatSetpointRaw = fahrenheitToHeaterSetpointRaw(spF);
  g_testRoomRaw = useDsAmbient ? g_ds18b20RoomRaw
                : (useFfAmbient ? g_fireflyRoomRaw : fahrenheitToHeaterRaw(g_fakeAmbientF));
  g_mcpTestActive = false;
  g_mcpListening = false;
  g_mcpFiltered = false;
  g_testWakeBurstActive = false;
  g_testInitGroupIdx = 0;
  g_testTxStartMs = 0;
  clearTxQueue();
  g_heatTestRunning = true;
  g_oemHeatTest = true;
  g_oemListenActive = true;
  g_oemListenStartMs = cmdNow;
  g_oemListenEndMs = cmdNow + OEM_LISTEN_MS;
  g_oemListenFrames = 0;
  g_oemWakeBurstActive = false;
  g_oemInitGroupIdx = 0;
  g_oemStatusLeft = 0;
  g_oemStatusSeq = 0;
  g_oemRoomRaw = 0;
  run_started_ms = cmdNow;
  fan_confirmed = false;
  phase = Phase::Running;
  g_phase = BridgePhase::STEP_LIVE_TEST;
}

bool mcpStartHello() {
  uint32_t now = millis();
  if (phase != Phase::Monitor) {
    Serial.println("REFUSED: a run is already in progress.");
    return false;
  }
  Serial.println("HELLO: init burst + heartbeat + IDLE command for 20 s.");
  clearTxQueue();
  run_started_ms = now;
  last_heartbeat_ms = now - HEARTBEAT_MS;
  last_command_ms = now - COMMAND_MS;
  queueInitBurst();
  phase = Phase::Hello;
  return true;
}

bool mcpStartHeat() {
  const uint32_t now = millis();
  if (phase != Phase::Monitor && phase != Phase::Hello) {
    Serial.println("REFUSED: a run is already in progress.");
    return false;
  }
  // Same manual-test rule as Test Live HEAT: bridge rules do not block it.
  // Use fake ambient if set, else fresh Firefly room ambient.
  if (!g_fakeAmbientActive && !controlRoomFresh(now)) {
    Serial.println("REFUSED: Firefly ambient temp not fresh on 250k bus (or set AMBIENT).");
    return false;
  }
  if (!setpointInRange(static_cast<int>(g_fireflySetpointF))) {
    Serial.println("REFUSED: setpoint is outside the OEM controller range 41-100 F.");
    return false;
  }
  const bool useFfAmbient = !g_fakeAmbientActive;
  Serial.printf("Starting HEAT run at %u F with OEM start sequence (listen 2 s first).\n",
                g_fireflySetpointF);
  beginOemHeatRun("test_heat", g_fireflySetpointF, useFfAmbient, false);
  setTestResult("test_heat", true,
                "Heat test started at %u F with %s ambient. Listening 2 s on 500k, then sending the OEM start sequence. It runs until OFF, STOP_BRIDGE, or a safety stop.",
                static_cast<unsigned>(g_heatSetpointF),
                useFfAmbient ? "Firefly" : "fake");
  return true;
}

// Drop Firefly data from before GO LIVE. The Firefly repeats thermostat and
// ambient frames while connected, so LIVE must wait for new frames. Old mode,
// setpoint or room values must never start heat in a new LIVE run.
void clearFireflyLiveData() {
  g_fireflyDesiredMode = RVC_MODE_OFF;
  g_thermostatValid = false;
  g_lastThermostatRxMs = 0;
  g_hasFireflySetpoint = false;
  g_setpointRxMs = 0;
  g_fireflyRequestedSetpointValid = false;
  g_fireflyRoomValid = false;
  g_fireflyRoomRxMs = 0;
  g_activeSetpointF = 0;
  g_pendingSetpointF = 0;
  g_setpointHoldActive = false;
  g_offHoldActive = false;
  g_holdPrevMode = RVC_MODE_OFF;
}

void startLiveRun(bool restored) {
  uint32_t now = millis();
  clearTxQueue();
  g_liveHeatOn = false;
  g_liveOffSinceMs = now;
  g_heatTestRunning = false;
  g_heatSetpointRaw = 0;
  g_listen500Active = false;
  run_started_ms = now;
  g_liveHold = false;
  g_issue250 = false;
  g_issue500 = false;
  g_issue250Msg[0] = '\0';
  g_issue500Msg[0] = '\0';
  g_wakeActive = false;
  g_forceOffActive = false;
  g_heatBlockUntilMs = 0;
  resetLiveHeatAttempt();
  g_otherCtrlLastMs = 0;
  g_bootBurstLeft = 4;
  g_bootBurstNextMs = now + LIVE_INIT_DELAY_MS;
  g_liveSchedInit = false;
  g_initGroupActive = false;
  g_liveSleeping = false;
  g_liveIdleSinceMs = now;
  g_liveColdStart = !heaterStatusHeard(now, HEATER_STALE_MS);
  g_cmdRunLatch = false;
  g_live250AcceptAllActive = false;
  g_live250AcceptAllStartMs = 0;
  g_live250NextTestMs = 0;
  g_live250AnySeen = false;
  g_250StopHeat = false;
  clearFireflyLiveData();
  g_lastMcpRetryMs = now;
  g_lastTwaiRetryMs = now;
  last_heartbeat_ms = now - HEARTBEAT_MS;
  last_command_ms = now - COMMAND_MS;
  last_burst_ms = now - STATUS_BURST_MS + 1000;
  burst_index = 0;
  status_counter = 0x0269;
  fan_confirmed = false;
  g_liveStartMs = now;
  // Full config set is sent by serviceLiveTx: 4 groups, 150 ms apart, about 2 s after GO LIVE.
  phase = Phase::Running;
  g_liveMode = true;
  g_phase = BridgePhase::LIVE;
  g_pendingLiveAfterTestStop = false;
  g_bussesConfirmed = (g_250kRxCount > 0);
  if (!restored) saveLiveState(true);
  Serial.printf("GO LIVE active — continuous bridge TX enabled on 500k heater bus.%s\n",
                restored ? " (restored from NVS)" : "");
}

// Pending LIVE after a heat test stop: the stop sequence ended (heater idle
// or 7 min limit), so bring LIVE up like a normal GO LIVE.
void startPendingLive() {
  g_pendingLiveAfterTestStop = false;
  uint32_t now = millis();
  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
  if (mcpInitAny(true)) {
    Serial.println("MCP2515 ready on 250k Firefly bus (NORMAL, accept-all; software filter in CAN core).");
  } else {
    mcpResetToIdle();
          Serial.println("MCP2515 init failed on pending GO LIVE; LIVE will wait and retry.");
    logError(ERR_MCP_INIT, "MCP2515 init failed");
  }
  twaiResetToIdle();
  g_simCoolingTest = false;
  g_mcpTestActive = false;
  g_mcpListening = false;
  g_mcpFiltered = false;
  g_heatTestRunning = false;
  g_heatSetpointRaw = 0;
  phase = Phase::Monitor;
  startLiveRun(false);
  Serial.println("[LIVE] Pending LIVE started after heat test stop.");
  setActionMsg("LIVE active after test stop. Bridge page open; tests are disabled.");
}

void mcpStop() {
  if (phase == Phase::Hello) {
    clearTxQueue();
    phase = Phase::Monitor;
    twaiResetToIdle();
    Serial.println("HELLO stopped.");
  } else if (phase == Phase::Running) {
    beginStopping("operator request");
  } else {
    Serial.println("No run in progress.");
  }
}

void printStatus() {
  uint32_t now = millis();
  twai_status_info_t twaiStatus{};
  uint32_t twaiMiss = 0;
  uint32_t twaiErr = 0;
  if (g_fireflyTwaiReady && canCoreTwaiGetStatus(&twaiStatus) == ESP_OK) {
    twaiMiss = twaiStatus.rx_missed_count;
    twaiErr = twaiStatus.bus_error_count;
  }
  Serial.printf("STATUS phase=%s mcpPhase=%s live=%d bussesOk=%d rx250=%lu rx500=%lu tx500=%lu txFailed=%lu rxOverflows=%lu twaiMiss=%lu twaiErr=%lu noAckSeq=%lu\n",
                phaseText(g_phase), mcpPhaseName(),
                g_liveMode ? 1 : 0, g_bussesConfirmed ? 1 : 0,
                static_cast<unsigned long>(g_250kRxCount),
                static_cast<unsigned long>(g_500kRxCount),
                static_cast<unsigned long>(g_500kTxCount),
                static_cast<unsigned long>(g_txFailedCount),
                static_cast<unsigned long>(rx_overflows),
                static_cast<unsigned long>(twaiMiss),
                static_cast<unsigned long>(twaiErr),
                static_cast<unsigned long>(g_noAckSeq));
  const uint16_t ffSpReq = g_fireflyRequestedSetpointValid ? g_fireflyRequestedSetpointF : g_fireflySetpointF;
  const int ffSpOor = (g_hasFireflySetpoint && g_fireflyRequestedSetpointValid &&
                       g_fireflyRequestedSetpointF != g_fireflySetpointF) ? 1 : 0;
  Serial.printf("STATUS ffMode=%s ffSpF=%u ffSpReq=%u ffSpOor=%d livePending=%d liveSleep=%d testWarnSeq=%lu mcpListening=%d mcpFiltered=%d roomFresh=%d roomF=%.1f last250kId=0x%05X cool=%d coolSim=%d errTotal=%lu errRep=%lu\n",
                modeText(g_fireflyDesiredMode), g_fireflySetpointF, ffSpReq, ffSpOor,
                g_pendingLiveAfterTestStop ? 1 : 0, g_liveSleeping ? 1 : 0,
                static_cast<unsigned long>(g_testWarnSeq),
                g_mcpListening ? 1 : 0, g_mcpFiltered ? 1 : 0,
                controlRoomFresh(now) ? 1 : 0,
                g_fireflyRoomValid ? (static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f) * 9.0f / 5.0f + 32.0f : -1.0f,
                g_250kLastId,
                isCoolingActive(now) ? 1 : 0, g_simCoolingTest ? 1 : 0,
                static_cast<unsigned long>(g_totalErrorCount),
                static_cast<unsigned long>(g_lastErrRepeatCount));
  Serial.printf("STATUS heaterState=0x%02X heaterFault=0x%02X fanConfirmed=%s faultLockout=%d notifyBlinks=%u\n",
                heater_state, heater_fault, fan_confirmed ? "yes" : "no",
                g_heaterFaultLockout ? 1 : 0, static_cast<unsigned>(g_notifyBlinks));
  auto ageText = [&](bool valid, uint32_t ts) -> long {
    if (!valid || ts == 0) return -1;
    return static_cast<long>(now - ts);
  };
  Serial.printf("STATUS agesMs thermostat=%ld setpoint=%ld room=%ld rx250=%ld heaterStatus=%ld heaterAlive=%ld rx500=%ld tx500=%ld\n",
                ageText(g_thermostatValid, g_lastThermostatRxMs),
                ageText(g_hasFireflySetpoint, g_setpointRxMs),
                ageText(g_fireflyRoomValid, g_fireflyRoomRxMs),
                ageText(true, g_250kLastRxMs),
                ageText(have_status, last_status_ms),
                ageText(true, last_alive_ms),
                ageText(true, g_500kLastRxMs),
                ageText(true, g_500kLastTxMs));
  Serial.printf("STATUS lastAction=%s\n", g_lastActionMsg);
}

// ============================================================================
// MCP2515 (250k Firefly listen-only) functions
// ============================================================================
MCP2515* mcpObjAt(uint32_t clock) {
  if (clock == 100000) return &can100k;
  if (clock == 500000) return &can500k;
  if (clock == 1000000) return &can1M;
  if (clock == 10000000) return &can10M;
  return nullptr;
}

uint32_t mcpClockOf(MCP2515& obj) {
  if (&obj == &can100k) return 100000;
  if (&obj == &can500k) return 500000;
  if (&obj == &can1M) return 1000000;
  if (&obj == &can10M) return 10000000;
  return 0;
}

const char* mcpErrorName(MCP2515::ERROR e);
uint8_t readMcp2515Register(uint8_t address, uint32_t clock);
void writeMcp2515Register(uint8_t address, uint8_t value, uint32_t clock);
bool mcpInitOn(MCP2515& dev, bool filtered);

// 29-bit ID register layout (MCP2515 datasheet 4.5):
//   SIDH = ID[28:21], SIDL[7:5] = ID[20:18], SIDL[1:0] = ID[17:16],
//   EID8 = ID[15:8], EID0 = ID[7:0]. SIDL bit 3 (EXIDE) = 1 makes the
//   filter apply to extended frames only.
// RV-C 29-bit ID = priority[28:26] | DGN[25:8] | SA[7:0].
// Mask 0x03FFFF00 compares the 18 DGN bits only. Filter word = DGN << 8,
// so any priority and any source address match.
static void mcpIdRegs(bool ext, uint32_t id, uint8_t out[4]) {
  uint16_t canid = static_cast<uint16_t>(id & 0xFFFFUL);
  if (ext) {
    out[3] = static_cast<uint8_t>(canid & 0xFF);
    out[2] = static_cast<uint8_t>(canid >> 8);
    canid = static_cast<uint16_t>(id >> 16);
    out[1] = static_cast<uint8_t>((canid & 0x03) | ((canid & 0x1C) << 3) | 0x08);
    out[0] = static_cast<uint8_t>(canid >> 5);
  } else {
    out[0] = static_cast<uint8_t>(canid >> 3);
    out[1] = static_cast<uint8_t>((canid & 0x07) << 5);
    out[2] = 0;
    out[3] = 0;
  }
}

// Mask registers have no EXIDE bit: RXMnSIDL bits 4:2 are unimplemented.
static void mcpMaskRegs(uint32_t id, uint8_t out[4]) {
  out[0] = static_cast<uint8_t>((id >> 21) & 0xFF);
  out[1] = static_cast<uint8_t>((((id >> 18) & 0x07) << 5) | ((id >> 16) & 0x03));
  out[2] = static_cast<uint8_t>((id >> 8) & 0xFF);
  out[3] = static_cast<uint8_t>(id & 0xFF);
}

// Six DGNs cover both the real capture and the older assumed layout.
// 1FFE2 = THERMOSTAT_STATUS_1, 1FF9C = THERMOSTAT_AMBIENT_STATUS,
// 1FEF9 = THERMOSTAT_COMMAND_1 (real capture). 1FFE0 = legacy ambient /
// RV-C AIR_CONDITIONER_COMMAND, 1FFE3 = FURNACE_COMMAND, 1FFF9 = legacy AC.
static const uint32_t FIREFLY_FILTER_DGNS[6] = {
    0x1FFE2UL, 0x1FF9CUL, 0x1FEF9UL, 0x1FFE0UL, 0x1FFE3UL, 0x1FFF9UL
};
static const uint32_t FIREFLY_FILTER_MASK = 0x03FFFF00UL;

// Program both masks and all six filters in Configuration mode, then verify
// every byte by readback. IMPORTANT: filters work only in NORMAL mode. In
// Listen-Only mode the MCP2515 receives every valid and invalid message
// regardless of filters and masks (datasheet section 10.3).
static void mcpDiagAppend(char* buf, size_t size, const char* fmt, ...) {
  if (buf == nullptr || size == 0) return;
  size_t len = strlen(buf);
  if (len + 1 >= size) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf + len, size - len, fmt, ap);
  va_end(ap);
}

static bool setMcpFilterConfig(MCP2515& dev, uint32_t clock, bool filtered,
                               char* diag, size_t diagSize) {
  MCP2515::ERROR r = dev.setConfigMode();
  if (r != MCP2515::ERROR_OK) {
    mcpDiagAppend(diag, diagSize, "[MCP FILTER] setConfigMode FAIL (%s) CANSTAT=0x%02X\n",
                  mcpErrorName(r), readMcp2515Register(0x0E, clock));
    return false;
  }

  bool ok = true;
  if (filtered) {
    ok = (dev.setFilterMask(MCP2515::MASK0, true, FIREFLY_FILTER_MASK) == MCP2515::ERROR_OK) && ok;
    ok = (dev.setFilterMask(MCP2515::MASK1, true, FIREFLY_FILTER_MASK) == MCP2515::ERROR_OK) && ok;
    for (uint8_t i = 0; i < 6; i++) {
      ok = (dev.setFilter(static_cast<MCP2515::RXF>(i), true, FIREFLY_FILTER_DGNS[i] << 8) == MCP2515::ERROR_OK) && ok;
    }
  } else {
    // Accept-all: masks are zero (ID bits ignored). RXF1 is the extended
    // filter; the other five accept standard frames.
    ok = (dev.setFilterMask(MCP2515::MASK0, false, 0) == MCP2515::ERROR_OK) && ok;
    ok = (dev.setFilterMask(MCP2515::MASK1, false, 0) == MCP2515::ERROR_OK) && ok;
    for (uint8_t i = 0; i < 6; i++) {
      ok = (dev.setFilter(static_cast<MCP2515::RXF>(i), i == 1, 0) == MCP2515::ERROR_OK) && ok;
    }
  }

  // Read back while still in Configuration mode. Filter/mask registers read
  // 0x00 in every other mode (datasheet 4.5.5).
  uint8_t stat = readMcp2515Register(0x0E, clock);
  const bool inConfig = ((stat & 0xE0) == 0x80);
  bool match = ok && inConfig;
  const uint8_t filterAddr[6] = {0x00, 0x04, 0x08, 0x10, 0x14, 0x18};
  const uint8_t maskAddr[2] = {0x20, 0x24};

  for (uint8_t m = 0; m < 2; m++) {
    uint8_t expected[4];
    if (filtered) mcpMaskRegs(FIREFLY_FILTER_MASK, expected);
    else memset(expected, 0, sizeof(expected));
    for (uint8_t b = 0; b < 4; b++) {
      uint8_t got = readMcp2515Register(maskAddr[m] + b, clock);
      if (b == 1) got &= 0xE3; // bits 4:2 are unimplemented in RXMnSIDL
      if (got != expected[b]) {
        match = false;
        mcpDiagAppend(diag, diagSize, "[MCP FILTER] MASK%u byte %u got 0x%02X expected 0x%02X\n", m, b, got, expected[b]);
      }
    }
  }
  for (uint8_t f = 0; f < 6; f++) {
    uint8_t expected[4];
    if (filtered) mcpIdRegs(true, FIREFLY_FILTER_DGNS[f] << 8, expected);
    else mcpIdRegs(f == 1, 0, expected);
    for (uint8_t b = 0; b < 4; b++) {
      uint8_t got = readMcp2515Register(filterAddr[f] + b, clock);
      if (got != expected[b]) {
        match = false;
        mcpDiagAppend(diag, diagSize, "[MCP FILTER] RXF%u byte %u got 0x%02X expected 0x%02X\n", f, b, got, expected[b]);
      }
    }
  }

  if (!inConfig) mcpDiagAppend(diag, diagSize, "[MCP FILTER] not in Configuration mode (CANSTAT=0x%02X)\n", stat);
  if (filtered) {
    mcpDiagAppend(diag, diagSize, "[MCP FILTER] DGNS mask=0x%08lX dgns=%05lX,%05lX,%05lX,%05lX,%05lX,%05lX %s\n",
                  static_cast<unsigned long>(FIREFLY_FILTER_MASK),
                  static_cast<unsigned long>(FIREFLY_FILTER_DGNS[0]),
                  static_cast<unsigned long>(FIREFLY_FILTER_DGNS[1]),
                  static_cast<unsigned long>(FIREFLY_FILTER_DGNS[2]),
                  static_cast<unsigned long>(FIREFLY_FILTER_DGNS[3]),
                  static_cast<unsigned long>(FIREFLY_FILTER_DGNS[4]),
                  static_cast<unsigned long>(FIREFLY_FILTER_DGNS[5]),
                  (ok && match) ? "PASS" : "FAIL");
  } else {
    mcpDiagAppend(diag, diagSize, "[MCP FILTER] ACCEPT-ALL masks=0 %s\n", (ok && match) ? "PASS" : "FAIL");
  }
  return ok && match;
}

void mcpLogLive(uint32_t clock, const char* tag) {
  uint8_t stat = readMcp2515Register(0x0E, clock);
  uint8_t ctrl = readMcp2515Register(0x0F, clock);
  uint8_t cnf1 = readMcp2515Register(0x2A, clock);
  uint8_t cnf2 = readMcp2515Register(0x29, clock);
  uint8_t cnf3 = readMcp2515Register(0x28, clock);
  uint8_t intf = readMcp2515Register(0x2C, clock);
  uint8_t eflg = readMcp2515Register(0x2D, clock);
  Serial.printf("[MCP %s] CANSTAT=0x%02X CANCTRL=0x%02X CNF1=0x%02X CNF2=0x%02X CNF3=0x%02X CANINTF=0x%02X EFLG=0x%02X\n",
                tag, stat, ctrl, cnf1, cnf2, cnf3, intf, eflg);
}

bool mcpInitOn(MCP2515& dev, bool filtered) {
  filtered = false; // no hardware filters: MCP2515 runs accept-all; CAN core filters in software
  const uint32_t clock = mcpClockOf(dev);
  char filterDiag[512];
  filterDiag[0] = '\0';
  char initFail[160];
  initFail[0] = '\0';
  bool ok = false;
  {
    CanHwGuard guard;
    MCP2515::ERROR r = dev.reset();
    if (r != MCP2515::ERROR_OK) {
      snprintf(initFail, sizeof(initFail), "[MCP INIT] %lu Hz reset FAIL (%s) CANSTAT=0x%02X",
               static_cast<unsigned long>(clock), mcpErrorName(r), readMcp2515Register(0x0E, clock));
    } else {
      r = dev.setBitrate(CAN_250KBPS, CAN_CRYSTAL);
      const uint8_t afterBitrate = readMcp2515Register(0x0E, clock);
      if (r != MCP2515::ERROR_OK) {
        snprintf(initFail, sizeof(initFail), "[MCP INIT] %lu Hz setBitrate FAIL (%s) CANSTAT=0x%02X",
                 static_cast<unsigned long>(clock), mcpErrorName(r), afterBitrate);
      } else if (!setMcpFilterConfig(dev, clock, false, filterDiag, sizeof(filterDiag))) {
        snprintf(initFail, sizeof(initFail), "[MCP INIT] %lu Hz filter config FAILED",
                 static_cast<unsigned long>(clock));
      } else {
        // NORMAL mode is required for acceptance filters to work. The sketch never
        // sends data frames on the Firefly bus in this mode (TX only in loopback test).
        r = dev.setNormalMode();
        const uint8_t afterMode = readMcp2515Register(0x0E, clock);
        if (r != MCP2515::ERROR_OK || (afterMode & 0xE0) != 0x00) {
          snprintf(initFail, sizeof(initFail), "[MCP INIT] %lu Hz setNormalMode FAIL (%s) CANSTAT=0x%02X",
                   static_cast<unsigned long>(clock), mcpErrorName(r), afterMode);
        } else {
          // Mark ready while still holding the SPI lock. The CAN task can drain
          // the chip as soon as this lock is released, before any serial print.
          g_mcpConfigured = true;
          ok = true;
        }
      }
    }
  }
  if (filterDiag[0] != '\0') Serial.print(filterDiag);
  if (!ok) {
    if (initFail[0] != '\0') Serial.println(initFail);
    return false;
  }
  Serial.printf("[MCP MODE] NORMAL (RX-only, accept-all; software filter in CAN core) at %lu Hz SPI\n",
                static_cast<unsigned long>(clock));
  mcpLogLive(clock, "init-OK");
  return true;
}

bool mcpInitAny(bool filtered) {
  filtered = false; // no hardware filters: accept-all, software filter in CAN core
  // Prefer 1 MHz SPI so the MCP2515 can be drained faster than the 250k CAN
  // frame rate in accept-all mode. Fall back to slower speeds on wiring errors.
  // No lock is held across attempts, delays or serial prints, so the CAN task
  // can keep draining the 250k chip.
  const uint32_t clocks[] = {1000000, 500000, 100000, 10000000};
  for (int round = 0; round < 3; round++) {
    for (uint32_t clock : clocks) {
      MCP2515* obj = mcpObjAt(clock);
      if (!obj) continue;
      { CanHwGuard guard; can = obj; }
      for (int attempt = 1; attempt <= 2; attempt++) {
        if (mcpInitOn(*can, filtered)) {
          Serial.printf("[MCP] ready on 250k Firefly (NORMAL, filtered=%d) at %lu Hz SPI (round %d, attempt %d)\n",
                        filtered ? 1 : 0, clock, round + 1, attempt);
          return true;
        }
      }
    }
    if (round < 2) {
      Serial.printf("[MCP] boot recovery round %d: CS toggle + soft reset\n", round + 1);
      digitalWrite(CAN_CS_PIN, HIGH); delay(10);
      digitalWrite(CAN_CS_PIN, LOW);  delay(10);
      digitalWrite(CAN_CS_PIN, HIGH); delay(10);
      { CanHwGuard guard; can = &can100k; }
      mcpInitOn(*can, true);
      delay(200);
    }
  }
  const uint8_t finalStat = readMcp2515Register(0x0E, 100000);
  const uint8_t finalEflg = readMcp2515Register(0x2D, 100000);
  Serial.printf("[MCP] final CANSTAT@100k=0x%02X EFLG@100k=0x%02X\n", finalStat, finalEflg);
  return false;
}

bool initFireflyMcp2515() {
  return mcpInitOn(*can, true);
}

// 250k MCP2515: hardware reset to a known idle state: Configuration mode,
// filters/masks cleared, TX/RX buffers and flags cleared. The chip does not
// receive, ACK or transmit until a test re-initializes it.
void mcpResetToIdle() {
  if (!can) return;
  {
    CanHwGuard guard;
    can->reset();
    g_mcpConfigured = false;
    portENTER_CRITICAL(&g_sharedCanMux);
    g_sharedCan.mcpErrFlags = 0;
    portEXIT_CRITICAL(&g_sharedCanMux);
  }
  Serial.println("[MCP] Reset to idle (Configuration mode, no RX/ACK/TX).");
}

// Restore NORMAL mode only if something needs the chip to receive (LIVE, listen or
// MCP test). Otherwise reset it to the idle state.
void mcpRestoreIdleMode() {
  if (!can) return;
  if (g_liveMode || g_mcpListening || g_mcpTestActive) {
    CanHwGuard guard;
    can->setNormalMode();
  } else {
    mcpResetToIdle();
  }
}

// ============================================================================
// CAN core task (core 0) and shared data file helpers
// ============================================================================
static bool canDgnIsInteresting(uint32_t dgn) {
  if (dgn == 0x1FFFDUL) return true; // RV-C DC_SOURCE_STATUS_1 (battery voltage)
  for (uint8_t i = 0; i < 6; ++i) {
    if (dgn == FIREFLY_FILTER_DGNS[i]) return true;
  }
  return false;
}

static void sharedCanPush250(const CanFrameRecord& rec) {
  portENTER_CRITICAL(&g_sharedCanMux);
  const uint16_t next = (g_sharedCan.rx250Head + 1) & (CAN_RX250_RING_SIZE - 1);
  if (next == g_sharedCan.rx250Tail) {
    g_sharedCan.rx250Dropped++;
  } else {
    g_sharedCan.rx250[g_sharedCan.rx250Head] = rec;
    g_sharedCan.rx250Head = next;
    g_sharedCan.rx250Queued++;
    g_sharedCan.version++;
  }
  portEXIT_CRITICAL(&g_sharedCanMux);
}

static void sharedCanPush500(const CanFrameRecord& rec) {
  portENTER_CRITICAL(&g_sharedCanMux);
  const uint16_t next = (g_sharedCan.rx500Head + 1) & (CAN_RX500_RING_SIZE - 1);
  if (next == g_sharedCan.rx500Tail) {
    g_sharedCan.rx500Dropped++;
  } else {
    g_sharedCan.rx500[g_sharedCan.rx500Head] = rec;
    g_sharedCan.rx500Head = next;
    g_sharedCan.rx500Queued++;
    g_sharedCan.version++;
  }
  portEXIT_CRITICAL(&g_sharedCanMux);
}

static bool sharedCanPop250(CanFrameRecord& out) {
  bool ok = false;
  portENTER_CRITICAL(&g_sharedCanMux);
  if (g_sharedCan.rx250Tail != g_sharedCan.rx250Head) {
    out = g_sharedCan.rx250[g_sharedCan.rx250Tail];
    g_sharedCan.rx250Tail = (g_sharedCan.rx250Tail + 1) & (CAN_RX250_RING_SIZE - 1);
    g_sharedCan.rx250Popped++;
    ok = true;
  }
  portEXIT_CRITICAL(&g_sharedCanMux);
  return ok;
}

static bool sharedCanPop500(CanFrameRecord& out) {
  bool ok = false;
  portENTER_CRITICAL(&g_sharedCanMux);
  if (g_sharedCan.rx500Tail != g_sharedCan.rx500Head) {
    out = g_sharedCan.rx500[g_sharedCan.rx500Tail];
    g_sharedCan.rx500Tail = (g_sharedCan.rx500Tail + 1) & (CAN_RX500_RING_SIZE - 1);
    g_sharedCan.rx500Popped++;
    ok = true;
  }
  portEXIT_CRITICAL(&g_sharedCanMux);
  return ok;
}

// Parse one battery voltage candidate from DGN 0x1FFFD DC_SOURCE_STATUS_1.
// Bytes 2-3 = DC voltage, uint16 little-endian, 0.05 V per step.
// Only 12 V system readings (6.0 to 18.0 V) are accepted. Source priority 120
// (battery/SOC device) wins over a panel voltmeter (priority 20).
static bool batteryRawInRange(uint16_t raw) {
  return raw >= 120 && raw <= 360; // 6.00 V .. 18.00 V
}

static bool batteryCandidateFromFrame(uint8_t dlc, const uint8_t* data, uint16_t* rawOut) {
  if (dlc < 4 || data == nullptr || rawOut == nullptr) return false;
  const uint16_t raw = static_cast<uint16_t>(data[2]) |
                       (static_cast<uint16_t>(data[3]) << 8);
  if (!batteryRawInRange(raw)) return false;
  *rawOut = raw;
  return true;
}

static bool batteryCandidateTakesOver(bool currentValid, uint8_t currentPriority, uint8_t newPriority) {
  return (newPriority == 120) || (!currentValid) || (currentPriority != 120);
}

static void sharedCanUpdateBattery(uint8_t sa, uint8_t priority, uint16_t raw, uint32_t now) {
  if (!batteryRawInRange(raw)) return;
  portENTER_CRITICAL(&g_sharedCanMux);
  const bool take = batteryCandidateTakesOver(g_sharedCan.batteryValid != 0,
                                               g_sharedCan.batteryPriority, priority);
  if (take) {
    g_sharedCan.batteryValid = 1;
    g_sharedCan.batteryRaw = raw;
    g_sharedCan.batterySa = sa;
    g_sharedCan.batteryPriority = priority;
    g_sharedCan.batteryMs = now;
    g_sharedCan.batteryUpdates++;
  }
  g_sharedCan.version++;
  portEXIT_CRITICAL(&g_sharedCanMux);
}

static void sharedCanUpdateDcSnapshot(ApiDcSnapshot* snap, uint8_t sa,
                                      uint8_t dlc, const uint8_t* data,
                                      uint32_t now) {
  if (snap == nullptr || data == nullptr) return;
  const uint8_t n = dlc <= 8 ? dlc : 8;
  portENTER_CRITICAL(&g_sharedCanMux);
  snap->valid = 1;
  snap->sa = sa;
  snap->dlc = n;
  memset(snap->data, 0, sizeof(snap->data));
  memcpy(snap->data, data, n);
  snap->ms = now;
  snap->updates++;
  g_sharedCan.version++;
  portEXIT_CRITICAL(&g_sharedCanMux);
}

static void sharedTwaiStoreStatus(const twai_status_info_t& st) {
  portENTER_CRITICAL(&g_sharedCanMux);
  g_sharedCan.twaiStatusValid = 1;
  g_sharedCan.twaiMsgsToTx = st.msgs_to_tx;
  g_sharedCan.twaiTxFailedCount = st.tx_failed_count;
  g_sharedCan.twaiTxErrorCounter = st.tx_error_counter;
  g_sharedCan.twaiRxMissedCount = st.rx_missed_count;
  g_sharedCan.twaiBusErrorCount = st.bus_error_count;
  portEXIT_CRITICAL(&g_sharedCanMux);
}

// --- TX handoff from app core to CAN core ---
static esp_err_t canCoreTwaiTransmit(const twai_message_t* msg, TickType_t ticks) {
  if (msg == nullptr || g_twaiTxQueue == nullptr) return ESP_ERR_INVALID_STATE;
  if (!g_fireflyTwaiReady) return ESP_ERR_INVALID_STATE;
  TickType_t wait = ticks;
  const TickType_t maxWait = pdMS_TO_TICKS(20);
  if (wait > maxWait) wait = maxWait;
  const bool ok = (xQueueSend(g_twaiTxQueue, msg, wait) == pdTRUE);
  portENTER_CRITICAL(&g_sharedCanMux);
  if (ok) g_sharedCan.twaiTxQueued++;
  else g_sharedCan.twaiTxQueueDrops++;
  portEXIT_CRITICAL(&g_sharedCanMux);
  return ok ? ESP_OK : ESP_ERR_TIMEOUT;
}

static esp_err_t canCoreTwaiGetStatus(twai_status_info_t* out) {
  if (out == nullptr) return ESP_ERR_INVALID_ARG;
  twai_status_info_t st{};
  portENTER_CRITICAL(&g_sharedCanMux);
  const bool valid = (g_sharedCan.twaiStatusValid != 0);
  st.msgs_to_tx = g_sharedCan.twaiMsgsToTx;
  st.tx_failed_count = g_sharedCan.twaiTxFailedCount;
  st.tx_error_counter = g_sharedCan.twaiTxErrorCounter;
  st.rx_missed_count = g_sharedCan.twaiRxMissedCount;
  st.bus_error_count = g_sharedCan.twaiBusErrorCount;
  portEXIT_CRITICAL(&g_sharedCanMux);
  if (!valid) return ESP_ERR_INVALID_STATE;
  *out = st;
  return ESP_OK;
}

static void canCoreTwaiClearTx() {
  if (g_twaiTxQueue != nullptr) xQueueReset(g_twaiTxQueue);
  g_twaiClearReq = true;
}

static bool canCoreMcpSendFrame(const can_frame* frame, TickType_t ticks) {
  if (frame == nullptr || g_mcpTxReqSem == nullptr || g_mcpTxDoneSem == nullptr) return false;
  g_mcpTxReqFrame = *frame;
  g_mcpTxResultInt = -1;
  portENTER_CRITICAL(&g_sharedCanMux);
  g_sharedCan.mcpTxRequests++;
  portEXIT_CRITICAL(&g_sharedCanMux);
  xSemaphoreTake(g_mcpTxDoneSem, 0); // clear stale done
  xSemaphoreGive(g_mcpTxReqSem);
  const TickType_t wait = (ticks == 0) ? pdMS_TO_TICKS(50) : ticks;
  if (xSemaphoreTake(g_mcpTxDoneSem, wait) != pdTRUE) {
    portENTER_CRITICAL(&g_sharedCanMux);
    g_sharedCan.mcpTxFail++;
    portEXIT_CRITICAL(&g_sharedCanMux);
    return false;
  }
  return g_mcpTxResultInt == static_cast<int>(MCP2515::ERROR_OK);
}

// High-priority CAN task: owns both CAN buses at runtime and runs alone on
// core 1. The Arduino app loop, Wi-Fi, web and serial run on core 0.
static void canCoreTask(void* arg) {
  (void)arg;
  portENTER_CRITICAL(&g_sharedCanMux);
  g_sharedCan.canCoreCore = static_cast<uint32_t>(xPortGetCoreID());
  portEXIT_CRITICAL(&g_sharedCanMux);
  for (;;) {
    bool work = false;
    portENTER_CRITICAL(&g_sharedCanMux);
    g_sharedCan.canCoreLoops++;
    g_sharedCan.canCoreLastMs = millis();
    portEXIT_CRITICAL(&g_sharedCanMux);

    // 1. Drain 250k MCP2515 frames first. Hardware is accept-all; software filter here.
    // This must run before 500k TX work so a TX burst cannot cause 250k RX overflow.
    if (g_mcpConfigured && can != nullptr && canHwLock()) {
      if (g_mcpConfigured) {
        can_frame f{};
        const bool keepAll = (g_mcpListening && !g_mcpFiltered);
        uint8_t n = 0;
        while (n < 32 && can->checkReceive()) {
          if (can->readMessage(&f) != MCP2515::ERROR_OK) break;
          const uint32_t now = millis();
          const uint32_t rawId = f.can_id;
          const uint32_t id29 = rawId & CAN_EFF_MASK;
          const uint32_t dgn = (id29 >> 8) & 0x3FFFFUL;
          const bool ext = (rawId & CAN_EFF_FLAG) != 0;
          const bool rtr = (rawId & CAN_RTR_FLAG) != 0;
          portENTER_CRITICAL(&g_sharedCanMux);
          g_sharedCan.rx250AllCount++;
          g_sharedCan.any250LastMs = now;
          g_sharedCan.last250Id = id29;
          g_sharedCan.last250Dgn = dgn;
          portEXIT_CRITICAL(&g_sharedCanMux);
          if (!rtr && ext) {
            const uint8_t sa = static_cast<uint8_t>(id29 & 0xFFUL);
            uint16_t battRaw = 0;
            if (dgn == 0x1FFFDUL) {
              if (batteryCandidateFromFrame(f.can_dlc, f.data, &battRaw)) {
                sharedCanUpdateBattery(sa, f.data[1], battRaw, now);
              }
              if (sa == 0x46 && f.can_dlc >= 8) {
                const uint16_t houseRaw = static_cast<uint16_t>(f.data[2]) |
                                          (static_cast<uint16_t>(f.data[3]) << 8);
                if (houseRaw >= 600 && houseRaw <= 1400) { // 30.00 V .. 70.00 V
                  sharedCanUpdateDcSnapshot(&g_sharedCan.dcHouse, sa, f.can_dlc, f.data, now);
                }
              }
            } else if (dgn == 0x1FFFCUL && f.can_dlc >= 7) {
              sharedCanUpdateDcSnapshot(&g_sharedCan.dcSoc, sa, f.can_dlc, f.data, now);
            } else if (dgn == 0x0FF83UL && f.can_dlc >= 7) {
              sharedCanUpdateDcSnapshot(&g_sharedCan.dcBmsCharger, sa, f.can_dlc, f.data, now);
            } else if (dgn == 0x1FEA3UL && f.can_dlc >= 7) {
              sharedCanUpdateDcSnapshot(&g_sharedCan.dcCharger, sa, f.can_dlc, f.data, now);
            } else if (dgn == 0x1FEE8UL && f.can_dlc >= 5) {
              sharedCanUpdateDcSnapshot(&g_sharedCan.dcInverter, sa, f.can_dlc, f.data, now);
            }
            if (keepAll || canDgnIsInteresting(dgn)) {
              CanFrameRecord rec{};
              rec.ms = now;
              rec.id = rawId;
              rec.dlc = f.can_dlc <= 8 ? f.can_dlc : 8;
              memcpy(rec.data, f.data, rec.dlc);
              sharedCanPush250(rec);
            }
          } else if (keepAll) {
            CanFrameRecord rec{};
            rec.ms = now;
            rec.id = rawId;
            rec.dlc = f.can_dlc <= 8 ? f.can_dlc : 8;
            memcpy(rec.data, f.data, rec.dlc);
            sharedCanPush250(rec);
          }
          n++;
          work = true;
        }
        // Error flags: store for app core; clear RX overflow flags on chip.
        const uint8_t flags = can->getErrorFlags();
        portENTER_CRITICAL(&g_sharedCanMux);
        g_sharedCan.mcpErrFlags = flags;
        if (flags & (MCP2515::EFLG_RX0OVR | MCP2515::EFLG_RX1OVR)) {
          g_sharedCan.mcpOvrEventCount++;
        }
        portEXIT_CRITICAL(&g_sharedCanMux);
        if (flags & (MCP2515::EFLG_RX0OVR | MCP2515::EFLG_RX1OVR)) {
          can->clearRXnOVRFlags();
        }
      }
      canHwUnlock();
    } else if (!g_mcpConfigured) {
      portENTER_CRITICAL(&g_sharedCanMux);
      g_sharedCan.mcpErrFlags = 0;
      portEXIT_CRITICAL(&g_sharedCanMux);
    }

    // 2. Send a small batch of queued 500k TWAI frames without blocking.
    // Never wait here: a 2 ms TX timeout during a heat burst can starve the
    // 250k MCP2515 and overflow its 2 RX buffers. If the driver queue is full,
    // keep the frame at the queue front and return to MCP RX on the next loop.
    if (g_twaiTxQueue != nullptr && g_fireflyTwaiReady) {
      twai_message_t m{};
      uint8_t sent = 0;
      while (sent < 8 && xQueuePeek(g_twaiTxQueue, &m, 0) == pdTRUE) {
        bool txOk = false;
        if (canHwLock()) {
          if (g_fireflyTwaiReady) {
            const esp_err_t txr = twai_transmit(&m, 0);
            if (txr == ESP_OK) {
              txOk = true;
              twai_status_info_t st{};
              if (twai_get_status_info(&st) == ESP_OK) sharedTwaiStoreStatus(st);
            }
          }
          canHwUnlock();
        }
        if (!txOk) break;
        (void)xQueueReceive(g_twaiTxQueue, &m, 0);
        portENTER_CRITICAL(&g_sharedCanMux);
        g_sharedCan.twaiTxSent++;
        portEXIT_CRITICAL(&g_sharedCanMux);
        sent++;
        work = true;
      }
    }

    // 3. Handle a TWAI clear request and drain 500k RX frames.
    if (g_twaiClearReq) {
      g_twaiClearReq = false;
      if (canHwLock()) {
        if (g_fireflyTwaiReady) twai_clear_transmit_queue();
        canHwUnlock();
      }
      work = true;
    }
    if (canHwLock()) {
      if (g_fireflyTwaiReady) {
        twai_message_t rx{};
        for (uint8_t i = 0; i < 32; ++i) {
          if (twai_receive(&rx, 0) != ESP_OK) break;
          CanFrameRecord rec{};
          rec.ms = millis();
          rec.id = rx.identifier;
          rec.dlc = rx.data_length_code;
          memcpy(rec.data, rx.data, rec.dlc <= 8 ? rec.dlc : 8);
          sharedCanPush500(rec);
          work = true;
        }
        twai_status_info_t st{};
        if (twai_get_status_info(&st) == ESP_OK) sharedTwaiStoreStatus(st);
      }
      canHwUnlock();
    }

    // 4. Handle one 250k MCP2515 TX request (rare: Firefly heat OFF frame).
    if (g_mcpTxReqSem != nullptr && xSemaphoreTake(g_mcpTxReqSem, 0) == pdTRUE) {
      int res = static_cast<int>(MCP2515::ERROR_NOMSG);
      if (canHwLock()) {
        if (can != nullptr && g_mcpConfigured) {
          res = static_cast<int>(can->sendMessage(&g_mcpTxReqFrame));
        }
        canHwUnlock();
      }
      g_mcpTxResultInt = res;
      portENTER_CRITICAL(&g_sharedCanMux);
      if (res == static_cast<int>(MCP2515::ERROR_OK)) g_sharedCan.mcpTxOk++;
      else g_sharedCan.mcpTxFail++;
      portEXIT_CRITICAL(&g_sharedCanMux);
      if (g_mcpTxDoneSem != nullptr) xSemaphoreGive(g_mcpTxDoneSem);
      work = true;
    }

    // Core 1 is CAN-only. Busy-poll instead of vTaskDelay(1): a 1 ms sleep
    // lets 3 back-to-back frames arrive, which overflows the 2 MCP2515 RX
    // buffers. CPU1 idle-task watchdog is disabled in this build config.
    if (!work) taskYIELD();
  }
}

static void canCoreStart() {
  if (g_canCoreTaskHandle != nullptr) return;
  xTaskCreatePinnedToCore(canCoreTask, "canCore", 6144, nullptr, 10,
                          &g_canCoreTaskHandle, 1);
  Serial.println("[CORE] CAN task started on core 1 only (priority 10). App loop, Wi-Fi, web and serial run on core 0.");
}

// LIVE bridge bus health. If either bus has a problem, hold all TX and wait:
// keep listening, keep checking, show the issue(s) on the Bridge page. When
// the problem clears, normal bridging resumes by itself. Only STOP LIVE ends it.
void serviceLiveIssues(uint32_t now) {
  if (!g_liveMode || phase != Phase::Running || g_heatTestRunning) {
    g_liveHold = false;
    g_wakeActive = false;
    g_issue250 = false;
    g_issue500 = false;
    g_issue250Msg[0] = '\0';
    g_issue500Msg[0] = '\0';
    g_live250AcceptAllActive = false;
    g_live250NextTestMs = 0;
    g_live250AnySeen = false;
    g_250StopHeat = false;
    g_loggedRoomGrace = false;
    g_loggedRoomTimeout = false;
    g_loggedThermostatTimeout = false;
    return;
  }
  if (g_forceOffActive) {
    // Force OFF owns the transmitter. Do not hold or clear its queue.
    g_liveHold = false;
    return;
  }
  bool i250 = false;
  bool i500 = false;
  bool hold500 = false;
  char m250[80] = "";
  char m500[80] = "";
  // 250k side: retry MCP2515 init every 5 s if the chip is not configured.
  if (!g_mcpConfigured && now - g_lastMcpRetryMs >= 5000) {
    g_lastMcpRetryMs = now;
    pinMode(CAN_CS_PIN, OUTPUT);
    digitalWrite(CAN_CS_PIN, HIGH);
    pinMode(CAN_INT_PIN, INPUT_PULLUP);
    { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
    mcpInitAny(true);
  }
  // Firefly DGN frames are what LIVE needs. If none arrived since GO LIVE,
  // wait START_WAIT; if they worked and stopped, wait LOSS_WAIT. After that
  // show the issue and switch the MCP2515 to accept-all for a short test to
  // see if ANY 250k frames exist. Log every stage.
  const bool hadFireflySinceLive = (g_fireflyDgnLastMs != 0) &&
                                   (static_cast<int32_t>(g_fireflyDgnLastMs - g_liveStartMs) >= 0);
  const uint32_t lastFfMs = hadFireflySinceLive ? g_fireflyDgnLastMs : g_liveStartMs;
  const uint32_t ffMissingMs = now - lastFfMs;
  const uint32_t ffWaitMs = hadFireflySinceLive ? LIVE_250K_LOSS_WAIT_MS : LIVE_250K_START_WAIT_MS;
  if (!g_mcpConfigured) {
    if (ffMissingMs >= ffWaitMs) {
      i250 = true;
      snprintf(m250, sizeof(m250), "MCP2515 not ready (250k bus) for %lu s",
               static_cast<unsigned long>(ffMissingMs / 1000));
      if (!g_250StopHeat) {
        g_250StopHeat = true;
        logError(ERR_250K_NO_FRAMES, "MCP not ready; stop heater");
      }
    }
  } else if (ffMissingMs < ffWaitMs) {
    // Firefly frames arrived or still inside the wait. Restore filter if an
    // accept-all test was running.
    if (g_live250AcceptAllActive) {
      mcpInitOn(*can, true);
      g_live250AcceptAllActive = false;
    }
    g_live250NextTestMs = 0;
    g_live250AnySeen = false;
    g_250StopHeat = false;
  } else {
    i250 = true;
    if (g_live250AcceptAllActive) {
      if (now - g_live250AcceptAllStartMs >= LIVE_250K_ACCEPT_ALL_MS) {
        const bool anyFrame = (g_any250LastMs >= g_live250AcceptAllStartMs);
        if (!mcpInitOn(*can, true)) g_mcpConfigured = false;
        g_live250AcceptAllActive = false;
        if (anyFrame) {
          g_live250AnySeen = true;
          g_live250NextTestMs = now + LIVE_250K_ANY_WAIT_MS;
          logError(ERR_250K_ANY_FRAMES, "250k bus has frames, no Firefly");
          snprintf(m250, sizeof(m250), "250k bus has frames but no Firefly frames for %lu s",
                   static_cast<unsigned long>(ffMissingMs / 1000));
        } else {
          g_live250NextTestMs = now + LIVE_250K_RETEST_MS;
          logError(ERR_250K_NO_FRAMES, "250k bus silent in accept-all; stop heater");
          g_250StopHeat = true;
          snprintf(m250, sizeof(m250), "250k bus has no frames (accept-all) for %lu s; heater stop",
                   static_cast<unsigned long>(ffMissingMs / 1000));
        }
      } else {
        snprintf(m250, sizeof(m250), "No Firefly frames for %lu s; accept-all test running",
                 static_cast<unsigned long>(ffMissingMs / 1000));
      }
    } else if (g_live250NextTestMs == 0 || now >= g_live250NextTestMs) {
      if (mcpInitOn(*can, false)) {
        g_live250AcceptAllActive = true;
        g_live250AcceptAllStartMs = now;
        logError(ERR_250K_FILTER_TEST, "No Firefly frames; accept-all test 12 s");
        snprintf(m250, sizeof(m250), "No Firefly frames for %lu s; accept-all test running",
                 static_cast<unsigned long>(ffMissingMs / 1000));
      } else {
        g_mcpConfigured = false;
        snprintf(m250, sizeof(m250), "MCP2515 filter switch failed (250k bus)");
      }
    } else {
      snprintf(m250, sizeof(m250), "No Firefly frames for %lu s",
               static_cast<unsigned long>(ffMissingMs / 1000));
    }
  }
  // Last known room ambient value is used up to ROOM_TIMEOUT_MS, then heat off.
  // Log once per outage (one-shot flags), not again every loop.
  if (g_fireflyRoomValid) {
    const uint32_t roomAge = now - g_fireflyRoomRxMs;
    if (roomAge > ROOM_STALE_MS && roomAge <= ROOM_TIMEOUT_MS) {
      g_loggedRoomTimeout = false;
      if (!g_loggedRoomGrace) {
        g_loggedRoomGrace = true;
        logError(ERR_ROOM_GRACE, "Room ambient old; using last value");
      }
    } else if (roomAge > ROOM_TIMEOUT_MS) {
      g_loggedRoomGrace = false;
      if (!g_loggedRoomTimeout) {
        g_loggedRoomTimeout = true;
        logError(ERR_ROOM_TIMEOUT, "Room ambient missing 60 s; heat off");
      }
    } else {
      g_loggedRoomGrace = false;
      g_loggedRoomTimeout = false;
    }
  } else {
    g_loggedRoomGrace = false;
    g_loggedRoomTimeout = false;
  }
  if (g_thermostatValid && (now - g_lastThermostatRxMs) > THERMOSTAT_STALE_MS) {
    if (!g_loggedThermostatTimeout) {
      g_loggedThermostatTimeout = true;
      logError(ERR_THERMOSTAT_TIMEOUT, "Mode/setpoint missing 120 s; heat off");
    }
  } else {
    g_loggedThermostatTimeout = false;
  }
  // 500k side: retry TWAI install every 5 s if the driver is not ready.
  if (!g_fireflyTwaiReady && now - g_lastTwaiRetryMs >= 5000) {
    g_lastTwaiRetryMs = now;
    twaiResetToIdle();
  }
  if (!g_fireflyTwaiReady) {
    i500 = true;
    hold500 = true;
    snprintf(m500, sizeof(m500), "TWAI not ready (500k bus)");
  }
  const bool otherCtrl = g_fireflyTwaiReady && g_otherCtrlLastMs != 0 &&
                         (now - g_otherCtrlLastMs) <= 5000;
  if (otherCtrl) {
    i500 = true;
    hold500 = true;
    snprintf(m500, sizeof(m500), "Another controller is sending on the 500k heater bus. Turn off the EasyStart Pro.");
  }
  // A silent heater while off is normal. Only wake it when it is needed.
  // A 250k loss does not hold 500k TX: keep sending OFF/HEAT with last known
  // values until the room/thermostat/bus timeout stops the heater.
  const bool canTx = !hold500;
  // Wake answer needs a fresh 0x2C4 heater status, not 0x625 alone.
  const bool resp = heaterStatusHeard(now, HEATER_STALE_MS);
  bool wantHeat = false;
  if (canTx) {
    uint16_t spRaw = 0;
    uint16_t roomRaw = 0;
    wantHeat = liveBridgeWantsHeat(now, &spRaw, &roomRaw);
  }
  const bool lastActive = (g_lastHeaterState != 0xFF) && !heaterLastPlainIdle();
  // During idle sleep the heater is silent by design: no lost-heater issue.
  const bool lostActive = lastActive && !resp && !g_liveSleeping &&
                          static_cast<int32_t>(now - g_lastHeaterFrameMs) >= static_cast<int32_t>(HEATER_LOST_MS);
  if (resp) {
    if (g_wakeActive) {
      g_wakeActive = false;
      g_liveOffSinceMs = now;
      Serial.println("[LIVE] Heater answered. OFF gap before HEAT.");
    }
  } else if (canTx && (wantHeat || lostActive)) {
    if (!g_wakeActive) {
      g_wakeActive = true;
      g_wakeStartMs = now;
      g_liveHeatOn = false;
      g_liveOffSinceMs = now;
      Serial.println("[LIVE] Heater silent. Wake with heartbeat + OFF traffic (no config set).");
    }
  } else {
    g_wakeActive = false;
  }
  if (canTx && !resp && lostActive) {
    i500 = true;
    snprintf(m500, sizeof(m500), "Heater stopped sending while it was awake or heating (30 s). Trying to wake it.");
  }
  if (canTx && !resp && g_wakeActive && (now - g_wakeStartMs) >= WAKE_ISSUE_MS) {
    i500 = true;
    snprintf(m500, sizeof(m500), "Heater is not answering wake attempts (60 s).");
  }
  if (!i500 && heaterFresh(now) && heaterLockedIdle()) {
    i500 = true;
    snprintf(m500, sizeof(m500), "Heater is locked idle after a power cut (fault value 4). Wait or power-cycle the heater.");
  }
  // When the 250k Firefly bus comes back, log it once and delay HEAT for 30 s.
  if (g_issue250 && !i250) {
    g_heatBlockUntilMs = now + HEAT_RETURN_DELAY_MS;
    g_liveOffSinceMs = now;
    logError(ERR_250K_RESTORED, "Firefly frames back; heat delayed 30 s");
    Serial.println("[LIVE] 250k Firefly frames are back. HEAT delayed 30 s.");
  }
  const bool holdNow = hold500;
  if (holdNow && !g_liveHold) {
    // Enter wait: send nothing. Drop queued frames and clear the TWAI driver so
    // no frame keeps retrying. Both controllers still listen in NORMAL mode.
    clearTxQueue();
    g_liveHeatOn = false;
    g_wakeActive = false;
    g_liveOffSinceMs = now;
    if (g_fireflyTwaiReady) twaiResetToIdle();
    Serial.printf("[LIVE] WAIT: TX held. 250k issue=%d (%s) 500k issue=%d (%s)\n",
                  i250 ? 1 : 0, m250, i500 ? 1 : 0, m500);
    setActionMsg("LIVE WAITING: bus problem. No frames are sent.");
  } else if (!holdNow && g_liveHold) {
    // All buses OK again: resume normal bridge traffic at once.
    last_heartbeat_ms = now - HEARTBEAT_MS;
    last_command_ms = now - COMMAND_MS;
    last_burst_ms = now - STATUS_BURST_MS + 1000;
    burst_index = 0;
    tx_failures = 0;
    Serial.println("[LIVE] Bus hold cleared. Bridge TX resumes.");
    setActionMsg("LIVE active. Bridging resumed.");
  } else if (holdNow && (i250 != g_issue250 || i500 != g_issue500)) {
    Serial.printf("[LIVE] Issues changed. 250k issue=%d (%s) 500k issue=%d (%s)\n",
                  i250 ? 1 : 0, m250, i500 ? 1 : 0, m500);
  }
  if (i250 && !g_issue250) logError(ERR_250K_LOST, m250);
  if (i500 && !g_issue500) logError(ERR_500K_ISSUE, m500);
  g_liveHold = holdNow;
  g_issue250 = i250;
  g_issue500 = i500;
  snprintf(g_issue250Msg, sizeof(g_issue250Msg), "%s", m250);
  snprintf(g_issue500Msg, sizeof(g_issue500Msg), "%s", m500);
}

// OEM-like idle sleep. When LIVE is awake, Firefly does not ask for HEAT, the
// config set is done, and the heater is plain idle (or silent/unknown), stop
// all 500k TX after 10 s. Keep listening on 250k. Resume TX at once when the
// Firefly asks for HEAT (the normal wake does the rest).
void serviceLiveSleep(uint32_t now) {
  if (!g_liveMode || phase != Phase::Running || g_heatTestRunning) {
    g_liveSleeping = false;
    g_liveIdleSinceMs = now;
    return;
  }
  uint16_t spRaw = 0;
  uint16_t roomRaw = 0;
  const bool wantHeat = liveBridgeWantsHeat(now, &spRaw, &roomRaw);
  const bool thermostatFresh = g_thermostatValid &&
                               (now - g_lastThermostatRxMs) <= THERMOSTAT_STALE_MS;
  const bool fireflyAsksHeat = thermostatFresh && g_fireflyDesiredMode == RVC_MODE_HEAT && !g_250StopHeat;
  const bool sleepOk = !g_forceOffActive && !g_liveHold && !g_wakeActive &&
                       !g_liveHeatOn && !wantHeat && !fireflyAsksHeat &&
                       !g_initGroupActive && g_bootBurstLeft == 0 &&
                       (g_lastHeaterState == 0xFF || heaterLastPlainIdle());
  if (!sleepOk) {
    g_liveIdleSinceMs = now;
    if (g_liveSleeping) {
      g_liveSleeping = false;
      g_liveSchedInit = false;
      g_statusLeft = 0;
      // Fresh OFF dwell after wake: send OFF traffic before any HEAT.
      g_liveOffSinceMs = now;
      Serial.println("[LIVE] Idle sleep ended. 500k TX resumes.");
    }
    return;
  }
  if (g_liveSleeping) return;
  if ((now - g_liveIdleSinceMs) >= LIVE_IDLE_SLEEP_MS) {
    g_liveSleeping = true;
    Serial.println("[LIVE] Idle sleep: all 500k TX stopped like the OEM. 250k listening stays on.");
  }
}

// Force OFF: works in LIVE or not, even while TX is held. Sends heartbeat and
// the OFF command group until the heater reports plain IDLE, or 7 minutes.
void serviceForceOff(uint32_t now) {
  if (!g_forceOffActive) return;
  if (!g_fireflyTwaiReady) {
    if (now - g_lastTwaiRetryMs >= 5000) {
      g_lastTwaiRetryMs = now;
      twaiResetToIdle();
    }
    return;
  }
  if (!g_liveMode) {
    // Non-LIVE Force OFF uses the simple queue. In LIVE, serviceLiveTx sends
    // the OFF command and heartbeat on the OEM timing.
    if (now - last_heartbeat_ms >= HEARTBEAT_MS) {
      last_heartbeat_ms = now;
      queueHeartbeat();
    }
    if (now - last_command_ms >= COMMAND_MS) {
      last_command_ms = now;
      queueCommandGroup(false, 0, 0);
    }
  }
  const bool idle = heaterFresh(now) && heater_state == 0x03 && heater_substate == 0 && heater_fault == 0;
  if ((idle && now - g_forceOffStartMs > 1000) || now - g_forceOffStartMs >= OFF_WAIT_MAX_MS) {
    Serial.println(idle ? "[FORCE OFF] Heater reports plain IDLE. Done."
                        : "[FORCE OFF] Timeout (7 min). Stop sending.");
    g_forceOffActive = false;
    clearTxQueue();
    g_liveHeatOn = false;
    g_liveOffSinceMs = now;
    g_heatBlockUntilMs = now + HEAT_RETURN_DELAY_MS;
    if (!g_liveMode) {
      phase = Phase::Monitor;
      g_phase = BridgePhase::PASSIVE_LISTEN;
      twaiResetToIdle();
    }
    setActionMsg(idle ? "Force OFF done: heater reports idle." : "Force OFF done: 7 minute limit reached.");
  }
}

void startForceOff() {
  const uint32_t now = millis();
  g_pendingLiveAfterTestStop = false;
  if (!g_liveMode) {
    // Not LIVE: cancel tests and listen-only work; keep TWAI ready for OFF.
    g_heatTestRunning = false;
    g_heatSetpointRaw = 0;
    g_simCoolingTest = false;
    g_mcpTestActive = false;
    g_mcpListening = false;
    g_mcpFiltered = false;
    g_listen500Active = false;
    mcpResetToIdle();
    phase = Phase::Monitor;
    g_phase = BridgePhase::PASSIVE_LISTEN;
    clearTxQueue();
    twaiResetToIdle();
  } else {
    clearTxQueue();
  }
  g_liveHold = false;
  g_wakeActive = false;
  g_forceOffActive = true;
  g_forceOffStartMs = now;
  g_liveHeatOn = false;
  g_liveOffSinceMs = now;
  last_heartbeat_ms = now - HEARTBEAT_MS;
  last_command_ms = now - COMMAND_MS;
  tx_failures = 0;
  Serial.println("[FORCE OFF] Started: OFF + heartbeat until heater reports plain IDLE or 7 min.");
  setActionMsg("Force OFF running: sending OFF until heater reports idle.");
}

const char* mcpErrorName(MCP2515::ERROR e) {
  switch (e) {
    case MCP2515::ERROR_OK: return "ERROR_OK";
    case MCP2515::ERROR_FAIL: return "ERROR_FAIL";
    case MCP2515::ERROR_ALLTXBUSY: return "ERROR_ALLTXBUSY";
    case MCP2515::ERROR_FAILINIT: return "ERROR_FAILINIT";
    case MCP2515::ERROR_FAILTX: return "ERROR_FAILTX";
    case MCP2515::ERROR_NOMSG: return "ERROR_NOMSG";
  }
  return "ERROR_UNKNOWN";
}

uint8_t readMcp2515Register(uint8_t address, uint32_t clock = 1000000) {
  CanHwGuard guard;
  SPI.beginTransaction(SPISettings(clock, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.transfer(0x03);
  SPI.transfer(address);
  uint8_t value = SPI.transfer(0x00);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.endTransaction();
  return value;
}

void writeMcp2515Register(uint8_t address, uint8_t value, uint32_t clock) {
  CanHwGuard guard;
  SPI.beginTransaction(SPISettings(clock, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.transfer(0x02);
  SPI.transfer(address);
  SPI.transfer(value);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.endTransaction();
}

void mcpBitModify(uint8_t address, uint8_t mask, uint8_t data, uint32_t clock) {
  CanHwGuard guard;
  SPI.beginTransaction(SPISettings(clock, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.transfer(0x05); // BITMOD
  SPI.transfer(address);
  SPI.transfer(mask);
  SPI.transfer(data);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.endTransaction();
}

void mcpProbeComms() {
  const uint32_t clocks[] = {100000, 500000, 1000000, 10000000};
  bool readOk = false;
  uint32_t readClock = 0;
  uint8_t canstat = 0xFF;
  for (uint32_t clock : clocks) {
    uint8_t cs = readMcp2515Register(0x0E, clock);
    if (cs != 0xFF) {
      canstat = cs;
      readClock = clock;
      readOk = true;
      break;
    }
  }
  if (!readOk) {
    g_mcpTestCanStat = 0xFF;
    g_mcpTestEflg = 0xFF;
    g_mcpTestRwOk = false;
    strcpy(g_mcpTestComms, "none");
    Serial.println("[MCP DIAG] no SPI response at 100k/500k/1M/10M (check 5V/OE/level shifter/SPI wiring)");
    return;
  }
  g_mcpTestCanStat = canstat;
  g_mcpTestEflg = readMcp2515Register(0x2D, readClock);

  // Force configuration with a raw BITMOD, independent of the library's mode check.
  mcpBitModify(0x0F, 0xE8, 0x80, readClock); // CANCTRL: REQOP|OSM mask, CONFIG data
  delay(1);
  uint8_t cfgStat = readMcp2515Register(0x0E, readClock);

  bool rwOk = false;
  if ((cfgStat & 0xE0) == 0x80) {
    rwOk = true;
  }

  MCP2515* obj = mcpObjAt(readClock);
  if (obj) {
    CanHwGuard guard;
    can = obj;
    obj->setNormalMode();
  }
  mcpLogLive(readClock, "probe-final");
  const uint8_t finalMode = readMcp2515Register(0x0E, readClock);
  if ((finalMode & 0xE0) != 0x00)
    Serial.println("[MCP DIAG] WARN: not in normal mode (expected CANSTAT 0x00)");

  g_mcpTestRwOk = rwOk;
  if (rwOk) snprintf(g_mcpTestComms, sizeof(g_mcpTestComms), "rw@%lu", readClock);
  else if (canstat == 0x00) snprintf(g_mcpTestComms, sizeof(g_mcpTestComms), "zero@%lu", readClock);
  else snprintf(g_mcpTestComms, sizeof(g_mcpTestComms), "read@%lu", readClock);

  Serial.printf("[MCP DIAG] CANSTAT=0x%02X CFG=0x%02X EFLG=0x%02X RW=%s comms=%s\n",
                g_mcpTestCanStat, cfgStat, g_mcpTestEflg, rwOk ? "yes" : "no", g_mcpTestComms);
  if (!rwOk) {
    if (canstat == 0x00)
      Serial.println("[MCP DIAG] CANSTAT=0x00: MCP2515 in normal/reset or writes not accepted. Check RESET/5V/CS/MOSI-MISO order/TXS channels.");
    else
      Serial.println("[MCP DIAG] reads work but writes do not; check CS timing/TXS write path/MCP2515 power.");
  }
}

void mcpRecoveryStep(uint8_t level) {
  Serial.printf("[MCP RECOVERY] level %u\n", level);
  if (level <= 3) {
    if (level >= 2) {
      digitalWrite(CAN_CS_PIN, HIGH);
      delay(10);
      digitalWrite(CAN_CS_PIN, LOW);
      delay(10);
      digitalWrite(CAN_CS_PIN, HIGH);
      delay(10);
    }
    if (level == 3) { CanHwGuard guard; if (can) can->clearRXnOVRFlags(); }
    if (mcpInitOn(*can, true)) {
      snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "Recovered (level %u)", level);
      snprintf(g_mcpTestComms, sizeof(g_mcpTestComms), "rw@%lu", mcpClockOf(*can));
    }
    return;
  }
  const uint32_t clocks[] = {100000, 500000};
  for (uint32_t clock : clocks) {
    MCP2515* obj = mcpObjAt(clock);
    if (!obj) continue;
    { CanHwGuard guard; can = obj; }
    if (mcpInitOn(*can, true)) {
      Serial.printf("[MCP RECOVERY] init OK at %lu Hz SPI\n", clock);
      snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "Recovered at %lu Hz SPI", clock);
      snprintf(g_mcpTestComms, sizeof(g_mcpTestComms), "rw@%lu", clock);
      return;
    }
  }
  Serial.println("[MCP RECOVERY] all SPI speeds failed");
  mcpProbeComms();
}

void serviceMcpTest(uint32_t now) {
  if (!g_mcpTestActive) return;
  if (now - g_mcpTestStartMs >= MCP_TEST_MS) {
    g_mcpTestActive = false;
    bool ok = g_mcpTestLastOk && g_mcpTestAttempts > 0;
    g_mcpTestOk = ok;
    if (ok) {
      snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
               "PASS: MCP2515 initialized after 15s (last attempt OK, attempts=%lu, recoveries=%u)",
               static_cast<unsigned long>(g_mcpTestAttempts), g_mcpTestRecovery);
      Serial.printf("[MCP TEST] PASS attempts=%lu recoveries=%u lastComms=%s\n",
                    static_cast<unsigned long>(g_mcpTestAttempts), g_mcpTestRecovery, g_mcpTestComms);
    } else {
      mcpProbeComms();
      snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
               "FAIL: MCP2515 not responding after 15s (comms=%s, CANSTAT=0x%02X, EFLG=0x%02X)",
               g_mcpTestComms, g_mcpTestCanStat, g_mcpTestEflg);
      Serial.printf("[MCP TEST] FAIL attempts=%lu recoveries=%u finalComms=%s CANSTAT=0x%02X EFLG=0x%02X\n",
                    static_cast<unsigned long>(g_mcpTestAttempts), g_mcpTestRecovery,
                    g_mcpTestComms, g_mcpTestCanStat, g_mcpTestEflg);
    }
    setTestResult("mcp_test", ok, "%s", g_mcpTestMsg);
    if (!g_liveMode && !g_mcpListening) mcpResetToIdle();
    return;
  }
  if (now < g_mcpTestNextTryMs) return;

  g_mcpTestAttempts++;
  bool ok = initFireflyMcp2515();
  if (ok) {
    g_mcpTestFailStreak = 0;
    g_mcpTestOk = true;
    g_mcpTestLastOk = true;
    snprintf(g_mcpTestComms, sizeof(g_mcpTestComms), "rw@%lu", mcpClockOf(*can));
    snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "OK on attempt %lu at %lu Hz SPI",
             static_cast<unsigned long>(g_mcpTestAttempts), mcpClockOf(*can));
    Serial.printf("[MCP TEST] OK attempt %lu\n", static_cast<unsigned long>(g_mcpTestAttempts));
  } else {
    g_mcpTestFailStreak++;
    g_mcpTestLastOk = false;
    if (g_mcpTestAttempts == 1) {
      mcpProbeComms();
      if (strcmp(g_mcpTestComms, "none") == 0) {
        snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
                 "FAIL: no SPI response from MCP2515 on the first attempt (check 5V/level shifter/SPI wiring)");
      } else if (strncmp(g_mcpTestComms, "zero@", 5) == 0) {
        snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
                 "FAIL: MCP2515 returns 0x00 (normal/reset or writes not accepted); check RESET/5V/CS/MOSI-MISO order/TXS channels");
      } else {
        snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
                 "FAIL: MCP2515 responds but init failed (comms=%s, CANSTAT=0x%02X)",
                 g_mcpTestComms, g_mcpTestCanStat);
      }
    }
    if (g_mcpTestFailStreak >= 10) {
      g_mcpTestFailStreak = 0;
      if (g_mcpTestRecovery < 4) {
        g_mcpTestRecovery++;
        mcpRecoveryStep(g_mcpTestRecovery);
      } else {
        Serial.println("[MCP TEST] recovery levels exhausted; retrying");
      }
    }
    if (g_mcpTestFailStreak > 0 && g_mcpTestAttempts > 1) {
      if (strcmp(g_mcpTestComms, "none") == 0) {
        snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
                 "FAIL %u/10: no SPI response from MCP2515 (recovery %u; check 5V/level shifter/SPI wiring)",
                 g_mcpTestFailStreak, g_mcpTestRecovery);
      } else {
        snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg),
                 "FAIL %u/10: responds but init failed (comms=%s, CANSTAT=0x%02X, recovery %u)",
                 g_mcpTestFailStreak, g_mcpTestComms, g_mcpTestCanStat, g_mcpTestRecovery);
      }
    }
  }
  g_mcpTestNextTryMs = now + 250;
}

void printData(const uint8_t* data, uint8_t dlc) {
  for (uint8_t i = 0; i < dlc && i < 8; i++) {
    Serial.printf("%s%02X", i == 0 ? "" : " ", data[i]);
  }
}

void updateFireflySetpoint(uint16_t newTempF, uint32_t now) {
  if (!setpointInRange(static_cast<int>(newTempF))) {
    if (!g_fireflyRequestedSetpointValid || newTempF != g_fireflyRequestedSetpointF) {
      g_fireflyRequestedSetpointValid = true;
      g_fireflyRequestedSetpointF = newTempF;
      char detail[ERR_DETAIL_MAX];
      if (g_hasFireflySetpoint) {
        snprintf(detail, sizeof(detail), "Firefly %uF out of range 41-100F; keeping %uF",
                 newTempF, g_fireflySetpointF);
      } else {
        snprintf(detail, sizeof(detail), "Firefly %uF out of range 41-100F; ignored", newTempF);
      }
      logError(ERR_SETPOINT_RANGE, detail);
      Serial.printf("[FIREFLY] %s\n", detail);
    }
    return;
  }
  g_setpointRxMs = now;
  if (!g_fireflyRequestedSetpointValid || newTempF != g_fireflyRequestedSetpointF) {
    g_fireflyRequestedSetpointValid = true;
    g_fireflyRequestedSetpointF = newTempF;
    g_fireflySetpointF = newTempF;
    g_hasFireflySetpoint = true;
    g_setpointLastChangedMs = now;
    Serial.printf("[FIREFLY] Setpoint -> %u F\n", g_fireflySetpointF);
  }
}

void updateFireflyRoomRaw(uint16_t rvcRaw, uint32_t now) {
  g_fireflyRoomRaw = celsiusToHeaterRaw(rvcRawToCelsius(rvcRaw));
  g_fireflyRoomRxMs = now;
  g_fireflyRoomValid = true;
}

void processThermostatFrame(uint32_t dgn, uint8_t dlc, const uint8_t* data, uint32_t now) {
  if (dlc < 5) return;
  if (dgn == DGN_THERMOSTAT_COMMAND_1) {
    // Panel command has data[1]=0xFF, not a status layout. Do not take mode,
    // setpoint or cooling zone state from it. Mark the time for diagnostics only.
    g_lastCommand1RxMs = now;
    return;
  }
  // Real capture DGN 0x1FFE2 THERMOSTAT_STATUS_1 comes as a pair:
  //   data[0] = 0x91: byte 1 low nibble = opMode (0 OFF, 1 COOL, 2 HEAT, ...).
  //   data[0] = 0x81: byte 7 = 0x40 OFF / 0x01 ON; byte 1 is NOT opMode
  //                   (it can be 0x02 while the Firefly is OFF).
  // Use only 0x91 (and old-style instance 0..2) for mode/cooling. The 0x81
  // pair still carries the setpoint in bytes 3-4, so keep updating that.
  if (data[0] == 0x81) {
    const uint16_t heatRaw81 = static_cast<uint16_t>(data[3]) | (static_cast<uint16_t>(data[4]) << 8);
    if (rvcTempValid(heatRaw81)) {
      updateFireflySetpoint(celsiusToClampedFahrenheit(rvcRawToCelsius(heatRaw81)), now);
    }
    g_thermostatValid = true;
    g_lastThermostatRxMs = now;
    return;
  }
  const uint8_t opMode = data[1] & 0x0F;
  // Cooling zones: old frames put zone 0..2 in data[0]. Real frames use
  // 0x81/0x91; low two bits give zone 1.
  const uint8_t inst = (data[0] < FIREFLY_COOLING_INSTANCES) ? data[0] : (data[0] & 0x03);
  if (inst < FIREFLY_COOLING_INSTANCES) {
    const bool coolingNow = (opMode == RVC_MODE_COOL);
    g_zoneCoolingRxMs[inst] = now;
    if (coolingNow != g_zoneCoolingActive[inst]) {
      g_zoneCoolingActive[inst] = coolingNow;
      Serial.printf("[FIREFLY] Zone %u cooling -> %s\n", inst, coolingNow ? "ON" : "OFF");
    }
  }

  // DGN 0x1FFE2 THERMOSTAT_STATUS_1
  const uint8_t mappedMode = (opMode == RVC_MODE_HEAT) ? RVC_MODE_HEAT : RVC_MODE_OFF;
  if (mappedMode != g_fireflyDesiredMode) {
    g_fireflyDesiredMode = mappedMode;
    Serial.printf("[FIREFLY] Thermostat opMode=%u -> %s\n", opMode, modeText(mappedMode));
  }
  const uint16_t heatRaw = static_cast<uint16_t>(data[3]) | (static_cast<uint16_t>(data[4]) << 8);
  if (rvcTempValid(heatRaw)) {
    updateFireflySetpoint(celsiusToClampedFahrenheit(rvcRawToCelsius(heatRaw)), now);
  }
  g_thermostatValid = true;
  g_lastThermostatRxMs = now;
}

void processFireflyMcpMessage(const can_frame& f, uint32_t now) {
  if ((f.can_id & CAN_EFF_FLAG) == 0) return; // Firefly uses extended IDs only
  if (f.can_id & CAN_RTR_FLAG) return;
  const uint32_t canId = f.can_id & CAN_EFF_MASK;
  g_250kRxCount++;
  g_250kLastRxMs = now;
  g_250kLastId = canId;
  g_lastCanRxMs = now;
  recordRecent250(canId, f.can_dlc, f.data, now);
  const uint32_t dgn = (canId >> 8) & 0x3FFFFUL;
  for (uint8_t i = 0; i < 6; ++i) {
    if (dgn == FIREFLY_FILTER_DGNS[i]) { g_fireflyDgnLastMs = now; break; }
  }

  if (dgn == DGN_THERMOSTAT_AMBIENT_STATUS) {
    // Real capture: DGN 0x1FF9C, data[0]=instance (1=zone, 2=unused sensor),
    // data[1..2]=ambient temp. The unused sensor fails rvcTempValid().
    if (f.can_dlc >= 3) {
      const uint16_t raw = static_cast<uint16_t>(f.data[1]) | (static_cast<uint16_t>(f.data[2]) << 8);
      if (rvcTempValid(raw)) updateFireflyRoomRaw(raw, now);
    }
    return;
  }
  if (dgn == 0x1FFE0UL) {
    // Older assumed layout: data[0]=instance 0, data[1..2]=ambient temp.
    // (RV-C names 1FFE0 AIR_CONDITIONER_COMMAND.)
    if (f.can_dlc >= 3 && f.data[0] == FIREFLY_HEATER_INSTANCE) {
      const uint16_t raw = static_cast<uint16_t>(f.data[1]) | (static_cast<uint16_t>(f.data[2]) << 8);
      if (rvcTempValid(raw)) updateFireflyRoomRaw(raw, now);
    }
    return;
  }
  if (dgn == DGN_THERMOSTAT_STATUS_1 || dgn == DGN_THERMOSTAT_COMMAND_1) {
    processThermostatFrame(dgn, f.can_dlc, f.data, now);
    return;
  }
}

void pollFireflyMcp2515(uint32_t now) {
  // The CAN core owns the MCP2515 and software-filters all 250k frames into
  // the shared data file. The app core only drains new entries here.
  CanFrameRecord rec;
  uint8_t drained = 0;
  while (drained < 64 && sharedCanPop250(rec)) {
    can_frame f = {};
    f.can_id = rec.id;
    f.can_dlc = rec.dlc <= 8 ? rec.dlc : 8;
    memcpy(f.data, rec.data, f.can_dlc);
    g_any250LastMs = now; // any frame on 250k, even standard or foreign ID
    processFireflyMcpMessage(f, now);
    drained++;
    if (g_debugMode && g_mcpListening) {
      const uint32_t canId = f.can_id & CAN_EFF_MASK;
      Serial.printf("[LISTEN250K%s] id=0x%05X dgn=0x%05X sa=%02X dlc=%u\n",
                    g_mcpFiltered ? "F" : "", canId, (canId >> 8) & 0x3FFFFUL,
                    static_cast<uint8_t>(canId & 0xFFU), f.can_dlc);
    }
  }
  uint32_t sharedAnyLast = 0;
  portENTER_CRITICAL(&g_sharedCanMux);
  sharedAnyLast = g_sharedCan.any250LastMs;
  portEXIT_CRITICAL(&g_sharedCanMux);
  if (sharedAnyLast != 0 && static_cast<int32_t>(sharedAnyLast - g_any250LastMs) > 0) {
    g_any250LastMs = sharedAnyLast;
  }
}

// ============================================================================
// Error handling (serial-only)
// ============================================================================
bool isBufferError(const char* message) {
  return strstr(message, "queue full") != nullptr ||
         strstr(message, "transmit failed") != nullptr ||
         strstr(message, "transmit abort failed") != nullptr ||
         strstr(message, "buffer") != nullptr;
}

void addErrorId(uint16_t id, const char* message) {
  g_totalErrorCount++;
  logError(id, message);
  if (strcmp(message, g_lastErrText) == 0) {
    g_lastErrRepeatCount++;
    snprintf(g_lastActionMsg, sizeof(g_lastActionMsg),
             "ERR (x%lu): %s", static_cast<unsigned long>(g_lastErrRepeatCount), g_lastErrText);
    return;
  }
  if (g_lastErrRepeatCount > 1) {
    Serial.printf("ERROR: (previous error repeated %lu times)\n",
                  static_cast<unsigned long>(g_lastErrRepeatCount));
  }
  snprintf(g_lastErrText, sizeof(g_lastErrText), "%s", message);
  g_lastErrRepeatCount = 1;
  Serial.printf("ERROR: %s\n", g_lastErrText);
  snprintf(g_lastActionMsg, sizeof(g_lastActionMsg), "ERR: %s", g_lastErrText);
}

void addError(const char* message) {
  addErrorId(ERR_OTHER, message);
}

// ============================================================================
// Serial command interface
// ============================================================================
// Shared MCP2515 loopback test for serial command and web /api/action.
// Returns true on PASS. detail always gets a readable result line.
bool mcpRunLoopback(char* detail, size_t detailSize) {
  if (g_liveMode) {
    snprintf(detail, detailSize, "[MCP LOOPBACK] Blocked: bridge is LIVE.");
    return false;
  }
  if (g_mcpTestActive) {
    snprintf(detail, detailSize, "[MCP LOOPBACK] Blocked: MCP test is running. Wait for it to finish.");
    return false;
  }
  if (phase != Phase::Monitor || g_mcpListening || g_forceOffActive) {
    snprintf(detail, detailSize, "[MCP LOOPBACK] Blocked: a test or run is in progress. Stop it first.");
    return false;
  }
  if (!g_mcpConfigured) {
    if (!mcpInitAny(true)) {
      mcpResetToIdle();
      snprintf(detail, detailSize,
               "[MCP LOOPBACK] FAIL: MCP2515 init failed (comms=%s, CANSTAT=0x%02X, EFLG=0x%02X)",
               g_mcpTestComms, g_mcpTestCanStat, g_mcpTestEflg);
      return false;
    }
  }
  if (!can) {
    snprintf(detail, detailSize, "[MCP LOOPBACK] FAIL: MCP not ready.");
    return false;
  }
  uint8_t stale = 0;
  bool ok = false;
  can_frame rx = {};
  MCP2515::ERROR mr = MCP2515::ERROR_OK;
  MCP2515::ERROR sr = MCP2515::ERROR_OK;
  MCP2515::ERROR rr = MCP2515::ERROR_NOMSG;
  {
    CanHwGuard guard;
    // Drain real bus frames left in the RX buffers. When listening is OFF the
    // bridge stops polling, but the MCP2515 (NORMAL mode) keeps receiving and
    // ACKing bus frames. Stale frames would otherwise be returned instead of the
    // loopback frame, or fill both buffers so the loopback frame is dropped.
    can->setNormalMode();
    delay(5);
    can_frame junk = {};
    while (stale < 32 && can->checkReceive()) {
      if (can->readMessage(&junk) != MCP2515::ERROR_OK) break;
      stale++;
    }
    can->clearRXnOVRFlags();
    mr = can->setLoopbackMode();
    if (mr == MCP2515::ERROR_OK) {
      delay(5);
      // Loopback ignores external RX, but a frame could have latched just before
      // the mode change; drain again so the test starts with empty buffers.
      while (stale < 40 && can->checkReceive()) {
        if (can->readMessage(&junk) != MCP2515::ERROR_OK) break;
        stale++;
      }
      can->clearRXnOVRFlags();
      // Use an ID that passes the Firefly DGN filter (0x19FFE098 = ambient frame).
      can_frame tx = {}; tx.can_id = 0x19FFE098UL | CAN_EFF_FLAG; tx.can_dlc = 4;
      tx.data[0]=0xDE; tx.data[1]=0xAD; tx.data[2]=0xBE; tx.data[3]=0xEF;
      sr = can->sendMessage(&tx);
      // Wait up to 40 ms for the loopback frame instead of one fixed 10 ms read.
      for (uint8_t tries = 0; tries < 20 && !ok; tries++) {
        delay(2);
        if (!can->checkReceive()) continue;
        rr = can->readMessage(&rx);
        if (rr == MCP2515::ERROR_OK && rx.can_id == tx.can_id && rx.can_dlc == tx.can_dlc &&
            rx.data[0] == tx.data[0] && rx.data[1] == tx.data[1] &&
            rx.data[2] == tx.data[2] && rx.data[3] == tx.data[3]) {
          ok = true;
        }
      }
    }
  }
  mcpRestoreIdleMode();
  { CanHwGuard guard; if (can) can->clearRXnOVRFlags(); }
  if (mr != MCP2515::ERROR_OK) {
    snprintf(detail, detailSize, "[MCP LOOPBACK] FAIL setLoopbackMode=%s", mcpErrorName(mr));
    return false;
  }
  const uint32_t rid = rx.can_id & CAN_EFF_MASK;
  if (ok) {
    snprintf(detail, detailSize, "[MCP LOOPBACK] PASS: frame sent and received back (id=0x%03X data=%02X%02X%02X%02X)",
             rid, rx.data[0], rx.data[1], rx.data[2], rx.data[3]);
  } else {
    snprintf(detail, detailSize, "[MCP LOOPBACK] FAIL: frame did not come back (send=%s recv=%s id=0x%03X dlc=%d data=%02X%02X%02X%02X stale=%u)",
             mcpErrorName(sr), mcpErrorName(rr), rid, rx.can_dlc,
             rx.data[0], rx.data[1], rx.data[2], rx.data[3], static_cast<unsigned>(stale));
  }
  return ok;
}

// D25-D26 pin loopback test (serial only). Remove the SN65HVD230 wires and
// fit a jumper directly between D25 and D26. Drives D25 as an output and reads
// D26 as an input. No CAN transceiver and no bus TX. Restores TWAI after the test.
bool twaiPinLoopback(char* detail, size_t detailSize) {
  if (g_liveMode || phase != Phase::Monitor || g_heatTestRunning || g_mcpTestActive ||
      g_mcpListening || g_listen500Active || g_forceOffActive || phase == Phase::Stopping) {
    snprintf(detail, detailSize, "[PIN LOOP] Blocked: stop all tests and LIVE first.");
    return false;
  }
  int lowRead = HIGH;
  int highRead = LOW;
  int mismatches = 0;
  {
    CanHwGuard guard;
    if (g_twaiTxQueue != nullptr) xQueueReset(g_twaiTxQueue);
    g_twaiClearReq = false;
    twai_stop();
    twai_driver_uninstall();
    g_fireflyTwaiReady = false;
  }
  pinMode(FIREFLY_TWAI_TX_PIN, OUTPUT);
  pinMode(FIREFLY_TWAI_RX_PIN, INPUT_PULLDOWN);
  digitalWrite(FIREFLY_TWAI_TX_PIN, LOW);
  delay(5);
  lowRead = digitalRead(FIREFLY_TWAI_RX_PIN);
  digitalWrite(FIREFLY_TWAI_TX_PIN, HIGH);
  delay(5);
  highRead = digitalRead(FIREFLY_TWAI_RX_PIN);
  for (int i = 0; i < 20; ++i) {
    const int level = (i & 1) ? HIGH : LOW;
    digitalWrite(FIREFLY_TWAI_TX_PIN, level);
    delay(1);
    if (digitalRead(FIREFLY_TWAI_RX_PIN) != level) mismatches++;
  }
  digitalWrite(FIREFLY_TWAI_TX_PIN, LOW);
  pinMode(FIREFLY_TWAI_TX_PIN, INPUT);
  pinMode(FIREFLY_TWAI_RX_PIN, INPUT);
  const bool ok = (lowRead == LOW && highRead == HIGH && mismatches == 0);
  const bool restored = twaiResetToIdle();
  snprintf(detail, detailSize,
           "[PIN LOOP] %s: D25-D26 jumper test: D25 LOW -> D26 %s, D25 HIGH -> D26 %s, toggles 20 with %d mismatches. TWAI restore %s.",
           ok ? "PASS" : "FAIL",
           lowRead == LOW ? "LOW" : "HIGH",
           highRead == HIGH ? "HIGH" : "LOW",
           mismatches, restored ? "OK" : "FAILED");
  return ok && restored;
}

void finishListen500(uint32_t now) {
  if (!g_listen500Active) return;
  g_listen500Active = false;
  const uint32_t elapsedMs = now - g_listen500StartMs;
  const uint32_t elapsedTenths = elapsedMs / 100UL;
  const unsigned long seconds = elapsedTenths / 10UL;
  const unsigned long tenth = elapsedTenths % 10UL;
  g_lastTestOk = (g_listen500Frames > 0);
  g_lastTestMs = now;
  snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "listen500");
  if (g_listen500Frames == 0) {
    snprintf(g_lastTestMsg, sizeof(g_lastTestMsg),
             "Heard no 500k frames in %lu.%lu s (stopped manually). Check heater power, CANH/CANL wiring, common ground and terminators.",
             seconds, tenth);
    Serial.printf("[TEST LISTEN500] FAIL: %s\n", g_lastTestMsg);
    setActionMsg("500k listen test failed: no frames heard. Check 500k wiring and power.");
  } else {
    snprintf(g_lastTestMsg, sizeof(g_lastTestMsg),
             "Heard %lu 500k frames in %lu.%lu s (stopped manually). Heater status 0x2C4: %lu. Heater heartbeat 0x625: %lu. Other IDs: %lu.%s",
             static_cast<unsigned long>(g_listen500Frames), seconds, tenth,
             static_cast<unsigned long>(g_listen500Status), static_cast<unsigned long>(g_listen500Alive),
             static_cast<unsigned long>(g_listen500Other),
             (g_listen500Status == 0 && g_listen500Alive == 0) ? " No heater frames seen." : "");
    Serial.printf("[TEST LISTEN500] PASS: %s\n", g_lastTestMsg);
    setActionMsg("500k listen test stopped. Frames heard; see Last Test Result.");
  }
}

// ============================================================================
// Serial test helpers for the dual-core / shared-file / battery changes
// ============================================================================
static void printCanCoreShared() {
  CanCoreStats s;
  sharedCanGetStats(s);
  const uint32_t now = millis();
  Serial.printf("[CANCORE] task=%s handle=%p core=%lu loops=%lu lastLoopAgeMs=%ld version=%lu\n",
                g_canCoreTaskHandle != nullptr ? "running" : "MISSING",
                static_cast<void*>(g_canCoreTaskHandle),
                static_cast<unsigned long>(s.core),
                static_cast<unsigned long>(s.loops),
                s.lastMs == 0 ? -1L : static_cast<long>(now - s.lastMs),
                static_cast<unsigned long>(s.version));
  Serial.printf("[CANCORE] rx250All=%lu queued=%lu popped=%lu dropped=%lu lastId=0x%05lX lastDgn=0x%05lX anyAgeMs=%ld\n",
                static_cast<unsigned long>(s.rx250All),
                static_cast<unsigned long>(s.q250),
                static_cast<unsigned long>(s.p250),
                static_cast<unsigned long>(s.d250),
                static_cast<unsigned long>(s.last250Id),
                static_cast<unsigned long>(s.last250Dgn),
                s.any250LastMs == 0 ? -1L : static_cast<long>(now - s.any250LastMs));
  Serial.printf("[CANCORE] rx500All=%lu queued=%lu popped=%lu dropped=%lu\n",
                static_cast<unsigned long>(s.rx500All),
                static_cast<unsigned long>(s.q500),
                static_cast<unsigned long>(s.p500),
                static_cast<unsigned long>(s.d500));
  Serial.printf("[CANCORE] tx500 queued=%lu sent=%lu drops=%lu mcpTx req=%lu ok=%lu fail=%lu\n",
                static_cast<unsigned long>(s.twaiQueued),
                static_cast<unsigned long>(s.twaiSent),
                static_cast<unsigned long>(s.twaiDrops),
                static_cast<unsigned long>(s.mcpReq),
                static_cast<unsigned long>(s.mcpOk),
                static_cast<unsigned long>(s.mcpFail));
  Serial.printf("[CANCORE] twaiStatus valid=%u msgsToTx=%lu txFailed=%lu txErr=%lu rxMissed=%lu busErr=%lu\n",
                static_cast<unsigned>(s.twaiValid),
                static_cast<unsigned long>(s.twaiMsgsToTx),
                static_cast<unsigned long>(s.twaiTxFailed),
                static_cast<unsigned long>(s.twaiTxErr),
                static_cast<unsigned long>(s.twaiRxMiss),
                static_cast<unsigned long>(s.twaiBusErr));
  if (s.battValid) {
    Serial.printf("[CANCORE] battery valid=1 volts=%.2f raw=%u sa=%02X priority=%u ageMs=%ld updates=%lu api=/api/battery\n",
                  static_cast<double>(static_cast<float>(s.battRaw) * 0.05f),
                  static_cast<unsigned>(s.battRaw),
                  static_cast<unsigned>(s.battSa),
                  static_cast<unsigned>(s.battPri),
                  static_cast<long>(now - s.battMs),
                  static_cast<unsigned long>(s.battUpdates));
  } else {
    Serial.println("[CANCORE] battery valid=0 (no 12 V DGN 1FFFD frame yet) api=/api/battery");
  }
  Serial.printf("[CANCORE] mcpConfigured=%d live=%d listen=%d mcpErr=0x%02X ovrEvents=%lu\n",
                g_mcpConfigured ? 1 : 0, g_liveMode ? 1 : 0, g_mcpListening ? 1 : 0,
                static_cast<unsigned>(s.mcpErr), static_cast<unsigned long>(s.mcpOvr));
  Serial.println("[CANCORE] softFilter=6 Firefly DGNs + 1FFFD (1FFE2,1FF9C,1FEF9,1FFE0,1FFE3,1FFF9,1FFFD) hw=accept-all");
}

static bool runCanFileTest(uint32_t seconds, char* msg, size_t msgSize) {
  if (seconds < 1) seconds = 1;
  if (seconds > 10) seconds = 10;
  CanCoreStats a;
  sharedCanGetStats(a);
  const uint32_t start = millis();
  while (millis() - start < seconds * 1000UL) {
    pollFireflyMcp2515(millis());
    receiveFireflyFrames();
    delay(10);
  }
  CanCoreStats b;
  sharedCanGetStats(b);
  const uint32_t loopsD = b.loops - a.loops;
  const uint32_t verD = b.version - a.version;
  const uint32_t rx250D = b.rx250All - a.rx250All;
  const uint32_t rx500D = b.rx500All - a.rx500All;
  const uint32_t q250D = b.q250 - a.q250;
  const uint32_t q500D = b.q500 - a.q500;
  const uint32_t p250D = b.p250 - a.p250;
  const uint32_t p500D = b.p500 - a.p500;
  const bool taskOk = (g_canCoreTaskHandle != nullptr) && loopsD > 0;
  const bool framesOk = (rx250D + rx500D + q250D + q500D) > 0;
  const bool fileOk = (verD > 0) || framesOk || (p250D + p500D) > 0;
  const bool ok = taskOk && fileOk;
  Serial.printf("[CANFILETEST] %s coreTask=%s loops=+%lu core=%lu window=%lus\n",
                ok ? "PASS" : "FAIL", taskOk ? "running" : "missing/stalled",
                static_cast<unsigned long>(loopsD), static_cast<unsigned long>(b.core),
                static_cast<unsigned long>(seconds));
  Serial.printf("[CANFILETEST] sharedFile version=+%lu rx250All=+%lu rx500All=+%lu q250=+%lu q500=+%lu popped250=+%lu popped500=+%lu drop250=+%lu drop500=+%lu\n",
                static_cast<unsigned long>(verD), static_cast<unsigned long>(rx250D),
                static_cast<unsigned long>(rx500D), static_cast<unsigned long>(q250D),
                static_cast<unsigned long>(q500D), static_cast<unsigned long>(p250D),
                static_cast<unsigned long>(p500D), static_cast<unsigned long>(b.d250 - a.d250),
                static_cast<unsigned long>(b.d500 - a.d500));
  if (!taskOk) {
    snprintf(msg, msgSize, "FAIL: CAN core task is not running or its loop counter did not move.");
  } else if (!fileOk) {
    if (!g_mcpConfigured && rx500D == 0) {
      snprintf(msg, msgSize, "FAIL: CAN core loop is running, but no frames entered the shared file. Run LISTEN250KF for 250k, or connect/power the 500k heater, then retry.");
    } else {
      snprintf(msg, msgSize, "FAIL: CAN core loop is running, but no frames entered the shared file in %lu s. Check bus traffic and wiring.", static_cast<unsigned long>(seconds));
    }
  } else {
    snprintf(msg, msgSize, "PASS: CAN core is populating the shared file (version +%lu, frames 250 +%lu, 500 +%lu).",
             static_cast<unsigned long>(verD), static_cast<unsigned long>(rx250D),
             static_cast<unsigned long>(rx500D));
  }
  Serial.printf("[CANFILETEST] %s\n", msg);
  return ok;
}

static void printBatteryShared() {
  CanCoreStats s;
  sharedCanGetStats(s);
  const uint32_t now = millis();
  if (s.battValid) {
    Serial.printf("[BATTERY] valid=1 voltage=%.2fV raw=%u sa=%02X priority=%u ageMs=%ld updates=%lu dgn=1FFFD api=http://192.168.4.1/api/battery readOnly=1\n",
                  static_cast<double>(static_cast<float>(s.battRaw) * 0.05f),
                  static_cast<unsigned>(s.battRaw), static_cast<unsigned>(s.battSa),
                  static_cast<unsigned>(s.battPri), static_cast<long>(now - s.battMs),
                  static_cast<unsigned long>(s.battUpdates));
  } else {
    Serial.println("[BATTERY] valid=0 voltage=none raw=none dgn=1FFFD api=http://192.168.4.1/api/battery readOnly=1 (no battery frame yet)");
  }
}

static bool runBatteryTest() {
  bool ok = true;
  auto check = [&](const char* name, bool good) {
    if (!good) ok = false;
    Serial.printf("[BATTERYTEST] %s %s\n", good ? "PASS" : "FAIL", name);
  };
  const uint8_t fAF[8] = {0xA1, 0x78, 0xFC, 0x00, 0xAF, 0x94, 0x35, 0x77};
  const uint8_t f9A[8] = {0xB1, 0x14, 0xFB, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
  const uint8_t f46[8] = {0x01, 0x78, 0x34, 0x04, 0xF4, 0x7C, 0x35, 0x77};
  uint16_t raw = 0;
  const bool okAF = batteryCandidateFromFrame(8, fAF, &raw) && raw == 252;
  check("0xAF frame -> raw 252 -> 12.60V", okAF && static_cast<int>(raw * 0.05f * 100 + 0.5f) == 1260);
  raw = 0;
  const bool ok9A = batteryCandidateFromFrame(8, f9A, &raw) && raw == 251;
  check("0x9A frame -> raw 251 -> 12.55V", ok9A && static_cast<int>(raw * 0.05f * 100 + 0.5f) == 1255);
  uint16_t rawBad = 0;
  check("0x46 frame 53.80V rejected", !batteryCandidateFromFrame(8, f46, &rawBad));
  check("short frame (<4 bytes) rejected", !batteryCandidateFromFrame(3, fAF, &rawBad));
  check("priority 20 accepted when empty", batteryCandidateTakesOver(false, 0, 20));
  check("priority 120 wins over 20", batteryCandidateTakesOver(true, 20, 120));
  check("priority 20 does not replace 120", !batteryCandidateTakesOver(true, 120, 20));
  CanCoreStats s;
  sharedCanGetStats(s);
  if (s.battValid) {
    Serial.printf("[BATTERYTEST] live valid=1 voltage=%.2fV raw=%u sa=%02X priority=%u ageMs=%ld\n",
                  static_cast<double>(static_cast<float>(s.battRaw) * 0.05f),
                  static_cast<unsigned>(s.battRaw), static_cast<unsigned>(s.battSa),
                  static_cast<unsigned>(s.battPri), static_cast<long>(millis() - s.battMs));
  } else {
    Serial.println("[BATTERYTEST] live valid=0 (decode checks above do not need the bus)");
  }
  Serial.printf("[BATTERYTEST] %s\n", ok ? "PASS" : "FAIL");
  return ok;
}

static bool runSoftFilterTest() {
  bool ok = true;
  auto check = [&](const char* name, bool good) {
    if (!good) ok = false;
    Serial.printf("[SOFTFILTERTEST] %s %s\n", good ? "PASS" : "FAIL", name);
  };
  const uint32_t want[] = {0x1FFE2UL, 0x1FF9CUL, 0x1FEF9UL, 0x1FFE0UL, 0x1FFE3UL, 0x1FFF9UL, 0x1FFFDUL};
  for (uint32_t d : want) {
    char line[80];
    snprintf(line, sizeof(line), "keep DGN %05lX", static_cast<unsigned long>(d));
    check(line, canDgnIsInteresting(d));
  }
  check("reject foreign DGN 0EBFF", !canDgnIsInteresting(0x0EBFFUL));
  check("reject other DGN 1FFFC", !canDgnIsInteresting(0x1FFFCUL));
  check("reject other DGN 1FED8", !canDgnIsInteresting(0x1FED8UL));
  Serial.println("[SOFTFILTERTEST] Hardware filters are off: MCP2515 runs accept-all; CAN core filters in software.");
  Serial.printf("[SOFTFILTERTEST] %s\n", ok ? "PASS" : "FAIL");
  return ok;
}

// DS18B20 1-Wire probe on D27 (GPIO 27). Read-only test, no CAN TX.
static bool runDs18b20Probe() {
  const uint8_t pin = DS18B20_PIN;
  OneWire ow(pin);
  uint8_t addr[8];
  uint8_t found[4][8];
  uint8_t count = 0;
  ow.reset_search();
  while (count < 4 && ow.search(addr)) {
    const bool crcOk = (OneWire::crc8(addr, 7) == addr[7]);
    Serial.printf("[DS18B20] ROM %02X%02X%02X%02X%02X%02X%02X%02X family=0x%02X crc=%s\n",
                  addr[0], addr[1], addr[2], addr[3], addr[4], addr[5], addr[6], addr[7],
                  addr[0], crcOk ? "OK" : "FAIL");
    if (crcOk) memcpy(found[count++], addr, 8);
    delay(2);
  }
  if (count == 0) {
    Serial.println("[DS18B20] No 1-Wire sensor found on D27 (GPIO 27). Check VDD=3V3, GND, DQ=D27, 4.7k pull-up to 3V3.");
    Serial.println("[DS18B20] FAIL");
    return false;
  }
  // Start conversion on all sensors (3-wire power, no parasite power).
  ow.reset();
  ow.skip();
  ow.write(0x44);
  delay(750);
  bool ok = true;
  for (uint8_t i = 0; i < count; i++) {
    uint8_t data[9] = {0};
    ow.reset();
    ow.select(found[i]);
    ow.write(0xBE);
    for (uint8_t j = 0; j < 9; j++) data[j] = ow.read();
    const bool crcOk = (OneWire::crc8(data, 8) == data[8]);
    const int16_t raw = static_cast<int16_t>((data[1] << 8) | data[0]);
    const float c = static_cast<float>(raw) * 0.0625f;
    const float f = c * 9.0f / 5.0f + 32.0f;
    Serial.printf("[DS18B20] sensor %u raw=%d temp=%.2f C (%.2f F) crc=%s\n",
                  static_cast<unsigned>(i + 1), static_cast<int>(raw),
                  static_cast<double>(c), static_cast<double>(f), crcOk ? "OK" : "FAIL");
    if (!crcOk) ok = false;
  }
  Serial.printf("[DS18B20] %s sensors=%u pin=D27\n", ok ? "PASS" : "FAIL", static_cast<unsigned>(count));
  return ok;
}

static void printTxQueueStats() {
  CanCoreStats s;
  sharedCanGetStats(s);
  const UBaseType_t freeSlots = (g_twaiTxQueue != nullptr) ? uxQueueSpacesAvailable(g_twaiTxQueue) : 0;
  Serial.printf("[TXQUEUE] twaiQueueFree=%u queued=%lu sent=%lu drops=%lu mcpReq=%lu mcpOk=%lu mcpFail=%lu\n",
                static_cast<unsigned>(freeSlots),
                static_cast<unsigned long>(s.twaiQueued),
                static_cast<unsigned long>(s.twaiSent),
                static_cast<unsigned long>(s.twaiDrops),
                static_cast<unsigned long>(s.mcpReq),
                static_cast<unsigned long>(s.mcpOk),
                static_cast<unsigned long>(s.mcpFail));
}

static void printSerialTestList() {
  Serial.println("[TESTLIST] Ordered serial tests (start simple, then old tests):");
  Serial.println("[TESTLIST] 1 CANCORE              - no TX: show CAN core task + shared file + battery + queues");
  Serial.println("[TESTLIST] 2 CANFILETEST 3        - no TX: prove CAN core fills shared file (run LISTEN250KF first for 250k)");
  Serial.println("[TESTLIST] 3 BATTERY / BATTERYTEST - no TX: live battery value + capture-frame decode checks");
  Serial.println("[TESTLIST] 4 SOFTFILTERTEST      - no TX: software 250k DGN filter (hardware accept-all)");
  Serial.println("[TESTLIST] 4b DS18B20             - no TX: 1-Wire temperature sensor probe on D27 (GPIO 27)");
  Serial.println("[TESTLIST] 5 TXQUEUE / TXQUEUETEST - TXQUEUE no TX; TXQUEUETEST sends one 0x60D via CAN core TX queue (TX)");
  Serial.println("[TESTLIST] 6 SELFTEST / STATUS / ERRLOG / DEBUG ON|OFF");
  Serial.println("[TESTLIST] 7 FRAMES 250K | FRAMES 500 RX | FRAMES 500 TX | CLEAR_FRAMES");
  Serial.println("[TESTLIST] 8 LISTEN250KF -> STATUS -> FRAMES 250K -> STOP_ALL (no TX)");
  Serial.println("[TESTLIST] 9 LISTEN250K -> STATUS -> FRAMES 250K -> STOP_ALL (no TX; all IDs)");
  Serial.println("[TESTLIST] 10 LISTEN500 -> wait -> STOP_ALL -> STATUS (no TX)");
  Serial.println("[TESTLIST] 11 MCP TEST (15 s, no bus TX) -> STOP_ALL; MCP LOOPBACK (internal loopback, no bus TX)");
  Serial.println("[TESTLIST] 12 MCPTX (TX: one Firefly panel heat OFF frame via CAN core MCP TX path; manual only)");
  Serial.println("[TESTLIST] 13 HB500 / WAKE500 / BURST500 (TX 500k via new TWAI queue; manual only)");
  Serial.println("[TESTLIST] 14 SEND_OFF / TEST_OFF / FORCE_OFF / FORCE_OFF_STOP (TX 500k; manual only)");
  Serial.println("[TESTLIST] 15 AMBIENT <F|OFF>; TEMP-ONLY-BRIDGE (TX); TEST_HEAT / OEM_HEAT / OEM_HEAT_FF / OEM_HEAT_DS (TX; phone/panel checks)");
  Serial.println("[TESTLIST] 16 SIM_COOLING ON|OFF; GO LIVE -> STATUS/FRAMES -> STOP_BRIDGE or STOP_BRIDGE_SILENT");
  Serial.println("[TESTLIST] 17 HELLO / HEAT / OFF (legacy TX); STEP_NEXT/STEP_PREV; RESET_PASSIVE (no TX)");
}

void processBridgeCmd(const char* cmd, const char* source) {
  const uint32_t now = millis();
  String cmdStr(cmd);
  cmdStr.toLowerCase();
  cmdStr.trim();
  const bool serialSource = (strcmp(source, "serial") == 0);
  g_webReplyOk = true;
  g_webReplyMsg[0] = '\0';
  g_noAckLatched = false;  // arm a fresh "No frame ACK" event for this command
  const auto recordReply = [&](const char* msg) {
    if (strncmp(msg, "[SERIAL] ok=1", 13) == 0) { g_webReplyOk = true; return; }
    if (strncmp(msg, "[SERIAL] ok=0", 13) == 0) {
      g_webReplyOk = false;
      const char* rest = msg + 13;
      while (*rest == ' ') rest++;
      if (*rest != '\0') snprintf(g_webReplyMsg, sizeof(g_webReplyMsg), "%s", rest);
      return;
    }
    if (msg[0] != '\0') snprintf(g_webReplyMsg, sizeof(g_webReplyMsg), "%s", msg);
  };
  // Test and command results go to serial for serial commands. When DEBUG is
  // ON, web-triggered commands print their results on serial too, so the
  // serial monitor can see every test result and stop result.
  const auto serialPrint = [&](const char* msg) {
    recordReply(msg);
    if (serialSource || g_debugMode) Serial.println(msg);
  };
  const auto serialPrintf = [&](const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char buf[256];
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    recordReply(buf);
    if (serialSource || g_debugMode) Serial.println(buf);
  };

  int sp = cmdStr.indexOf(' ');
  String cmdWord = (sp >= 0) ? cmdStr.substring(0, sp) : cmdStr;
  String cmdArgs = (sp >= 0) ? cmdStr.substring(sp + 1) : "";
  cmdArgs.trim();

  // While the safe stop (OFF) sequence is in progress, no TX or test-start
  // command may start. Wait for the heater to report IDLE.
  if (phase == Phase::Stopping &&
      (cmdWord == "mcp_test" || cmdWord == "mcp_loopback" || cmdWord == "listen250k" || cmdWord == "listen250kf" ||
       cmdWord == "hb500" || cmdWord == "wake500" || cmdWord == "burst500" || cmdWord == "listen500" || cmdWord == "send_off" || cmdWord == "test_off" ||
       cmdWord == "test_heat" || cmdWord == "oem_heat" || cmdWord == "oem_start_heat" || cmdWord == "oem_heat_ff" || cmdWord == "oem_ff" || cmdWord == "oem_heat_ds" || cmdWord == "oem_ds" || cmdWord == "oem_heat_ts" || cmdWord == "temp-only-bridge" || cmdWord == "test" || cmdWord == "heat" ||
       cmdWord == "hello" || cmdWord == "off" ||
       cmdWord == "txqueuetest" || cmdWord == "mcptx" || cmdWord == "mcptx_test" || cmdWord == "ffoff_test" ||
       cmdWord == "golive")) {
    // FORCE HEATER OFF (force_off / force_off_stop) is an emergency button,
    // not a test. It is excluded from test rules and is never blocked here.
    serialPrint("[TEST] Blocked: a stop (OFF) sequence is in progress. Wait for the heater to report IDLE.");
    serialPrint("[SERIAL] ok=0");
    return;
  }

  // Wi-Fi power control and BLE pairing commands. No CAN effect; always
  // allowed, also over USB serial when DEBUG is OFF (backup path).
  if (cmdWord == "wifi") {
    if (cmdArgs == "on") {
      if (!g_wirelessSwitchOn) {
        serialPrint("[WIFI] Blocked: wireless switch (D35) is OFF.");
        serialPrint("[SERIAL] ok=0");
        return;
      }
      if (g_wifiOn) {
        serialPrint("[WIFI] Already ON.");
      } else {
        requestWifiChange(true, WIFI_CHANGE_DELAY_MS);
        serialPrint("[WIFI] Turning ON. Saved; Wi-Fi stays on after reboot.");
      }
      serialPrint("[SERIAL] ok=1");
    } else if (cmdArgs == "off") {
      if (!g_wifiOn) {
        serialPrint("[WIFI] Already OFF.");
      } else {
        requestWifiChange(false, WIFI_CHANGE_DELAY_MS);
        serialPrint("[WIFI] Turning OFF. Saved; web page will disconnect. BLE app or serial 'wifi on' turns it back on.");
      }
      serialPrint("[SERIAL] ok=1");
    } else if (cmdArgs == "status") {
      serialPrintf("[WIFI] %s | wireless switch %s", g_wifiOn ? "ON" : "OFF",
                   g_wirelessSwitchOn ? "ON" : "OFF");
      serialPrint("[SERIAL] ok=1");
    } else {
      serialPrint("[WIFI] Use: wifi on | wifi off | wifi status");
      serialPrint("[SERIAL] ok=0");
    }
    return;
  }
  if (cmdWord == "stats" || cmdWord == "sendstats") {
    if (cmdArgs == "on" || cmdArgs == "off") {
      const bool want = (cmdArgs == "on");
      g_sendStats = want;
      saveSendStats(want);
      Serial.printf("[STATS] Send stats %s (saved). 250k data %s.\n",
                    want ? "ON" : "OFF", want ? "starts when not LIVE" : "stops when not LIVE");
      serialPrint("[SERIAL] ok=1");
    } else if (cmdArgs == "" || cmdArgs == "status") {
      serialPrintf("[STATS] Send stats %s | live %s | mcpConfigured %s",
                   g_sendStats ? "ON" : "OFF", g_liveMode ? "ON" : "OFF",
                   g_mcpConfigured ? "yes" : "no");
      serialPrint("[SERIAL] ok=1");
    } else {
      serialPrint("[STATS] Use: stats on | stats off | stats status");
      serialPrint("[SERIAL] ok=0");
    }
    return;
  }
  if (cmdWord == "paircode") {
    uint32_t code = 0;
    if (!parseBleCode(cmdArgs, code)) {
      serialPrint("[BLE] Pair code must be exactly 6 digits. Use: paircode 123456");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    if (code == g_blePairCode) {
      serialPrint("[BLE] Pair code unchanged.");
      serialPrint("[SERIAL] ok=1");
      return;
    }
    if (!saveBlePairCode(code)) {
      serialPrint("[BLE] NVS save failed.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    g_blePairCode = code;
    applyBlePairCode(code);
    serialPrintf("[BLE] Pair code set to %06lu. All paired phones were cleared.", static_cast<unsigned long>(code));
    serialPrint("[SERIAL] ok=1");
    return;
  }
  if (cmdWord == "pairclear") {
    if (g_bleStarted) {
      if (g_blePeerBdaValid) {
        const bool removed = NimBLEDevice::deleteBond(NimBLEAddress(g_blePeerBda, g_blePeerBdaType));
        g_blePeerBdaValid = false;
        serialPrintf("[BLE] Last paired phone bond removed (%s).", removed ? "OK" : "failed");
      } else {
        serialPrint("[BLE] No paired phone recorded; nothing to clear.");
      }
    } else {
      serialPrint("[BLE] BLE not started.");
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  // Serial debug gate: only DEBUG, HELP and KILOVER work when DEBUG is OFF.
  // Wi-Fi and pairing commands above are the backup path and always work.
  if (serialSource && !g_debugMode && cmdWord != "debug" && cmdWord != "help" && cmdWord != "kilover") {
    serialPrint("[DEBUG] Debug mode is disabled. Send 'DEBUG ON' to enable.");
    serialPrint("[SERIAL] ok=0");
    return;
  }

  // Shared running-test guard (serial and web): block a new test or test TX
  // while another test, run, stop or FORCE OFF is in progress. Stop, status
  // and manual reset commands stay allowed.
  {
    const bool heatRunning = (phase == Phase::Running && g_heatTestRunning);
    const bool stopping = (phase == Phase::Stopping);
    const bool testActive = (phase != Phase::Monitor) || g_mcpTestActive || g_mcpListening || g_forceOffActive || g_listen500Active;
    const bool startCmd = (cmdWord == "mcp_test" || cmdWord == "mcp_loopback" ||
                           cmdWord == "listen250k" || cmdWord == "listen250kf" ||
                           cmdWord == "hb500" || cmdWord == "wake500" || cmdWord == "burst500" || cmdWord == "listen500" ||
                           cmdWord == "test_heat" || cmdWord == "oem_heat" || cmdWord == "oem_start_heat" || cmdWord == "oem_heat_ff" || cmdWord == "oem_ff" || cmdWord == "oem_heat_ds" || cmdWord == "oem_ds" || cmdWord == "oem_heat_ts" || cmdWord == "temp-only-bridge" ||
                           cmdWord == "hello" || cmdWord == "heat" ||
                           cmdWord == "txqueuetest" || cmdWord == "mcptx" || cmdWord == "mcptx_test" || cmdWord == "ffoff_test" ||
                           (cmdWord == "send_off" && !heatRunning));
    if (g_heaterFaultLockout && startCmd && cmdWord != "send_off") {
      serialPrint("[TEST] Blocked: bridge is closed after a heater fault. Send GO LIVE to retry, or RESET_PASSIVE to clear.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    if (testActive && startCmd) {
      const char* what = stopping ? "a stop (OFF) sequence is in progress"
                       : heatRunning ? "a heat test is running"
                       : (phase == Phase::Hello) ? "HELLO is running"
                       : g_liveMode ? "the bridge is LIVE"
                       : g_mcpTestActive ? "the MCP2515 test is running"
                       : g_mcpListening ? "a 250k listen test is running"
                       : g_listen500Active ? "a 500k listen test is running"
                       : g_forceOffActive ? "FORCE OFF is running"
                       : "another test is running";
      char msg[180];
      snprintf(msg, sizeof(msg), "[TEST] Blocked: %s. Stop it first (STOP_ALL or STOP_BRIDGE).", what);
      if (startCmd) setTestResult(cmdWord.c_str(), false, "Blocked: %s. Stop the running test first.", what);
      serialPrint(msg);
      serialPrint("[SERIAL] ok=0");
      return;
    }
  }

  if (cmdWord == "debug") {
    if (cmdArgs == "on") {
      g_debugMode = true;
      if (g_prefs.begin(PREFS_NAMESPACE, false)) { g_prefs.putBool(PREFS_KEY_DEBUG, true); g_prefs.end(); }
      serialPrint("[DEBUG] Debug mode ON");
    } else if (cmdArgs == "off") {
      g_debugMode = false;
      if (g_prefs.begin(PREFS_NAMESPACE, false)) { g_prefs.putBool(PREFS_KEY_DEBUG, false); g_prefs.end(); }
      serialPrint("[DEBUG] Debug mode OFF");
    } else {
      serialPrintf("[DEBUG] Debug mode is %s", g_debugMode ? "ON" : "OFF");
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "help") {
    if (serialSource) {
      Serial.println("=== Kilo-Bridge Serial Commands ===");
      Serial.println("KILOVER             - Show firmware version");
      Serial.println("DEBUG ON/OFF        - Show or set serial debug mode (default ON, saved in NVS)");
      Serial.println("STATUS              - Full bridge status (includes ffSpReq, ffSpOor, livePending)");
      Serial.println("CANCORE / CANFILE   - Show CAN core task, shared data file, queues, battery (no TX)");
      Serial.println("CANFILETEST [S]     - Prove CAN core fills shared file for S seconds, default 3 (no TX; needs bus/listen)");
      Serial.println("BATTERY             - Show shared battery voltage and API path (no TX)");
      Serial.println("BATTERYTEST         - Check battery decode with capture frames (no TX)");
      Serial.println("SOFTFILTERTEST      - Check software 250k DGN filter, hardware accept-all (no TX)");
      Serial.println("DS18B20             - Read DS18B20 1-Wire sensor(s) on D27 (no TX)");
      Serial.println("TXQUEUE             - Show TX queue and CAN core queue counters (no TX)");
      Serial.println("TXQUEUETEST         - Send one 0x60D via CAN core TX queue and verify (TX; manual only)");
      Serial.println("MCPTX               - Send Firefly panel heat OFF frame via CAN core MCP TX path (TX; manual only)");
      Serial.println("TESTLIST / SERIALTEST - Print ordered test list (new dual-core tests + old tests)");
      Serial.println("SELFTEST            - Built-in checks of setpoint, timers, battery, filter, dual-core setup (no TX)");
      Serial.println("ERRLOG              - Show persistent error log (100 entries max)");
      Serial.println("ERRLOG_CLEAR        - Clear persistent error log (manual only; old name ERRCLEAR still works)");
      Serial.println("FRAMES 250K / RX    - Dump recent 250k MCP2515 Firefly frames");
      Serial.println("FRAMES 500 [RX|TX]  - Dump recent 500k heater frames and age");
      Serial.println("LISTEN250KF         - Listen 250k Firefly IDs only (filter active, no TX)");
      Serial.println("LISTEN250K          - Listen 250k all IDs (accept-all test, no TX)");
      Serial.println("MCP TEST            - 15 s MCP2515 init/recovery test (no bus TX)");
      Serial.println("MCP LOOPBACK        - MCP2515 internal loopback test (no bus TX)");
      Serial.println("STOP_ALL            - Stop tests/listening, no stop frame sent");
      Serial.println("STOP_ALL_AND_OFF    - Stop tests/listening and queue 500k OFF (TX; manual only)");
      Serial.println("HB500 / WAKE500     - Queue one 0x60D heartbeat/wake frame on 500k (TX; HB500 is manual only)");
      Serial.println("BURST500            - Send one 87 ms 0x60D wake burst like OEM LIVE wake (TX)");
      Serial.println("LISTEN500           - Listen to the 500k bus, no TX, until Stop all tests, then show what was heard");
      Serial.println("TEST_OFF            - Stop tests/listening and queue 500k OFF probe (TX; manual only)");
      Serial.println("SEND_OFF            - Queue 500k OFF command group (TX)");
      Serial.println("FORCE_OFF           - Start OFF-until-idle sequence (TX)");
      Serial.println("FORCE_OFF_STOP      - Stop LIVE then start OFF-until-idle (TX)");
      Serial.println("TEST_HEAT [F] [AMB] - Start 500k heat test at F with fake ambient AMB (TX; wakes silent heater with burst)");
      Serial.println("OEM_HEAT [F] [AMB]  - OEM start heat: listen 2 s first, then OEM start sequence at F with fake ambient AMB (TX)");
      Serial.println("OEM_HEAT_FF [F]     - OEM heat with FF ambient: listen 2 s and check Firefly ambient; fails to start if none (TX)");
      Serial.println("OEM_HEAT_DS [F]     - OEM heat with DS18B20 ambient on D27: listen 2 s and check the sensor; fails to start if none (TX)");
      Serial.println("AMBIENT [F|OFF]     - Set or clear fake ambient temp F for test_heat (41-100 F; no TX)");
      Serial.println("TEMP-ONLY-BRIDGE    - Queue 0x54 room-temp-only frame (TX)");
      Serial.println("SIM_COOLING ON/OFF  - Toggle simulated AC cooling (manual only; old name TEST COOL still works)");
      Serial.println("GO LIVE / GOLIVE    - Start LIVE bridge (500k TX; tests disabled)");
      Serial.println("STOP_BRIDGE         - Stop LIVE/tests. Sends OFF until heater idle unless heater is known idle (old names PAUSE/STOP work)");
      Serial.println("STOP_BRIDGE_SILENT  - Stop at once with NO OFF frames (manual only; heater may keep running)");
      Serial.println("OFF                 - Stop HELLO/HEAT sequence (manual only)");
      Serial.println("HELLO / HEAT        - Legacy 500k wake / heat commands (TX; manual only)");
      Serial.println("STEP_NEXT/STEP_PREV - Move commissioning step forward/back (manual only; old names NEXT/PREV still work)");
      Serial.println("CLEAR_FRAMES        - Clear recent frame buffers (manual only; old name CLEAR still works)");
      Serial.println("RESET_PASSIVE       - HARD reset to passive listen (manual only). Cancels a run or stop at once and sends NO OFF frames. Use STOP_BRIDGE or FORCE_OFF if the heater may be running. Old name RESET still works.");
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  // --- Diagnostics and logs ---
  if (cmdWord == "status") {
    printStatus();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "cancore" || cmdWord == "canfile" || cmdWord == "shared") {
    printCanCoreShared();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "canfiletest" || cmdWord == "sharedtest" || cmdWord == "cancoretest") {
    uint32_t secs = cmdArgs.length() > 0 ? static_cast<uint32_t>(cmdArgs.toInt()) : 3;
    char msg[220];
    bool ok = runCanFileTest(secs, msg, sizeof(msg));
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "battery" || cmdWord == "batt") {
    printBatteryShared();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "batterytest" || cmdWord == "battest") {
    bool ok = runBatteryTest();
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "softfiltertest" || cmdWord == "filtertest" || cmdWord == "canfiltertest") {
    bool ok = runSoftFilterTest();
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "ds18b20" || cmdWord == "temp_sensor") {
    bool ok = runDs18b20Probe();
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "txqueue" || cmdWord == "queue") {
    printTxQueueStats();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "txqueuetest") {
    if (g_liveMode) { serialPrint("[TXQUEUETEST] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    CanCoreStats a;
    sharedCanGetStats(a);
    const uint8_t hb[8] = {0x0D, 0x10, 0x79, 0xAC, 0x0A, 0x20, 0x70, 0x00};
    const bool sent = sendLiveFrame(0x60D, hb, 8, "0x60D");
    const uint32_t start = millis();
    CanCoreStats b = a;
    while (millis() - start < 500) {
      sharedCanGetStats(b);
      if (b.twaiSent > a.twaiSent) break;
      delay(5);
    }
    const bool queued = (b.twaiQueued > a.twaiQueued);
    const bool coreSent = (b.twaiSent > a.twaiSent);
    const bool ok = sent && queued && coreSent;
    char msg[180];
    snprintf(msg, sizeof(msg),
             "%s: app queue=%s (+%lu), CAN core sent=%s (+%lu), drops=%lu. Test frame 0x60D (TX).",
             ok ? "PASS" : "FAIL", sent ? "OK" : "FAIL",
             static_cast<unsigned long>(b.twaiQueued - a.twaiQueued),
             coreSent ? "OK" : "TIMEOUT",
             static_cast<unsigned long>(b.twaiSent - a.twaiSent),
             static_cast<unsigned long>(b.twaiDrops - a.twaiDrops));
    setTestResult("txqueuetest", ok, "%s", msg);
    setActionMsg(ok ? "TX queue test PASS: CAN core sent the queued frame." : "TX queue test FAIL.");
    serialPrintf("[TXQUEUETEST] %s", msg);
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "mcptx" || cmdWord == "mcptx_test" || cmdWord == "ffoff_test") {
    if (g_liveMode) { serialPrint("[MCPTX] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    const bool wasConfigured = g_mcpConfigured;
    if (!wasConfigured) {
      pinMode(CAN_CS_PIN, OUTPUT);
      digitalWrite(CAN_CS_PIN, HIGH);
      pinMode(CAN_INT_PIN, INPUT_PULLUP);
      { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
      if (!mcpInitAny(true)) {
        setTestResult("mcptx", false, "MCP2515 init failed; cannot test the 250k TX path.");
        serialPrint("[MCPTX] FAIL: MCP2515 init failed.");
        serialPrint("[SERIAL] ok=0");
        return;
      }
    }
    CanCoreStats a;
    sharedCanGetStats(a);
    const bool sent = sendFireflyHeatOff();
    CanCoreStats b;
    sharedCanGetStats(b);
    const bool routeOk = (b.mcpReq > a.mcpReq);
    const bool ok = sent && routeOk;
    if (!wasConfigured && !g_liveMode && !g_mcpListening && !g_mcpTestActive) mcpResetToIdle();
    char msg[180];
    snprintf(msg, sizeof(msg),
             "%s: MCP2515 TX via CAN core=%s, requests +%lu, ok +%lu, fail +%lu. Frame 1FEF9 panel heat OFF (250k TX).",
             ok ? "PASS" : "FAIL", sent ? "OK" : "FAIL",
             static_cast<unsigned long>(b.mcpReq - a.mcpReq),
             static_cast<unsigned long>(b.mcpOk - a.mcpOk),
             static_cast<unsigned long>(b.mcpFail - a.mcpFail));
    setTestResult("mcptx", ok, "%s", msg);
    setActionMsg(ok ? "MCPTX PASS: CAN core sent the 250k frame." : "MCPTX FAIL.");
    serialPrintf("[MCPTX] %s", msg);
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "testlist" || cmdWord == "serialtest") {
    printSerialTestList();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "selftest") {
    uint16_t pass = 0;
    uint16_t fail = 0;
    auto check = [&](const char* name, bool ok) {
      if (ok) pass++; else fail++;
      Serial.printf("[SELFTEST] %s %s\n", ok ? "PASS" : "FAIL", name);
    };
    check("raw 41F->50", fahrenheitToHeaterSetpointRaw(41) == 50);
    check("raw 75F->239", fahrenheitToHeaterSetpointRaw(75) == 239);
    check("raw 100F->378", fahrenheitToHeaterSetpointRaw(100) == 378);
    check("raw 40F no clamp->45", fahrenheitToHeaterSetpointRaw(40) == 45);
    check("raw 110F no clamp->434", fahrenheitToHeaterSetpointRaw(110) == 434);
    check("raw 65F->184", fahrenheitToHeaterSetpointRaw(65) == 184);
    check("raw 70F->212", fahrenheitToHeaterSetpointRaw(70) == 212);
    check("test setpoint limit 41-100F", TEST_SETPOINT_MIN_F == 41 && TEST_SETPOINT_MAX_F == 100);
    check("setpoint reject 40F", !setpointInRange(40));
    check("setpoint allow 41F", setpointInRange(41));
    check("setpoint allow 100F", setpointInRange(100));
    check("setpoint reject 101F", !setpointInRange(101));
    check("firefly clamp -20C->45F", celsiusToClampedFahrenheit(-20.0f) == 45);
    check("firefly clamp 50C->99F", celsiusToClampedFahrenheit(50.0f) == 99);
    check("room stale 20s", ROOM_STALE_MS == 20000UL);
    check("room timeout 60s", ROOM_TIMEOUT_MS == 60000UL);
    check("thermostat stale 120s", THERMOSTAT_STALE_MS == 120000UL);
    check("test room lost 15s <= room stale", TEST_HEAT_ROOM_LOST_MS == 15000UL && TEST_HEAT_ROOM_LOST_MS <= ROOM_STALE_MS);
    check("OFF settle 15s", OFF_SETTLE_MS == 15000UL);
    check("setpoint settle 30s", SETPOINT_SETTLE_MS == 30000UL);
    check("250k start wait 60s", LIVE_250K_START_WAIT_MS == 60000UL);
    check("250k loss wait 30s", LIVE_250K_LOSS_WAIT_MS == 30000UL);
    check("250k accept-all 12s", LIVE_250K_ACCEPT_ALL_MS == 12000UL);
    check("250k any wait 60s", LIVE_250K_ANY_WAIT_MS == 60000UL);
    check("250k retest 60s", LIVE_250K_RETEST_MS == 60000UL);
    check("250k wait order ok", LIVE_250K_LOSS_WAIT_MS >= LIVE_250K_ACCEPT_ALL_MS && LIVE_250K_ANY_WAIT_MS >= LIVE_250K_START_WAIT_MS && THERMOSTAT_STALE_MS >= LIVE_250K_START_WAIT_MS);
    check("idle sleep 10s", LIVE_IDLE_SLEEP_MS == 10000UL);
    check("init delay 2s", LIVE_INIT_DELAY_MS == 2000UL);
    check("wake burst 87ms", LIVE_WAKE_BURST_US == 87000UL);
    check("error log cap 100", ERR_LOG_MAX == 100);
    check("error rate limit 60s", ERR_RATE_LIMIT_MS == 60000UL);
    check("LIVE heat start timeout 4 min", LIVE_HEAT_START_TIMEOUT_MS == 240000UL);
    check("LIVE heater fault grace 15s", LIVE_HEATER_FAULT_GRACE_MS == 15000UL);
    check("LIVE heater lost timeout 4 min", LIVE_HEATER_LOST_TIMEOUT_MS == 240000UL);
    check("FF heat OFF retry 30s", FF_HEAT_OFF_RETRY_MS == 30000UL);
    bool allErrNames = true;
    for (uint16_t id = 1; id <= 23; ++id) {
      if (strcmp(errorLogName(id), "Unknown") == 0) allErrNames = false;
    }
    check("error names set 1-23", allErrNames);
    check("notify_pin GPIO 33", notify_pin == 33);
    check("notify blink codes 1-17", notifyBlinkCount(ERR_SETPOINT_RANGE) == 1 &&
          notifyBlinkCount(ERR_MCP_INIT) == 10 && notifyBlinkCount(ERR_ESP_RESET) == 17 &&
          notifyBlinkCount(ERR_FF_HEAT_OFF) == 0);
    check("notify rate default 0.5s", NOTIFY_RATE_DEFAULT_MS == 500 && NOTIFY_RATE_MIN_MS == 100 && NOTIFY_RATE_MAX_MS == 5000);
    check("notify multi gap 3x", NOTIFY_MULTI_GAP_FACTOR == NOTIFY_GAP_FACTOR * 3);
    const uint8_t battAF[8] = {0xA1, 0x78, 0xFC, 0x00, 0xAF, 0x94, 0x35, 0x77};
    const uint8_t batt9A[8] = {0xB1, 0x14, 0xFB, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
    const uint8_t batt46[8] = {0x01, 0x78, 0x34, 0x04, 0xF4, 0x7C, 0x35, 0x77};
    uint16_t selftestRaw = 0;
    check("battery capture 0xAF raw 252", batteryCandidateFromFrame(8, battAF, &selftestRaw) && selftestRaw == 252);
    selftestRaw = 0;
    check("battery capture 0x9A raw 251", batteryCandidateFromFrame(8, batt9A, &selftestRaw) && selftestRaw == 251);
    selftestRaw = 0;
    check("battery capture 0x46 rejected", !batteryCandidateFromFrame(8, batt46, &selftestRaw));
    check("battery priority 120 wins", batteryCandidateTakesOver(true, 20, 120) && !batteryCandidateTakesOver(true, 120, 20) && batteryCandidateTakesOver(false, 0, 20));
    check("software filter keeps Firefly DGNs + 1FFFD",
          canDgnIsInteresting(0x1FFE2UL) && canDgnIsInteresting(0x1FF9CUL) &&
          canDgnIsInteresting(0x1FEF9UL) && canDgnIsInteresting(0x1FFE0UL) &&
          canDgnIsInteresting(0x1FFE3UL) && canDgnIsInteresting(0x1FFF9UL) &&
          canDgnIsInteresting(0x1FFFDUL));
    check("software filter rejects foreign DGNs",
          !canDgnIsInteresting(0x0EBFFUL) && !canDgnIsInteresting(0x1FFFCUL) &&
          !canDgnIsInteresting(0x1FED8UL));
    check("shared rings 250k=128 500k=64", CAN_RX250_RING_SIZE == 128 && CAN_RX500_RING_SIZE == 64);
    check("dual-core task and queues ready",
          g_canCoreTaskHandle != nullptr && g_twaiTxQueue != nullptr &&
          g_mcpTxReqSem != nullptr && g_mcpTxDoneSem != nullptr && g_canHwMutex != nullptr);
    Serial.printf("[SELFTEST] SUMMARY pass=%u fail=%u\n", static_cast<unsigned>(pass), static_cast<unsigned>(fail));
    serialPrint(fail == 0 ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "errlog") {
    serialPrintf("[ERRLOG] %u entries, boot %u:",
                 static_cast<unsigned>(g_errLogCount), static_cast<unsigned>(g_errBoot));
    for (size_t i = 0; i < g_errLogCount; ++i) {
      const ErrorLogEntry& e = g_errLog[i];
      char line[160];
      snprintf(line, sizeof(line),
               "[ERRLOG] #%u %s x%u | boot %u | first +%lus | last +%lus | %s",
               static_cast<unsigned>(i + 1), errorLogName(e.id),
               static_cast<unsigned>(e.count), static_cast<unsigned>(e.boot),
               static_cast<unsigned long>(e.firstUpS > 0 ? e.firstUpS - 1 : 0),
               static_cast<unsigned long>(e.lastUpS > 0 ? e.lastUpS - 1 : 0), e.detail);
      serialPrint(line);
    }
    if (g_errLogCount == 0) serialPrint("[ERRLOG] Log is empty.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "errclear" || cmdWord == "errlog_clear") {
    g_errLogCount = 0;
    memset(g_errLog, 0, sizeof(g_errLog));
    memset(g_errLastCallMs, 0, sizeof(g_errLastCallMs));
    errorLogSave();
    notifyClear();
    serialPrint("[ERRLOG] Cleared.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "frames") {
    const char* target = cmdArgs.c_str();
    const bool is250 = (strcmp(target, "250k") == 0 || strcmp(target, "250K") == 0 ||
                        strcmp(target, "rx") == 0 || strcmp(target, "RX") == 0);
    const bool is500 = (strcmp(target, "500") == 0 || strcmp(target, "500 rx") == 0 ||
                        strcmp(target, "500 RX") == 0 || strcmp(target, "500 tx") == 0 ||
                        strcmp(target, "500 TX") == 0);
    if (is250) {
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
      serialPrint("[SERIAL] ok=1");
    } else if (is500) {
      const bool wantRx = (strcmp(target, "500 tx") != 0 && strcmp(target, "500 TX") != 0);
      const bool wantTx = (strcmp(target, "500 rx") != 0 && strcmp(target, "500 RX") != 0);
      const uint32_t nowMs = millis();
      auto dumpFrame = [&](const char* dir, const RecentFrame& rf) {
        char hex[32];
        size_t hp = 0;
        for (uint8_t b = 0; b < rf.dlc && b < 8; ++b) {
          hp += snprintf(hex + hp, sizeof(hex) - hp, "%02X%s", rf.data[b], (b + 1 < rf.dlc) ? " " : "");
        }
        serialPrintf("[FRAMES] 500 %s 0x%03lX age=%lums: %s", dir,
                     static_cast<unsigned long>(rf.id & 0x7FFUL),
                     static_cast<unsigned long>(nowMs - rf.ms), hex);
      };
      bool any = false;
      if (wantRx) {
        for (uint8_t i = 0; i < RECENT_RX_SLOTS; ++i) {
          const RecentFrame& rf = g_recentRx[(g_recentRxHead + i) % RECENT_RX_SLOTS];
          if (rf.id == 0) continue;
          any = true;
          dumpFrame("RX", rf);
        }
      }
      if (wantTx) {
        for (uint8_t i = 0; i < RECENT_TX_SLOTS; ++i) {
          const RecentFrame& rf = g_recentTx[(g_recentTxHead + i) % RECENT_TX_SLOTS];
          if (rf.id == 0) continue;
          any = true;
          dumpFrame("TX", rf);
        }
      }
      if (!any) serialPrint("[FRAMES] No 500k frames yet.");
      serialPrint("[SERIAL] ok=1");
    } else {
      serialPrint("[FRAMES] Usage: FRAMES 250K | RX | 500 [RX|TX]");
      serialPrint("[SERIAL] ok=0");
    }
    return;
  }

  if (cmdWord == "force_off") {
    // In LIVE: continues LIVE and resumes normal bridging after idle.
    // Not LIVE: starts the OFF sequence from passive listen.
    startForceOff();
    serialPrint("[FORCE OFF] OK: started OFF sequence.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "force_off_stop") {
    // Option 1 from the LIVE Force OFF popup: stop LIVE first, then send OFF.
    if (g_liveMode || g_phase == BridgePhase::LIVE) {
      g_wakeActive = false;
      g_liveSleeping = false;
      g_heatBlockUntilMs = 0;
      g_liveMode = false;
      g_liveHold = false;
      g_issue250 = false;
      g_issue500 = false;
      g_issue250Msg[0] = '\0';
      g_issue500Msg[0] = '\0';
      g_phase = BridgePhase::PASSIVE_LISTEN;
      g_mcpListening = false;
      g_mcpFiltered = false;
      mcpResetToIdle();
      saveLiveState(false);
      clearTxQueue();
      phase = Phase::Monitor;
      twaiResetToIdle();
    }
    startForceOff();
    setActionMsg("LIVE stopped. Force OFF running: sending OFF until heater reports idle.");
    serialPrint("[FORCE OFF] OK: LIVE stopped; started OFF sequence.");
    serialPrint("[SERIAL] ok=1");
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
    // GO LIVE during a heat test: stop the test with the normal OFF-until-idle
    // shutdown first, then start LIVE automatically (pending LIVE).
    if (!g_liveMode && phase == Phase::Running && g_heatTestRunning) {
      g_pendingLiveAfterTestStop = true;
      beginStopping("GO LIVE request: stop heat test first");
      setActionMsg("LIVE pending: stopping heat test with OFF until idle, then LIVE starts.");
      Serial.println("[LIVE] Pending LIVE: heat test stopping with OFF until idle.");
      serialPrint("[LIVE] Pending LIVE: heat test stopping with OFF until idle, then LIVE starts.");
      serialPrint("[SERIAL] ok=1");
      return;
    }
    // Initialize MCP2515 + acceptance filter on the transition to LIVE so the
    // bridge stays silent at boot until the operator explicitly goes live.
    if (!g_liveMode) {
      // Send stats may already have the 250k chip in the same NORMAL accept-all
      // mode. Keep it running so GO LIVE does not drop any 250k frames.
      if (!g_mcpConfigured) {
        pinMode(CAN_CS_PIN, OUTPUT);
        digitalWrite(CAN_CS_PIN, HIGH);
        pinMode(CAN_INT_PIN, INPUT_PULLUP);
        { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
        if (mcpInitAny(true)) {
          Serial.println("MCP2515 ready on 250k Firefly bus (NORMAL, accept-all; software filter in CAN core).");
        } else {
          // Do not abort GO LIVE. The 250k issue is shown on the Bridge page and
          // init is retried every 5 s while LIVE waits.
          mcpResetToIdle();
          Serial.println("MCP2515 init failed on GO LIVE; LIVE will wait and retry.");
          logError(ERR_MCP_INIT, "MCP2515 init failed");
        }
      }
      twaiResetToIdle();
    }
    // GO LIVE disables all tests and clears any test or blocking state.
    g_heaterFaultLockout = false;  // operator retry after a heater fault stop
    g_simCoolingTest = false;
    g_mcpTestActive = false;
    g_mcpListening = false;
    g_mcpFiltered = false;
    g_heatTestRunning = false;
    g_heatSetpointRaw = 0;
    g_oemHeatTest = false;
    g_oemFfAmbientTest = false;
    g_oemDsAmbientTest = false;
    g_listen500Active = false;
    if (phase == Phase::Monitor || phase == Phase::Hello) {
      startLiveRun(false);
      setActionMsg("GO LIVE active. Bridge page open; tests are disabled.");
    } else {
      g_liveMode = true;
      g_phase = BridgePhase::LIVE;
      g_heatTestRunning = false;
      g_heatSetpointRaw = 0;
      g_liveHeatOn = false;
      g_liveSleeping = false;
      g_liveSchedInit = false;
      g_live250AcceptAllActive = false;
      g_live250AcceptAllStartMs = 0;
      g_live250NextTestMs = 0;
      g_live250AnySeen = false;
      g_250StopHeat = false;
      clearFireflyLiveData();
      g_liveIdleSinceMs = millis();
      g_liveOffSinceMs = millis();
      saveLiveState(true);
      setActionMsg("GO LIVE active. Bridge page open; tests are disabled.");
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  // STOP_BRIDGE: stop LIVE/tests and return to passive listen. If the heater
  // may be running (not fresh plain idle), send OFF + heartbeat until it
  // reports idle, or 7 min pass. Old names PAUSE and STOP still work.
  // STOP_BRIDGE_SILENT: stop at once with no OFF (manual only). The heater may
  // keep running. In the UI this is a separate choice in the stop popup.
  if (cmdWord == "pause" || cmdWord == "stop" || cmdWord == "stop_bridge" || cmdWord == "stop_bridge_silent") {
    const bool silent = (cmdWord == "stop_bridge_silent");
    const bool knownIdle = heaterFresh(now) && heater_state == 0x03 && heater_substate == 0 && heater_fault == 0;
    // A stop button must work during an OFF shutdown too. Keep the safe OFF
    // sequence running on a normal stop; cancel it at once on the silent choice.
    if (!silent && (phase == Phase::Stopping || g_forceOffActive)) {
      setActionMsg("Already sending OFF until the heater reports IDLE.");
      serialPrint("[STOP BRIDGE] Already stopping. Sending OFF until the heater reports IDLE.");
      serialPrint("[SERIAL] ok=1");
      return;
    }
    g_pendingLiveAfterTestStop = false;
    g_forceOffActive = false;
    g_wakeActive = false;
    g_liveSleeping = false;
    g_heatBlockUntilMs = 0;
    g_liveMode = false;
    g_liveHold = false;
    g_issue250 = false;
    g_issue500 = false;
    g_issue250Msg[0] = '\0';
    g_issue500Msg[0] = '\0';
    g_phase = BridgePhase::PASSIVE_LISTEN;
    g_mcpListening = false;
    g_mcpFiltered = false;
    g_simCoolingTest = false;
    g_mcpTestActive = false;
    g_listen500Active = false;
    mcpResetToIdle();
    if (phase == Phase::Running) {
      if (silent || knownIdle) {
        // Silent stop, or the heater is already fresh plain idle: no OFF needed.
        g_heatTestRunning = false;
        g_heatSetpointRaw = 0;
        clearTxQueue();
        phase = Phase::Monitor;
        twaiResetToIdle();
      } else {
        beginStopping("operator stop bridge");
      }
    } else if (phase == Phase::Hello) {
      clearTxQueue();
      phase = Phase::Monitor;
      twaiResetToIdle();
    } else if (phase == Phase::Stopping) {
      // Silent stop during an OFF shutdown: cancel it now and send no more frames.
      g_heatTestRunning = false;
      g_heatSetpointRaw = 0;
      clearTxQueue();
      phase = Phase::Monitor;
      twaiResetToIdle();
    } else if (phase == Phase::Monitor) {
      clearTxQueue();
      phase = Phase::Monitor;
      twaiResetToIdle();
    }
    saveLiveState(false);
    if (silent) {
      setActionMsg("Bridge stopped silently: no OFF sent. Heater may still be running.");
      serialPrint("[STOP BRIDGE] Stopped silently. No OFF sent. Heater may still be running.");
    } else if (phase == Phase::Stopping) {
      setActionMsg("Bridge stopped. Sending OFF until the heater reports idle.");
      serialPrint("[STOP BRIDGE] Sending OFF until the heater reports idle.");
    } else {
      setActionMsg("Bridge stopped. Returned to passive listen (heater was idle or no run).");
      serialPrint("[STOP BRIDGE] Stopped. Returned to passive listen.");
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "hello") {
    serialPrint(mcpStartHello() ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "heat") {
    serialPrint(mcpStartHeat() ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "off") {
    mcpStop();
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if ((cmdWord == "test" && cmdArgs.startsWith("cool")) || cmdWord == "sim_cooling") {
    if (g_liveMode) { serialPrint("[TEST COOL] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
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
    if (g_liveMode) { serialPrint("[MCP TEST] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    if (g_mcpTestActive) {
      serialPrint("[MCP TEST] Already running.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    g_simCoolingTest = false;
    g_mcpListening = false;
    g_mcpFiltered = false;
    mcpProbeComms();
    g_mcpTestActive = true;
    g_mcpTestStartMs = now;
    g_mcpTestNextTryMs = now + 250;
    g_mcpTestAttempts = 0;
    g_mcpTestFailStreak = 0;
    g_mcpTestRecovery = 0;
    g_mcpTestOk = false;
    g_mcpTestLastOk = false;
    snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "Starting MCP2515 test (15s), comms=%s", g_mcpTestComms);
    serialPrint("[MCP TEST] Started: MCP2515 self-test runs for 15 seconds.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "mcp_loopback") {
    char lb[160];
    bool ok = mcpRunLoopback(lb, sizeof(lb));
    setTestResult("mcp_loopback", ok, "%s", lb);
    serialPrint(lb);
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "pinloop" || cmdWord == "pin_loop" || cmdWord == "twai_loop" || cmdWord == "d25d26") {
    char pl[192];
    bool ok = twaiPinLoopback(pl, sizeof(pl));
    setTestResult("pinloop", ok, "%s", pl);
    serialPrint(pl);
    serialPrint(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "hb500") {
    if (g_liveMode) { serialPrint("[TEST HB500] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    queueHeartbeat();
    setTestResult("hb500", true, "Queued one 0x60D heartbeat frame on the 500k heater bus. No OFF was sent.");
    setActionMsg("Queued 0x60D heartbeat on 500k heater bus.");
    serialPrint("[TEST HB500] ok=1 queued 0x60D heartbeat");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "wake500") {
    if (g_liveMode) { serialPrint("[TEST WAKE500] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    // Bus wakeup frame: one 0x60D cold-start wake frame from the proven OEM
    // start (10 78 step). This button does not send OFF or an init burst.
    queueColdWakeHeartbeat();
    setTestResult("wake500", true, "Queued one 0x60D cold-start wake frame (0D 10 78 AC 0A 20 70 00) on the 500k heater bus. No OFF was sent.");
    setActionMsg("Queued 0x60D wakeup frame on 500k heater bus.");
    serialPrint("[TEST WAKE500] OK: queued 0x60D wakeup frame (heartbeat).");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "burst500") {
    if (g_liveMode) { serialPrint("[TEST WAKEBURST] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    if (!g_fireflyTwaiReady) { serialPrint("[TEST WAKEBURST] Blocked: 500k TWAI is not ready."); serialPrint("[SERIAL] ok=0"); return; }
    // One-shot test burst: same shape as the OEM quiet-bus LIVE wake burst,
    // 0x60D flat out for 87 ms. No OFF, no config set, and no heat.
    clearTxQueue();
    twai_status_info_t before{};
    canCoreTwaiGetStatus(&before);
    // Match the proven oem_heat wake burst on a cold/silent heater: use the
    // cold-start heartbeat (10 78) when no fresh heater status was heard.
    const bool prevLiveColdStart = g_liveColdStart;
    const uint32_t prevLiveStartMs = g_liveStartMs;
    g_liveColdStart = !heaterStatusHeard(millis(), HEATER_STALE_MS);
    g_liveStartMs = millis();
    const uint32_t startMs = millis();
    const uint32_t endUs = micros() + LIVE_WAKE_BURST_US;
    uint32_t sent = 0;
    while (static_cast<int32_t>(micros() - endUs) < 0) {
      if (sendLiveWakeBurstFrame()) {
        sent++;
      } else {
        delayMicroseconds(100);
      }
    }
    g_liveColdStart = prevLiveColdStart;
    g_liveStartMs = prevLiveStartMs;
    twai_status_info_t after{};
    const bool haveAfter = (canCoreTwaiGetStatus(&after) == ESP_OK);
    const bool noAck = haveAfter &&
                       ((after.tx_error_counter > before.tx_error_counter) ||
                        (after.tx_failed_count > before.tx_failed_count) ||
                        (after.msgs_to_tx > 0));
    const uint32_t elapsedMs = millis() - startMs;
    twaiResetToIdle();
    // Listen briefly for the normal heater wake response (0x2C4 status and
    // 0x625 alive), just like the OEM controller hears after its wake burst.
    g_burst500Frames = 0;
    g_burst500Status = 0;
    g_burst500Alive = 0;
    g_burst500Other = 0;
    g_burst500Listening = true;
    const uint32_t listenStartMs = millis();
    while (millis() - listenStartMs < BURST500_RESPONSE_MS) {
      receiveFireflyFrames();
      delay(5);
    }
    g_burst500Listening = false;
    const bool responseOk = (g_burst500Status + g_burst500Alive) > 0;
    if (noAck) {
      if (!g_noAckLatched) {
        g_noAckLatched = true;
        g_noAckSeq++;
        Serial.println("[NO ACK] Wake burst frames were sent but NOT acknowledged on the 500k bus.");
      }
    }
    if (sent == 0) {
      setTestResult("burst500", false, "Sent no frames of 0x60D in %lu ms. Check the 500k TWAI interface.",
                    static_cast<unsigned long>(elapsedMs));
    } else if (responseOk) {
      setTestResult("burst500", true,
                    "Sent %lu 0x60D frames in %lu ms%s. Heard heater wake response in 1.5 s: status 0x2C4 %lu, alive 0x625 %lu, other %lu.",
                    static_cast<unsigned long>(sent), static_cast<unsigned long>(elapsedMs),
                    noAck ? " (no ACK flag)" : "",
                    static_cast<unsigned long>(g_burst500Status),
                    static_cast<unsigned long>(g_burst500Alive),
                    static_cast<unsigned long>(g_burst500Other));
    } else if (g_burst500Frames > 0) {
      setTestResult("burst500", false,
                    "Sent %lu 0x60D frames in %lu ms%s. Heard %lu 500k frames but no heater wake response (0x2C4/0x625).",
                    static_cast<unsigned long>(sent), static_cast<unsigned long>(elapsedMs),
                    noAck ? " (no ACK flag)" : "",
                    static_cast<unsigned long>(g_burst500Frames));
    } else {
      setTestResult("burst500", false,
                    "Sent %lu 0x60D frames in %lu ms%s. Heard no 500k wake response in 1.5 s. Check heater power and 500k wiring.",
                    static_cast<unsigned long>(sent), static_cast<unsigned long>(elapsedMs),
                    noAck ? " (no ACK flag)" : "");
    }
    setActionMsg(responseOk ? "Wake burst done: heater wake response heard."
                            : "Wake burst done: no heater wake response heard.");
    serialPrintf("[TEST WAKEBURST] %s: %s", responseOk ? "PASS" : "FAIL", g_lastTestMsg);
    serialPrint(responseOk ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }

  if (cmdWord == "listen500") {
    if (g_liveMode) { serialPrint("[TEST LISTEN500] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    // Listen-only test: watch the 500k bus until Stop all tests and count every frame.
    // This test sends no CAN frame and has no time limit.
    clearTxQueue();
    g_listen500Active = true;
    g_listen500StartMs = millis();
    g_listen500Frames = 0;
    g_listen500Status = 0;
    g_listen500Alive = 0;
    g_listen500Other = 0;
    setActionMsg("Listening on the 500k bus until Stop all tests (no TX).");
    serialPrint("[TEST LISTEN500] Started: listening on the 500k bus until Stop all tests (no TX).");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "stop_all" || cmdWord == "stop_all_and_off") {
    stopMarkf("processBridgeCmd: stop_all entry cmd=%s source=%s phase=%s heat=%d mcpCfg=%d",
              cmdWord.c_str(), source != nullptr ? source : "?", phaseText(g_phase),
              g_heatTestRunning ? 1 : 0, g_mcpConfigured ? 1 : 0);
    if (g_liveMode) { serialPrint("[STOP ALL] Blocked: bridge is LIVE. Use STOP LIVE first."); serialPrint("[SERIAL] ok=0"); return; }
    // Stop all must work while any test runs, including the new listen/ burst
    // tests. If an OFF shutdown is already running, keep that safety shutdown
    // going and tell the user; a silent cancel is the STOP_BRIDGE popup choice.
    if (phase == Phase::Stopping || g_forceOffActive) {
      setActionMsg("Already sending OFF until the heater reports IDLE. Use STOP_BRIDGE_SILENT to stop now.");
      serialPrint("[STOP ALL] Already sending OFF until the heater reports IDLE. Use STOP_BRIDGE_SILENT to stop now.");
      serialPrint("[SERIAL] ok=1");
      return;
    }
    stopMark("stop_all: clearing test flags");
    const bool sendOff = (cmdWord == "stop_all_and_off");
    // A test that turned on heat must stop like an OEM shutdown: keep sending
    // OFF + heartbeat until the heater reports plain IDLE (7 min limit).
    // Tests that did not turn on heat send no stop frame.
    const bool heatRunning = (phase == Phase::Running && g_heatTestRunning && !g_oemListenActive);
    const bool listen500Was = g_listen500Active;
    const bool any = g_mcpTestActive || g_mcpListening || g_simCoolingTest || listen500Was ||
                     (phase == Phase::Running && g_heatTestRunning) || (phase == Phase::Hello);
    g_pendingLiveAfterTestStop = false;
    g_simCoolingTest = false;
    if (listen500Was) finishListen500(now);
    else g_listen500Active = false;
    if (g_mcpTestActive) {
      g_mcpTestActive = false;
      g_mcpTestOk = false;
      snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "Stopped by user.");
    }
    g_mcpListening = false;
    g_mcpFiltered = false;
    stopMarkf("stop_all: flags cleared heatRunning=%d any=%d", heatRunning ? 1 : 0, any ? 1 : 0);
    if (g_mcpConfigured) {
      stopMark("stop_all: before MCP reset");
      mcpResetToIdle();
      stopMark("stop_all: after MCP reset");
    } else {
      stopMark("stop_all: MCP reset skipped (chip not initialized)");
    }
    if (heatRunning) {
      stopMark("stop_all: before beginStopping");
      beginStopping("operator stop all");
      stopMark("stop_all: after beginStopping");
      setTestResult(sendOff ? "stop_all_and_off" : "stop_all", true,
                    sendOff ? "Heat test stopped. Queued the 500k OFF stop frame and keep sending OFF until the heater reports IDLE."
                            : "Heat test stopped. Sending OFF until the heater reports IDLE.");
      setActionMsg("Heat test stopped. Sending OFF until the heater reports IDLE.");
      serialPrint("[STOP ALL] OK: heat test stopped. Sending OFF until heater reports IDLE (normal shutdown).");
      serialPrint("[SERIAL] ok=1");
      stopMark("stop_all: heat branch done");
      return;
    }
    // Stop all must also drop queued one-shot test frames (for example
    // temp-only-bridge, wake500, hb500), even when no multi-step test is active.
    stopMark("stop_all: before clearTxQueue/twaiResetToIdle");
    clearTxQueue();
    twaiResetToIdle();
    stopMark("stop_all: after twaiResetToIdle");
    if (phase == Phase::Running || phase == Phase::Hello) {
      phase = Phase::Monitor;
    }
    g_heatTestRunning = false;
    g_heatSetpointRaw = 0;
    g_oemHeatTest = false;
    g_oemFfAmbientTest = false;
    g_oemDsAmbientTest = false;
    g_oemListenActive = false;
    g_oemWakeBurstActive = false;
    g_testWakeBurstActive = false;
    // No-heat tests stopped: no frame. (stop_all_and_off keeps its old one-shot
    // OFF probe for direct API use.)
    if (sendOff) queueCommandGroup(false, 0, 0);
    if (sendOff) {
      setTestResult("stop_all_and_off", true, "Stopped all tests and queued the 500k OFF stop frame.");
      setActionMsg("Stopped all tests and sent the 500k stop (OFF) frame.");
      serialPrint("[STOP ALL] OK: stopped all tests and queued the 500k stop (OFF) frame.");
    } else if (listen500Was) {
      setActionMsg("Stopped 500k listen test. No frame was sent.");
      serialPrint("[STOP ALL] OK: stopped 500k listen test. No frame sent.");
    } else {
      setTestResult("stop_all", true, any ? "Stopped all tests. No frame was sent." : "Nothing was running. All tests are stopped.");
      setActionMsg(any ? "Stopped all tests and listening. No frame was sent." : "Nothing was running. All tests are stopped.");
      serialPrint(any ? "[STOP ALL] OK: stopped all tests and listening. No frame sent." : "[STOP ALL] OK: nothing was running. All tests are stopped.");
    }
    serialPrint("[SERIAL] ok=1");
    stopMark("stop_all: done");
    return;
  }

  if (cmdWord == "send_off") {
    if (g_liveMode) { serialPrint("[SEND OFF] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    // Dedicated OFF command button: this command is designed to transmit the
    // 500k OFF group (0x54 OFF + 0x55/0x56/0x57 config).
    if (phase == Phase::Running) {
      beginStopping("operator OFF command");
    } else {
      queueCommandGroup(false, 0, 0);
    }
    g_simCoolingTest = false;
    setTestResult("send_off", true, "Queued the 500k OFF command (0x54 OFF plus config frames).");
    setActionMsg("Queued 500k OFF command (0x54 OFF + config).");
    serialPrint("[SEND OFF] OK: queued 0x54 OFF command.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "test_off") {
    if (g_liveMode) { serialPrint("[TEST OFF] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    // Cancels all tests: simulated cooling, any running MCP test, and listen mode.
    g_pendingLiveAfterTestStop = false;
    g_simCoolingTest = false;
    g_listen500Active = false;
    if (g_mcpTestActive) {
      g_mcpTestActive = false;
      g_mcpTestOk = false;
      snprintf(g_mcpTestMsg, sizeof(g_mcpTestMsg), "Stopped by user.");
    }
    g_mcpListening = false;
    g_mcpFiltered = false;
    mcpResetToIdle();
    if (phase == Phase::Running) {
      beginStopping("operator OFF");
    } else {
      queueCommandGroup(false, 0, 0);
    }
    setTestResult("test_off", true, "Queued the 500k OFF probe and stopped all tests and listening.");
    setActionMsg("Queued 500k OFF probe; all tests and listening stopped.");
    serialPrint("[TEST OFF] OK: queued OFF probe; all tests and listening stopped.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "ambient" || cmdWord == "fake_ambient") {
    if (cmdArgs.length() == 0) {
      serialPrintf("[FAKE AMBIENT] %s%u F", g_fakeAmbientActive ? "ON " : "OFF ", static_cast<unsigned>(g_fakeAmbientF));
    } else if (cmdArgs == "off" || cmdArgs == "clear" || cmdArgs == "none") {
      g_fakeAmbientActive = false;
      serialPrint("[FAKE AMBIENT] OFF; using Firefly ambient.");
    } else {
      int ambF = cmdArgs.toInt();
      if (!ambientInRange(ambF)) {
        serialPrintf("[FAKE AMBIENT] Blocked: ambient %d F is outside the OEM controller range 41-100 F.", ambF);
        serialPrint("[SERIAL] ok=0");
        return;
      }
      g_fakeAmbientF = static_cast<uint16_t>(ambF);
      g_fakeAmbientActive = true;
      serialPrintf("[FAKE AMBIENT] Set %u F (heater room word %u).", static_cast<unsigned>(g_fakeAmbientF),
                   static_cast<unsigned>(fahrenheitToHeaterRaw(g_fakeAmbientF)));
    }
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "test_heat") {
    if (g_liveMode) {
      setTestResult("test_heat", false, "Bridge is LIVE. Stop LIVE first.");
      serialPrint("[TEST HEAT] Blocked: bridge is LIVE.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    // Optional second argument: fake ambient F for this test.
    String heatArgs = cmdArgs;
    int argSpace = heatArgs.indexOf(' ');
    String spArg = (argSpace >= 0) ? heatArgs.substring(0, argSpace) : heatArgs;
    String ambArg = (argSpace >= 0) ? heatArgs.substring(argSpace + 1) : "";
    spArg.trim();
    ambArg.trim();
    if (spArg.length() > 0) {
      const int spF = spArg.toInt();
      if (!setpointInRange(spF)) {
        char emsg[ERR_DETAIL_MAX];
        snprintf(emsg, sizeof(emsg), "Test setpoint %d F is outside the OEM controller range 41-100 F.", spF);
        setTestResult("test_heat", false, "%s", emsg);
        serialPrintf("[TEST HEAT] Blocked: %s", emsg);
        serialPrint("[SERIAL] ok=0");
        return;
      }
    }
    if (ambArg.length() > 0) {
      int ambF = ambArg.toInt();
      if (!ambientInRange(ambF)) {
        char emsg[ERR_DETAIL_MAX];
        snprintf(emsg, sizeof(emsg), "Test ambient %d F is outside the OEM controller range 41-100 F.", ambF);
        setTestResult("test_heat", false, "%s", emsg);
        serialPrintf("[TEST HEAT] Blocked: %s", emsg);
        serialPrint("[SERIAL] ok=0");
        return;
      }
      g_fakeAmbientF = static_cast<uint16_t>(ambF);
      g_fakeAmbientActive = true;
    }
    // Manual heat test is a test, not LIVE. Bridge rules (fresh heater
    // status, plain IDLE heater, fresh Firefly ambient/thermostat, settle and
    // holds) do not block it. The fake ambient and wake burst handle a silent
    // heater. Only test rules and its own safety stops apply.
    const bool heaterReady = heaterFresh(now);
    if (!g_fakeAmbientActive && !controlRoomFresh(now)) {
      setTestResult("test_heat", false, "Firefly ambient temp not fresh. Enter a fake ambient temp next to the setpoint.");
      serialPrint("[TEST HEAT] Blocked: Firefly ambient temp not fresh yet. Enter a fake ambient temp.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    // Use UI setpoint if provided, else Firefly setpoint; convert F->C->heater raw.
    g_heatSetpointF = g_fireflySetpointF;
    if (spArg.length() > 0) {
      g_heatSetpointF = static_cast<uint16_t>(spArg.toInt());
    }
    const bool useFfAmbient = !g_fakeAmbientActive;
    beginOemHeatRun("test_heat", g_heatSetpointF, useFfAmbient, false);
    float roomF = g_fakeAmbientActive ? static_cast<float>(g_fakeAmbientF)
                                      : (static_cast<float>(g_testRoomRaw) / 10.0f - 50.0f) * 9.0f / 5.0f + 32.0f;
    float spF = static_cast<float>(g_heatSetpointF);
    setTestResult("test_heat", true, "Heat test started at %.0f F with %s ambient %.0f F. Listening 2 s on 500k, then sending the OEM start sequence. It runs until OFF, STOP_BRIDGE, or a safety stop.",
                  spF, g_fakeAmbientActive ? "fake" : "Firefly", roomF);
    serialPrintf("[TEST HEAT] ok=1 setpoint=%.1fF %s ambient=%.1fF%s (OEM start: listen 2 s, wake burst, OEM rhythm, continuous until OFF/STOP_BRIDGE)",
                 spF, g_fakeAmbientActive ? "fake" : "Firefly", roomF,
                 heaterReady ? "" : "; heater silent, wake burst first like OEM");
    setActionMsg("Test HEAT running — continuous heat + ambient forwarding until OFF/STOP_BRIDGE.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "oem_heat" || cmdWord == "oem_start_heat") {
    if (g_liveMode) {
      setTestResult("oem_heat", false, "Bridge is LIVE. Stop LIVE first.");
      serialPrint("[OEM HEAT] Blocked: bridge is LIVE.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    // Optional second argument: fake ambient F for this test.
    String oemArgs = cmdArgs;
    int oemSpace = oemArgs.indexOf(' ');
    String spArg = (oemSpace >= 0) ? oemArgs.substring(0, oemSpace) : oemArgs;
    String ambArg = (oemSpace >= 0) ? oemArgs.substring(oemSpace + 1) : "";
    spArg.trim();
    ambArg.trim();
    if (spArg.length() > 0) {
      const int spF = spArg.toInt();
      if (!setpointInRange(spF)) {
        char emsg[ERR_DETAIL_MAX];
        snprintf(emsg, sizeof(emsg), "Test setpoint %d F is outside the OEM controller range 41-100 F.", spF);
        setTestResult("oem_heat", false, "%s", emsg);
        serialPrintf("[OEM HEAT] Blocked: %s", emsg);
        serialPrint("[SERIAL] ok=0");
        return;
      }
    }
    if (ambArg.length() > 0) {
      int ambF = ambArg.toInt();
      if (!ambientInRange(ambF)) {
        char emsg[ERR_DETAIL_MAX];
        snprintf(emsg, sizeof(emsg), "Test ambient %d F is outside the OEM controller range 41-100 F.", ambF);
        setTestResult("oem_heat", false, "%s", emsg);
        serialPrintf("[OEM HEAT] Blocked: %s", emsg);
        serialPrint("[SERIAL] ok=0");
        return;
      }
      g_fakeAmbientF = static_cast<uint16_t>(ambF);
      g_fakeAmbientActive = true;
    }
    if (!g_fakeAmbientActive && !controlRoomFresh(now)) {
      setTestResult("oem_heat", false, "Firefly ambient temp not fresh. Enter a fake ambient temp next to the setpoint.");
      serialPrint("[OEM HEAT] Blocked: Firefly ambient temp not fresh yet. Enter a fake ambient temp.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    g_heatSetpointF = g_fireflySetpointF;
    if (spArg.length() > 0) {
      g_heatSetpointF = static_cast<uint16_t>(spArg.toInt());
    }
    beginOemHeatRun("oem_heat", g_heatSetpointF, !g_fakeAmbientActive, false);
    const float roomF = g_fakeAmbientActive ? static_cast<float>(g_fakeAmbientF)
                                            : (static_cast<float>(g_testRoomRaw) / 10.0f - 50.0f) * 9.0f / 5.0f + 32.0f;
    const float spF = static_cast<float>(g_heatSetpointF);
    setTestResult("oem_heat", true, "OEM start heat: listening to the 500k bus for 2 s first, then sends the OEM start sequence at %.0f F with %s ambient %.0f F. It runs until OFF, STOP_BRIDGE, or a safety stop.",
                  spF, g_fakeAmbientActive ? "fake" : "Firefly", roomF);
    setActionMsg("OEM start heat: listening on 500k first, then OEM start sequence.");
    serialPrintf("[OEM HEAT] OK: listening 2 s first, then OEM start sequence setpoint=%.0fF %s ambient=%.0fF",
                 spF, g_fakeAmbientActive ? "fake" : "Firefly", roomF);
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "oem_heat_ff" || cmdWord == "oem_ff") {
    if (g_liveMode) {
      setTestResult("oem_heat_ff", false, "Bridge is LIVE. Stop LIVE first.");
      serialPrint("[OEM HEAT FF] Blocked: bridge is LIVE.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    String spArg = cmdArgs;
    int spSpace = spArg.indexOf(' ');
    if (spSpace >= 0) spArg = spArg.substring(0, spSpace);
    spArg.trim();
    if (spArg.length() > 0) {
      const int spF = spArg.toInt();
      if (!setpointInRange(spF)) {
        char emsg[ERR_DETAIL_MAX];
        snprintf(emsg, sizeof(emsg), "Test setpoint %d F is outside the OEM controller range 41-100 F.", spF);
        setTestResult("oem_heat_ff", false, "%s", emsg);
        serialPrintf("[OEM HEAT FF] Blocked: %s", emsg);
        serialPrint("[SERIAL] ok=0");
        return;
      }
    }
    g_heatSetpointF = g_fireflySetpointF;
    if (spArg.length() > 0) {
      g_heatSetpointF = static_cast<uint16_t>(spArg.toInt());
    }
    // Init MCP2515 so Firefly ambient frames can be received and checked.
    pinMode(CAN_CS_PIN, OUTPUT);
    digitalWrite(CAN_CS_PIN, HIGH);
    pinMode(CAN_INT_PIN, INPUT_PULLUP);
    { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
    if (!mcpInitAny(true)) {
      logError(ERR_MCP_INIT, "MCP2515 init failed");
      const char* emsg = "OEM heat with FF ambient did not start: MCP2515 init failed, so no Firefly ambient is available.";
      Serial.printf("[OEM HEAT FF] FAIL: %s\n", emsg);
      snprintf(g_testWarnMsg, sizeof(g_testWarnMsg), "%s", emsg);
      g_testWarnSeq++;
      setTestResult("oem_heat_ff", false, "%s", emsg);
      setActionMsg("OEM heat with FF ambient failed: MCP2515 init failed.");
      serialPrintf("[OEM HEAT FF] FAIL: %s", emsg);
      serialPrint("[SERIAL] ok=0");
      return;
    }
    beginOemHeatRun("oem_heat_ff", g_heatSetpointF, true, false);
    const float spF = static_cast<float>(g_heatSetpointF);
    setTestResult("oem_heat_ff", true, "OEM heat with FF ambient: listening 2 s on 500k and checking Firefly ambient, then sends the OEM start sequence at %.0f F. It fails to start if no Firefly ambient is available. It runs until OFF, STOP_BRIDGE, or a safety stop.", spF);
    setActionMsg("OEM heat with FF ambient: listening 2 s and checking Firefly ambient.");
    serialPrintf("[OEM HEAT FF] OK: listening 2 s and checking Firefly ambient, setpoint=%.0fF", spF);
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "oem_heat_ds" || cmdWord == "oem_ds" || cmdWord == "oem_heat_ts") {
    if (g_liveMode) {
      setTestResult("oem_heat_ds", false, "Bridge is LIVE. Stop LIVE first.");
      serialPrint("[OEM HEAT DS] Blocked: bridge is LIVE.");
      serialPrint("[SERIAL] ok=0");
      return;
    }
    String spArg = cmdArgs;
    int spSpace = spArg.indexOf(' ');
    if (spSpace >= 0) spArg = spArg.substring(0, spSpace);
    spArg.trim();
    if (spArg.length() > 0) {
      const int spF = spArg.toInt();
      if (!setpointInRange(spF)) {
        char emsg[192];
        snprintf(emsg, sizeof(emsg), "Test setpoint %d F is outside the OEM controller range 41-100 F.", spF);
        setTestResult("oem_heat_ds", false, "%s", emsg);
        serialPrintf("[OEM HEAT DS] Blocked: %s", emsg);
        serialPrint("[SERIAL] ok=0");
        return;
      }
    }
    g_heatSetpointF = g_fireflySetpointF;
    if (spArg.length() > 0) {
      g_heatSetpointF = static_cast<uint16_t>(spArg.toInt());
    }
    if (!ds18b20Fresh(now)) {
      const char* emsg = "OEM heat with DS18B20 ambient did not start: no DS18B20 reading is available. Check the sensor on D27 and try again.";
      Serial.printf("[OEM HEAT DS] FAIL: %s\n", emsg);
      snprintf(g_testWarnMsg, sizeof(g_testWarnMsg), "%s", emsg);
      g_testWarnSeq++;
      setTestResult("oem_heat_ds", false, "%s", emsg);
      setActionMsg("OEM heat with DS18B20 ambient failed: no sensor reading.");
      serialPrintf("[OEM HEAT DS] FAIL: %s", emsg);
      serialPrint("[SERIAL] ok=0");
      return;
    }
    beginOemHeatRun("oem_heat_ds", g_heatSetpointF, false, true);
    const float spF = static_cast<float>(g_heatSetpointF);
    const float ambF = g_ds18b20TempF;
    setTestResult("oem_heat_ds", true, "OEM heat with DS18B20 ambient: listening 2 s on 500k and checking the DS18B20 sensor, then sends the OEM start sequence at %.0f F with ambient %.1f F. It fails to start if the sensor reading is lost. It runs until OFF, STOP_BRIDGE, or a safety stop.", spF, ambF);
    setActionMsg("OEM heat with DS18B20 ambient: listening 2 s and checking the DS18B20 sensor.");
    serialPrintf("[OEM HEAT DS] OK: listening 2 s and checking DS18B20 ambient, setpoint=%.0fF ambient=%.1fF", spF, ambF);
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
    float roomF = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    roomF = roomF * 9.0f / 5.0f + 32.0f;
    setTestResult("temp-only-bridge", true, "Forwarded Firefly ambient %.1f F to the 500k heater in one 0x54 temp-only frame. No heat command was sent.", roomF);
    serialPrintf("[TEMP-ONLY-BRIDGE] ok=1 forwarded 250k ambient %.1f F to 500k heater room bytes", roomF);
    setActionMsg("Temp-only bridge: forwarded Firefly ambient to 500k heater.");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "listen250k") {
    if (g_liveMode) { serialPrint("[LISTEN250K] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    g_simCoolingTest = false;
    g_mcpTestActive = false;
    // Unfiltered listen: full re-init with explicit accept-all masks/filters
    // (normal mode, so masks/filters are honoured; RXF1 accepts extended).
    pinMode(CAN_CS_PIN, OUTPUT);
    digitalWrite(CAN_CS_PIN, HIGH);
    pinMode(CAN_INT_PIN, INPUT_PULLUP);
    { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
    if (!mcpInitAny(false)) {
      serialPrint("[LISTEN250K] MCP init failed");
      mcpResetToIdle();
      serialPrint("[SERIAL] ok=0");
      return;
    }
    g_mcpListening = true;
    g_mcpFiltered = false;
    setTestResult("listen250k", true, "Listening on the 250k bus for all IDs (no TX). Use Stop all to end.");
    serialPrintf("[LISTEN250K] OK: listening on 250k for all IDs (rx250=%lu)", static_cast<unsigned long>(g_250kRxCount));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "listen250kf") {
    if (g_liveMode) { serialPrint("[LISTEN250KF] Blocked: bridge is LIVE."); serialPrint("[SERIAL] ok=0"); return; }
    g_simCoolingTest = false;
    g_mcpTestActive = false;
    // Filtered listen: full re-init applies both masks + all 6 DGN filters and
    // sets NORMAL mode (Listen-Only ignores filters). Always re-init so a
    // previous accept-all or failed state cannot carry over.
    pinMode(CAN_CS_PIN, OUTPUT);
    digitalWrite(CAN_CS_PIN, HIGH);
    pinMode(CAN_INT_PIN, INPUT_PULLUP);
    { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
    if (!mcpInitAny(true)) {
      serialPrint("[LISTEN250KF] MCP init/filter failed");
      mcpResetToIdle();
      serialPrint("[SERIAL] ok=0");
      return;
    }
    g_mcpListening = true;
    g_mcpFiltered = true;
    setTestResult("listen250kf", true, "Listening on the 250k bus for Firefly IDs only (no TX). Use Stop all to end.");
    serialPrintf("[LISTEN250KF] OK: listening on 250k for Firefly IDs only (rx250=%lu)", static_cast<unsigned long>(g_250kRxCount));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "next" || cmdWord == "step_next") {
    if (static_cast<uint8_t>(g_phase) < static_cast<uint8_t>(BridgePhase::LIVE)) {
      g_phase = static_cast<BridgePhase>(static_cast<uint8_t>(g_phase) + 1);
    }
    setActionMsg(phaseText(g_phase));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "prev" || cmdWord == "step_prev") {
    if (static_cast<uint8_t>(g_phase) > 0) {
      g_phase = static_cast<BridgePhase>(static_cast<uint8_t>(g_phase) - 1);
    }
    setActionMsg(phaseText(g_phase));
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "clear" || cmdWord == "clear_frames") {
    g_recent250Head = 0;
    for (uint8_t i = 0; i < RECENT_250K_SLOTS; ++i) g_recent250[i] = RecentFrame{};
    g_recentTxHead = 0;
    for (uint8_t i = 0; i < RECENT_TX_SLOTS; ++i) g_recentTx[i] = RecentFrame{};
    g_recentRxHead = 0;
    for (uint8_t i = 0; i < RECENT_RX_SLOTS; ++i) g_recentRx[i] = RecentFrame{};
    serialPrint("[SERIAL] Frame buffers cleared (250k, 500k TX, 500k RX).");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  if (cmdWord == "kilover") {
    serialPrintf("KILOVER v6 buffy-normal-mode-filter+real-dgn+decode");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  // RESET_PASSIVE is a manual-only hard reset (old name RESET still works).
  // It cancels any run or stop at once and sends NO OFF frames. That is on
  // purpose so an operator can always force the bridge silent. Use STOP_BRIDGE or
  // FORCE_OFF when the heater may be running and OFF is needed.
  if (cmdWord == "reset" || cmdWord == "reset_passive") {
    g_liveMode = false;
    g_simCoolingTest = false;
    g_mcpTestActive = false;
    g_mcpListening = false;
    g_mcpFiltered = false;
    g_listen500Active = false;
    g_heatTestRunning = false;
    g_oemHeatTest = false;
    g_oemFfAmbientTest = false;
    g_oemDsAmbientTest = false;
    g_oemListenActive = false;
    g_oemWakeBurstActive = false;
    mcpResetToIdle();
    twaiResetToIdle();
    g_phase = BridgePhase::PASSIVE_LISTEN;
    g_bussesConfirmed = false;
    g_heaterFaultLockout = false;
    phase = Phase::Monitor;
    clearTxQueue();
    saveLiveState(false);
    setActionMsg("Reset passive. Returned to passive listen (zero TX, no OFF sent).");
    snprintf(g_lastTestCmd, sizeof(g_lastTestCmd), "RESET_PASSIVE");
    serialPrint("[SERIAL] ok=1");
    return;
  }

  serialPrint("[SERIAL] ok=0 Unknown command.");
}

// ============================================================================
// Web Server Handlers
// ============================================================================
void handleRoot() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", HOME_HTML);
}

void handleErrLog() {
  String json;
  json.reserve(512 + g_errLogCount * 130);
  json += "{\"boot\":";
  json += g_errBoot;
  json += ",\"count\":";
  json += static_cast<unsigned>(g_errLogCount);
  json += ",\"entries\":[";
  for (size_t i = 0; i < g_errLogCount; ++i) {
    const ErrorLogEntry& e = g_errLog[i];
    if (i > 0) json += ",";
    json += "{\"name\":\"";
    json += errorLogName(e.id);
    json += "\",\"count\":";
    json += static_cast<unsigned>(e.count);
    json += ",\"boot\":";
    json += static_cast<unsigned>(e.boot);
    json += ",\"firstUpS\":";
    json += static_cast<unsigned long>(e.firstUpS > 0 ? e.firstUpS - 1 : 0);
    json += ",\"lastUpS\":";
    json += static_cast<unsigned long>(e.lastUpS > 0 ? e.lastUpS - 1 : 0);
    json += ",\"detail\":\"";
    for (const char* p = e.detail; *p != '\0'; ++p) {
      const char c = *p;
      if (c == '"' || c == '\\') json += '\\';
      json += c;
    }
    json += "\"}";
  }
  json += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

void handleDebug() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", DEBUG_HTML);
}

void handleBridge() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", BRIDGE_HTML);
}

void handleTest250k() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", TEST_250K_HTML);
}

void handleTest500k() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", TEST_500K_HTML);
}

void handleMcpSafety() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", MCP_SAFETY_HTML);
}

static void jsonEscapeString(const char* in, char* out, size_t outSize) {
  size_t o = 0;
  for (const char* p = in; p && *p && o + 7 < outSize; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c == '"' || c == '\\') {
      out[o++] = '\\';
      out[o++] = static_cast<char>(c);
    } else if (c == '\n') {
      out[o++] = '\\';
      out[o++] = 'n';
    } else if (c == '\r') {
      out[o++] = '\\';
      out[o++] = 'r';
    } else if (c == '\t') {
      out[o++] = '\\';
      out[o++] = 't';
    } else if (c < 0x20) {
      o += snprintf(out + o, outSize - o, "\\u%04X", c);
    } else {
      out[o++] = static_cast<char>(c);
    }
  }
  out[o] = '\0';
}

void handleSettings() {
  server.sendHeader("Cache-Control", "no-store");
  char ssidEsc[200];
  jsonEscapeString(g_ap_ssid, ssidEsc, sizeof(ssidEsc));
  char json[320];
  snprintf(json, sizeof(json),
           "{\"ssid\":\"%s\",\"ledRate\":%.1f,\"blePairCode\":\"%06lu\",\"wifiOn\":%s,\"wirelessSwitchOn\":%s,\"msg\":\"Settings\"}",
           ssidEsc, static_cast<double>(g_notifyRateMs) / 1000.0,
           static_cast<unsigned long>(g_blePairCode), g_wifiOn ? "true" : "false",
           g_wirelessSwitchOn ? "true" : "false");
  server.send(200, "application/json", json);
}

void handleSettingsPage() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", SETTINGS_HTML);
}

void handleSettingsSave() {
  String ssid = server.arg("ssid");
  String pass = server.hasArg("pass") ? server.arg("pass") : "";
  const bool passChanged = pass.length() > 0;
  if (passChanged) {
    if (pass.length() < 8 || pass.length() > 63) {
      server.send(400, "text/plain", "AP password must be 8 to 63 characters");
      return;
    }
    for (size_t i = 0; i < pass.length(); ++i) {
      const unsigned char c = static_cast<unsigned char>(pass[i]);
      if (c < 0x20 || c > 0x7E) {
        server.send(400, "text/plain", "AP password must be printable ASCII");
        return;
      }
    }
  }
  if (ssid.length() == 0) {
    server.send(400, "text/plain", "SSID is required");
    return;
  }
  if (ssid.length() > 32) {
    server.send(400, "text/plain", "SSID too long (max 32)");
    return;
  }
  for (size_t i = 0; i < ssid.length(); ++i) {
    const unsigned char c = static_cast<unsigned char>(ssid[i]);
    if (c < 0x20 || c > 0x7E || c == '"' || c == '\\') {
      server.send(400, "text/plain", "SSID must be printable ASCII, without quote or backslash");
      return;
    }
  }
  uint16_t newRateMs = g_notifyRateMs;
  if (server.hasArg("notifyRate")) {
    String rs = server.arg("notifyRate");
    rs.trim();
    bool numeric = rs.length() > 0;
    uint8_t dots = 0;
    for (size_t i = 0; i < rs.length(); ++i) {
      const char c = rs[i];
      if (c >= '0' && c <= '9') continue;
      if (c == '.' && dots == 0) { dots++; continue; }
      numeric = false;
      break;
    }
    const float sec = numeric ? rs.toFloat() : 0.0f;
    if (!numeric || sec < 0.1f || sec > 5.0f) {
      server.send(400, "text/plain", "Flash rate must be 0.1 to 5.0 seconds");
      return;
    }
    // Store in 0.1 s steps so the display stays exact.
    newRateMs = static_cast<uint16_t>(lroundf(sec * 10.0f) * 100);
    if (newRateMs < NOTIFY_RATE_MIN_MS) newRateMs = NOTIFY_RATE_MIN_MS;
    if (newRateMs > NOTIFY_RATE_MAX_MS) newRateMs = NOTIFY_RATE_MAX_MS;
    if (!saveNotifyRateMs(newRateMs)) {
      server.send(500, "text/plain", "NVS save failed");
      return;
    }
    g_notifyRateMs = newRateMs;
  }
  if (server.hasArg("blePairCode")) {
    String cs = server.arg("blePairCode");
    cs.trim();
    uint32_t newCode = 0;
    if (!parseBleCode(cs, newCode)) {
      server.send(400, "text/plain", "BLE pair code must be exactly 6 digits");
      return;
    }
    if (newCode != g_blePairCode) {
      if (!saveBlePairCode(newCode)) {
        server.send(500, "text/plain", "NVS save failed");
        return;
      }
      g_blePairCode = newCode;
      applyBlePairCode(newCode);
    }
  }
  char oldSsid[33];
  snprintf(oldSsid, sizeof(oldSsid), "%s", g_ap_ssid);
  if (!saveApSsid(ssid.c_str())) {
    server.send(500, "text/plain", "NVS save failed");
    return;
  }
  if (passChanged) {
    if (!saveApPassword(pass.c_str())) {
      server.send(500, "text/plain", "NVS save failed");
      return;
    }
  }
  server.send(200, "text/plain", "OK");
  if (strcmp(oldSsid, ssid.c_str()) != 0 || passChanged) {
    // Changing the SSID or AP password disconnects clients; defer until the
    // current response has had time to leave the device.
    g_apReconfigurePending = true;
    g_apReconfigureAtMs = millis() + AP_RECONFIGURE_DELAY_MS;
  }
}

void handleSettingsReset() {
  snprintf(g_ap_ssid, sizeof(g_ap_ssid), "%s", BRIDGE_AP_SSID);
  if (!saveApSsid(g_ap_ssid)) {
    server.send(500, "text/plain", "NVS reset failed");
    return;
  }
  if (!saveApPassword(BRIDGE_AP_PASS)) {
    server.send(500, "text/plain", "NVS reset failed");
    return;
  }
  if (g_blePairCode != BLE_PAIR_CODE_DEFAULT) {
    if (saveBlePairCode(BLE_PAIR_CODE_DEFAULT)) {
      g_blePairCode = BLE_PAIR_CODE_DEFAULT;
      applyBlePairCode(g_blePairCode);
    }
  }
  server.send(200, "text/plain", "OK");
  g_apReconfigurePending = true;
  g_apReconfigureAtMs = millis() + AP_RECONFIGURE_DELAY_MS;
}

static void sendActionJson(bool ok, const char* msg) {
  char esc[300];
  size_t o = 0;
  for (const char* p = msg; p && *p && o + 3 < sizeof(esc); ++p) {
    if (*p == '"' || *p == '\\') { esc[o++] = '\\'; esc[o++] = *p; }
    else if (*p == '\n' || *p == '\r') { esc[o++] = ' '; }
    else { esc[o++] = *p; }
  }
  esc[o] = '\0';
  char out[380];
  snprintf(out, sizeof(out), "{\"ok\":%s,\"msg\":\"%s\"}", ok ? "true" : "false", esc);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", out);
}

void handleAction() {
  String cmd = server.arg("cmd");
  if (cmd.length() == 0) {
    server.send(400, "application/json", "{\"ok\":false,\"msg\":\"Missing cmd parameter\"}");
    return;
  }
  if (cmd == "kilover") {
    sendActionJson(true, "KILOVER v6 buffy-normal-mode-filter+real-dgn+decode");
    return;
  }
  if (cmd == "mcp_loopback") {
    char lb[160];
    bool ok = mcpRunLoopback(lb, sizeof(lb));
    setTestResult("mcp_loopback", ok, "%s", lb);
    if (g_debugMode) Serial.printf("[WEB LOOPBACK] ok=%d %s\n", ok ? 1 : 0, lb);
    sendActionJson(ok, lb);
    return;
  }
  processBridgeCmd(cmd.c_str(), "web");
  const char* reply = g_webReplyMsg[0] ? g_webReplyMsg : g_lastActionMsg;
  if (!g_webReplyOk && g_webReplyMsg[0]) snprintf(g_lastActionMsg, sizeof(g_lastActionMsg), "%s", g_webReplyMsg);
  sendActionJson(g_webReplyOk, reply);
}

void handleStatus() {
  const uint32_t now = millis();

  twai_status_info_t twaiStatus{};
  uint32_t twaiMiss = 0;
  uint32_t twaiErr = 0;
  if (g_fireflyTwaiReady && canCoreTwaiGetStatus(&twaiStatus) == ESP_OK) {
    twaiMiss = twaiStatus.rx_missed_count;
    twaiErr = twaiStatus.bus_error_count;
  }

  float roomF = 0.0f;
  if (g_fireflyRoomValid) {
    float c = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    roomF = c * 9.0f / 5.0f + 32.0f;
  }

  uint32_t settleRemS = 0;
  if (g_offHoldActive) {
    settleRemS = (OFF_SETTLE_MS - (now - g_offHoldStartMs) + 999UL) / 1000UL;
  } else if (g_setpointHoldActive) {
    settleRemS = (SETPOINT_SETTLE_MS - (now - g_setpointHoldStartMs) + 999UL) / 1000UL;
  }

  char framesJson[700];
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

  char txFramesJson[700];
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

  char rxFramesJson[700];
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

  // Every age below is computed on the device as "now - last event time" in ms.
  // -1 means the event has never happened. Pages must not compare these with
  // the browser clock, because device millis() is not a wall-clock time.
  auto ageOf = [&](bool valid, uint32_t ts) -> long {
    if (!valid || ts == 0) return -1;
    return static_cast<long>(now - ts);
  };
  const bool hasThermostat = g_thermostatValid && g_lastThermostatRxMs != 0;
  const bool hasSetpoint = g_hasFireflySetpoint && g_setpointRxMs != 0;
  const uint16_t ffSpFireflyF = g_fireflyRequestedSetpointValid ? g_fireflyRequestedSetpointF : g_fireflySetpointF;
  const bool ffSpOor = hasSetpoint && g_fireflyRequestedSetpointValid && (g_fireflyRequestedSetpointF != g_fireflySetpointF);
  const bool hasRoom = g_fireflyRoomValid && g_fireflyRoomRxMs != 0;
  const long ageThermostatMs = ageOf(hasThermostat, g_lastThermostatRxMs);
  const long ageSetpointMs = ageOf(hasSetpoint, g_setpointRxMs);
  const long ageRoomMs = ageOf(hasRoom, g_fireflyRoomRxMs);
  const long age250Ms = ageOf(true, g_250kLastRxMs);
  const long ageHeaterStatusMs = ageOf(have_status, last_status_ms);
  const long ageHeaterAliveMs = ageOf(true, last_alive_ms);
  const long age500RxMs = ageOf(true, g_500kLastRxMs);
  const long age500TxMs = ageOf(true, g_500kLastTxMs);
  const long ageTestMs = ageOf(g_lastTestMs != 0, g_lastTestMs);

  static char json[5600];
  snprintf(json, sizeof(json),
           "{\"phase\":%u,\"phaseName\":\"%s\",\"bussesOk\":\"%s\",\"rx250\":%lu,\"rx500\":%lu,\"tx500\":%lu,\"txFailed\":%lu,"
           "\"twaiMiss\":%lu,\"twaiErr\":%lu,\"rxOverflows\":%lu,"
           "\"ffMode\":\"%s\",\"ffSpF\":%u,\"ffSpFireflyF\":%u,\"ffSpOor\":\"%s\",\"hasSetpoint\":\"%s\",\"roomFresh\":\"%s\",\"hasRoom\":\"%s\",\"roomF\":%.1f,"
           "\"hasThermostat\":\"%s\",\"ageThermostatMs\":%ld,\"ageSetpointMs\":%ld,\"ageRoomMs\":%ld,\"age250Ms\":%ld,\"last250Id\":\"%05lX\","
           "\"errTotal\":%lu,\"errRep\":%lu,\"liveMode\":\"%s\",\"debugMode\":\"%s\",\"wifiOn\":\"%s\",\"wirelessSwitchOn\":\"%s\",\"sendStats\":\"%s\",\"liveHeatOn\":\"%s\",\"heaterIdle\":\"%s\","
           "\"mcpListening\":\"%s\",\"mcpFiltered\":\"%s\",\"heatTestRunning\":\"%s\",\"stopping\":\"%s\","
           "\"mcpTestActive\":\"%s\",\"mcpTestOk\":\"%s\",\"mcpTestMsg\":\"%s\",\"mcpTestAttempts\":%lu,"
           "\"mcpTestFailStreak\":%lu,\"mcpTestRecovery\":%lu,\"mcpTestComms\":\"%s\","
           "\"mcpTestCanStat\":%u,\"mcpTestEflg\":%u,"
           "\"mcpErrEvents\":%lu,\"mcpLastEflg\":%u,"
           "\"lastTestCmd\":\"%s\",\"lastTestOk\":\"%s\",\"ageTestMs\":%ld,\"lastTestMsg\":\"%s\",\"listen500\":\"%s\",\"testWarnSeq\":%lu,\"testWarn\":\"%s\","
           "\"settleRemS\":%lu,\"cool\":\"%s\",\"coolSim\":\"%s\",\"msg\":\"%s\","
           "\"corePhase\":\"%s\","
           "\"hasHeaterStatus\":\"%s\",\"ageHeaterStatusMs\":%ld,\"ageHeaterAliveMs\":%ld,\"age500RxMs\":%ld,\"age500TxMs\":%ld,"
           "\"stateHex\":\"%02X\",\"faultHex\":\"%02X\","
           "\"last500\":\"%03lX\",\"frames\":%s,\"txFrames\":%s,\"rxFrames\":%s,\"noAckSeq\":%lu,"
           "\"liveWait\":\"%s\",\"issue250\":\"%s\",\"issue250Msg\":\"%s\",\"issue500\":\"%s\",\"issue500Msg\":\"%s\",\"forceOff\":\"%s\",\"livePending\":\"%s\",\"liveSleep\":\"%s\",\"faultLockout\":\"%s\"}",
           static_cast<unsigned>(g_phase), phaseText(g_phase),
           g_bussesConfirmed ? "true" : "false",
           static_cast<unsigned long>(g_250kRxCount),
           static_cast<unsigned long>(g_500kRxCount),
           static_cast<unsigned long>(g_500kTxCount),
           static_cast<unsigned long>(g_txFailedCount),
           static_cast<unsigned long>(twaiMiss),
           static_cast<unsigned long>(twaiErr),
           static_cast<unsigned long>(rx_overflows),
           modeText(g_fireflyDesiredMode), g_fireflySetpointF, ffSpFireflyF, ffSpOor ? "true" : "false",
           hasSetpoint ? "true" : "false", controlRoomFresh(now) ? "true" : "false",
           hasRoom ? "true" : "false", roomF,
           hasThermostat ? "true" : "false", ageThermostatMs, ageSetpointMs, ageRoomMs, age250Ms,
           static_cast<unsigned long>(g_250kLastId),
           static_cast<unsigned long>(g_totalErrorCount),
           static_cast<unsigned long>(g_lastErrRepeatCount),
           g_liveMode ? "true" : "false", g_debugMode ? "true" : "false",
           g_wifiOn ? "true" : "false",
           g_wirelessSwitchOn ? "true" : "false",
           g_sendStats ? "true" : "false",
           g_liveHeatOn ? "true" : "false",
           (heaterFresh(now) && heater_state == 0x03 && heater_substate == 0 && heater_fault == 0) ? "true" : "false",
           g_mcpListening ? "true" : "false", g_mcpFiltered ? "true" : "false",
           g_heatTestRunning ? "true" : "false", (phase == Phase::Stopping) ? "true" : "false",
           g_mcpTestActive ? "true" : "false", g_mcpTestOk ? "true" : "false",
           g_mcpTestMsg,
           static_cast<unsigned long>(g_mcpTestAttempts),
           static_cast<unsigned long>(g_mcpTestFailStreak),
           static_cast<unsigned long>(g_mcpTestRecovery),
           g_mcpTestComms, g_mcpTestCanStat, g_mcpTestEflg,
           static_cast<unsigned long>(g_mcpErrEvents), g_mcpLastErrFlags,
           g_lastTestCmd, g_lastTestOk ? "true" : "false", ageTestMs, g_lastTestMsg,
           g_listen500Active ? "true" : "false",
           static_cast<unsigned long>(g_testWarnSeq), g_testWarnMsg,
           static_cast<unsigned long>(settleRemS),
           isCoolingActive(now) ? "true" : "false",
           g_simCoolingTest ? "true" : "false",
           g_lastActionMsg,
           mcpPhaseName(),
           have_status ? "true" : "false", ageHeaterStatusMs, ageHeaterAliveMs, age500RxMs, age500TxMs,
           heater_state, heater_fault,
           static_cast<unsigned long>(g_500kLastId),
           framesJson, txFramesJson, rxFramesJson,
           static_cast<unsigned long>(g_noAckSeq),
           g_liveHold ? "true" : "false",
           g_issue250 ? "true" : "false", g_issue250Msg,
           g_issue500 ? "true" : "false", g_issue500Msg,
           g_forceOffActive ? "true" : "false",
           g_pendingLiveAfterTestStop ? "true" : "false",
           g_liveSleeping ? "true" : "false",
           g_heaterFaultLockout ? "true" : "false");

  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

// ============================================================================
// Read-only API page and battery voltage endpoint
// ============================================================================
static const char API_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Firefly -> Espar Bridge - API</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:16px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;margin-bottom:16px}
  button{border:0;border-radius:10px;padding:14px 20px;font-weight:700;cursor:pointer;font-size:16px;background:#4f46e5;color:#fff;margin:4px 0}
  code{background:#111827;padding:2px 6px;border-radius:6px;color:#93c5fd}
  .val{font-size:30px;font-weight:800;color:#a7f3d0}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px;margin:12px 0}
  .kv{background:#111827;border-radius:8px;padding:12px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase;margin-bottom:4px}
  .sub{font-size:12px;color:#9ca3af;margin:4px 0 0}
  .dcgrid{display:grid;grid-template-columns:1fr;gap:12px;margin:12px 0}
  .dc{background:#111827;border:1px solid #374151;border-radius:8px;padding:12px}
  .dc h3{margin:0 0 4px;font-size:16px;color:#f3f4f6}
  p{font-size:14px;color:#9ca3af}
</style>
</head>
<body>
<div class="card">
  <h2>Read-only API</h2>
  <p>12 V battery voltage from the 250k RV-C bus. DGN <code>0x1FFFD</code> (DC_SOURCE_STATUS_1), bytes 2-3, value x 0.05 V. Not used by bridge logic.</p>
  <p>DS18B20 temperature sensor on D27. Firefly ambient and Firefly setpoint come from the 250k Firefly bus.</p>
  <div class="grid">
    <div class="kv"><b>Battery</b><div class="val" id="v">loading...</div></div>
    <div class="kv"><b>DS18B20 sensor (D27)</b><div class="val" id="ds">loading...</div><p class="sub" id="dsSub"></p></div>
    <div class="kv"><b>Firefly ambient</b><div class="val" id="ffa">loading...</div><p class="sub" id="ffaSub"></p></div>
    <div class="kv"><b>Firefly setpoint</b><div class="val" id="ffs">loading...</div><p class="sub" id="ffsSub"></p></div>
  </div>
  <h2>Lithionics DC values (250k RV-C)</h2>
  <p>Read-only values from source 0x46 (Lithionics BMS) and 0x85 (charger/inverter). Each card shows the value, source frame, meaning, decode formula, and confidence.</p>
  <div id="dcCards" class="dcgrid"><p class="sub">Loading...</p></div>
  <p>JSON paths: <code>GET /api/battery</code>, <code>GET /api/temperature</code>, <code>GET /api/dc</code></p>
  <p>Other read-only paths: <code>/api/status</code>, <code>/api/errlog</code>, <code>/api/settings</code></p>
</div>
<button onclick="location.href='/'">Home</button>
<button onclick="location.href='/api/battery'">Open /api/battery JSON</button>
<button onclick="location.href='/api/temperature'">Open /api/temperature JSON</button>
<button onclick="location.href='/api/dc'">Open /api/dc JSON</button>
<script>
function ageText(ms){
  const n = Number(ms);
  if(ms === null || ms === undefined || isNaN(n) || n < 0) return 'never';
  if(n < 1000) return 'now';
  const s = Math.floor(n / 1000);
  if(s < 60) return s + ' s ago';
  return Math.floor(s / 60) + ' min ago';
}
async function load(){
  try{
    const r = await fetch('/api/battery', {cache:'no-store'});
    const j = await r.json();
    document.getElementById('v').textContent = j.batteryVoltage != null ? (Number(j.batteryVoltage).toFixed(2) + ' V') : 'No voltage frame yet';
  }catch(e){ document.getElementById('v').textContent = 'Request failed'; }
  try{
    const r = await fetch('/api/temperature', {cache:'no-store'});
    const t = await r.json();
    const ds = t.ds18b20 || {};
    const fa = t.fireflyAmbient || {};
    const fs = t.fireflySetpoint || {};
    const dsOk = ds.valid === true;
    const dsFresh = ds.fresh === true;
    document.getElementById('ds').textContent = dsOk ? (Number(ds.tempF).toFixed(1) + ' \u00b0F (' + Number(ds.tempC).toFixed(2) + ' \u00b0C)') : 'No reading';
    document.getElementById('dsSub').textContent = dsOk ? (dsFresh ? 'Fresh, ' : 'Stale, ') + ageText(ds.ageMs) + (ds.rom ? ' - ROM ' + ds.rom : '') : 'Check the sensor on D27';
    const faOk = fa.valid === true;
    document.getElementById('ffa').textContent = faOk ? (Number(fa.tempF).toFixed(1) + ' \u00b0F') : 'No reading';
    document.getElementById('ffaSub').textContent = faOk ? (fa.fresh === true ? 'Fresh, ' : 'Stale, ') + ageText(fa.ageMs) : 'No Firefly ambient frame yet';
    const fsOk = fs.valid === true;
    document.getElementById('ffs').textContent = fsOk ? (Number(fs.tempF).toFixed(0) + ' \u00b0F') : 'No reading';
    document.getElementById('ffsSub').textContent = fsOk ? ageText(fs.ageMs) : 'No Firefly setpoint frame yet';
  }catch(e){
    document.getElementById('ds').textContent = 'Request failed';
    document.getElementById('ffa').textContent = 'Request failed';
    document.getElementById('ffs').textContent = 'Request failed';
  }
}
function dcLine(card, text){
  const p = document.createElement('p');
  p.className = 'sub';
  p.textContent = text;
  card.appendChild(p);
}
function dcCard(title, big, lines){
  const card = document.createElement('div');
  card.className = 'dc';
  const h = document.createElement('h3');
  h.textContent = title;
  card.appendChild(h);
  const b = document.createElement('div');
  b.className = 'val';
  b.textContent = big;
  card.appendChild(b);
  lines.forEach(function(t){ if(t) dcLine(card, t); });
  return card;
}
function dcSourceLine(o){
  return 'Source: 0x' + o.dgn + ' ' + o.message + ' | CAN ID 0x' + o.canId + ' | source address 0x' + o.sourceAddress + ' (' + o.sourceName + ') | frame priority ' + o.framePriority + ' | DLC ' + o.dlc;
}
function dcFrameLine(o){
  return 'Frame: raw ' + o.rawPayload + ' | ' + ageText(o.ageMs) + ' | updates ' + o.updates;
}
function dcMissing(title, o){
  return dcCard(title, 'No data', [
    'No frame received yet for DGN 0x' + o.dgn + '.',
    'Meaning: ' + o.meaning,
    'Confidence: ' + o.confidence,
    'Caveat: ' + o.caveat
  ]);
}
async function loadDc(){
  const host = document.getElementById('dcCards');
  try{
    const r = await fetch('/api/dc', {cache:'no-store'});
    const j = await r.json();
    host.innerHTML = '';
    const h = j.items.houseBattery || {};
    if(h.valid){
      host.appendChild(dcCard('House battery bank', Number(h.voltageV).toFixed(2) + ' V', [
        'Current: ' + Number(h.currentA).toFixed(3) + ' A (' + h.currentNegativeMeans + ')',
        dcSourceLine(h),
        'Meaning: ' + h.meaning,
        dcFrameLine(h),
        'Decode: instance ' + h.instance + ', device priority ' + h.devicePriority + ' (' + h.devicePriorityMeaning + '); voltage raw ' + h.voltageRaw + ' x ' + h.voltageScaleV + ' V; current raw ' + h.currentRawUnsigned + ' with formula ' + h.currentFormula,
        'Note: ' + h.note,
        'Confidence: ' + h.confidence,
        'Caveat: ' + h.caveat
      ]));
    } else host.appendChild(dcMissing('House battery bank', h));
    const s = j.items.houseBatterySoc || {};
    if(s.valid){
      host.appendChild(dcCard('House battery state of charge (SOC)', Number(s.socPercent).toFixed(1) + ' % SOC', [
        'Temperature: ' + Number(s.temperatureC).toFixed(2) + ' C (' + Number(s.temperatureF).toFixed(1) + ' F)',
        dcSourceLine(s),
        'Meaning: ' + s.meaning,
        dcFrameLine(s),
        'Decode: instance ' + s.instance + ', device priority ' + s.devicePriority + ' (' + s.devicePriorityMeaning + '); temperature raw ' + s.temperatureRaw + ' with formula ' + s.temperatureFormula + '; SOC raw ' + s.socRaw + ' x ' + s.socScalePercentPerBit + ' %; time remaining ' + (s.timeRemainingAvailable ? s.timeRemainingRaw : 'not available (FF FF)') + '; byte 7 = 0x' + s.byte7Hex,
        'Confidence: ' + s.confidence,
        'Caveat: ' + s.caveat
      ]));
    } else host.appendChild(dcMissing('House battery state of charge (SOC)', s));
    const b = j.items.bmsCharger || {};
    if(b.valid){
      host.appendChild(dcCard('BMS-reported charger (Lithionics)', Number(b.chargerVoltageV).toFixed(2) + ' V', [
        'BMS-reported charger current: ' + Number(b.chargerCurrentA).toFixed(1) + ' A (likely a limit)',
        dcSourceLine(b),
        'Meaning: ' + b.meaning,
        dcFrameLine(b),
        'Decode: battery ID ' + b.batteryId + '; voltage raw ' + b.chargerVoltageRaw + ' x ' + b.chargerVoltageScaleV + ' V; current raw ' + b.chargerCurrentRaw + ' with formula ' + b.chargerCurrentFormula + '; charger status raw 0x' + b.chargerStatusRaw + ' (decoded: ' + (b.chargerStatusDecoded ? 'yes' : 'no') + '); byte 7 = 0x' + b.byte7Hex,
        'Confidence: ' + b.confidence,
        'Caveat: ' + b.caveat
      ]));
    } else host.appendChild(dcMissing('BMS-reported charger (Lithionics)', b));
    const c = j.items.charger || {};
    if(c.valid){
      host.appendChild(dcCard('Charger measured DC output', Number(c.chargingVoltageV).toFixed(2) + ' V', [
        'Charging current: ' + Number(c.chargingCurrentA).toFixed(2) + ' A',
        'Charger temperature: ' + c.chargerTempC + ' C (' + Number(c.chargerTempF).toFixed(1) + ' F)',
        dcSourceLine(c),
        'Meaning: ' + c.meaning,
        dcFrameLine(c),
        'Decode: instance ' + c.instance + ', DC source instance ' + c.dcSourceInstance + ', charger priority ' + c.chargerPriority + '; voltage raw ' + c.chargingVoltageRaw + ' x ' + c.chargingVoltageScaleV + ' V; current raw ' + c.chargingCurrentRaw + ' with formula ' + c.chargingCurrentFormula + '; temperature formula ' + c.chargerTempFormula,
        'Confidence: ' + c.confidence,
        'Caveat: ' + c.caveat
      ]));
    } else host.appendChild(dcMissing('Charger measured DC output', c));
    const inv = j.items.inverter || {};
    if(inv.valid){
      host.appendChild(dcCard('Inverter DC input', Number(inv.dcVoltageV).toFixed(2) + ' V', [
        'Inverter DC amperage: ' + Number(inv.dcAmperageA).toFixed(2) + ' A',
        'Bytes 5-7: ' + inv.bytes5to7Hex + ' (FF = not available)',
        dcSourceLine(inv),
        'Meaning: ' + inv.meaning,
        dcFrameLine(inv),
        'Decode: instance ' + inv.instance + '; voltage raw ' + inv.dcVoltageRaw + ' x ' + inv.dcVoltageScaleV + ' V; amperage raw ' + inv.dcAmperageRaw + ' with formula ' + inv.dcAmperageFormula,
        'Confidence: ' + inv.confidence,
        'Caveat: ' + inv.caveat
      ]));
    } else host.appendChild(dcMissing('Inverter DC input', inv));
  }catch(e){
    host.innerHTML = '<p class="sub">DC request failed.</p>';
  }
}
load();
setInterval(load, 2000);
loadDc();
setInterval(loadDc, 2000);
</script>
</body>
</html>
)rawliteral";

void handleApiPage() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", API_HTML);
}

void handleApiBattery() {
  uint8_t valid = 0, sa = 0, pri = 0;
  uint16_t raw = 0;
  uint32_t ms = 0, updates = 0;
  portENTER_CRITICAL(&g_sharedCanMux);
  valid = g_sharedCan.batteryValid;
  raw = g_sharedCan.batteryRaw;
  sa = g_sharedCan.batterySa;
  pri = g_sharedCan.batteryPriority;
  ms = g_sharedCan.batteryMs;
  updates = g_sharedCan.batteryUpdates;
  portEXIT_CRITICAL(&g_sharedCanMux);
  const uint32_t now = millis();
  char json[320];
  if (valid) {
    const float volts = static_cast<float>(raw) * 0.05f;
    snprintf(json, sizeof(json),
             "{\"ok\":true,\"batteryVoltage\":%.2f,\"unit\":\"V\",\"raw\":%u,\"scale\":0.05,\"dgn\":\"1FFFD\",\"sourceAddress\":\"%02X\",\"sourcePriority\":%u,\"ageMs\":%lu,\"updates\":%lu,\"readOnly\":true}",
             static_cast<double>(volts), static_cast<unsigned>(raw), static_cast<unsigned>(sa),
             static_cast<unsigned>(pri), static_cast<unsigned long>(now - ms),
             static_cast<unsigned long>(updates));
  } else {
    snprintf(json, sizeof(json),
             "{\"ok\":false,\"batteryVoltage\":null,\"unit\":\"V\",\"dgn\":\"1FFFD\",\"readOnly\":true,\"msg\":\"No battery voltage frame received yet\"}");
  }
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

void handleApiTemperature() {
  const uint32_t now = millis();
  const bool dsOk = g_ds18b20Valid && g_ds18b20Ms != 0;
  const bool dsFresh = ds18b20Fresh(now);
  const long dsAge = dsOk ? static_cast<long>(now - g_ds18b20Ms) : -1L;
  const bool ffAmbOk = g_fireflyRoomValid && g_fireflyRoomRxMs != 0;
  const bool ffAmbFresh = controlRoomFresh(now);
  const long ffAmbAge = ffAmbOk ? static_cast<long>(now - g_fireflyRoomRxMs) : -1L;
  float ffAmbF = 0.0f;
  if (g_fireflyRoomValid) {
    float c = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    ffAmbF = c * 9.0f / 5.0f + 32.0f;
  }
  const bool ffSpOk = g_hasFireflySetpoint && g_setpointRxMs != 0;
  const long ffSpAge = ffSpOk ? static_cast<long>(now - g_setpointRxMs) : -1L;
  char rom[24] = "";
  if (g_ds18b20HaveAddr) {
    snprintf(rom, sizeof(rom), "%02X%02X%02X%02X%02X%02X%02X%02X",
             g_ds18b20Addr[0], g_ds18b20Addr[1], g_ds18b20Addr[2], g_ds18b20Addr[3],
             g_ds18b20Addr[4], g_ds18b20Addr[5], g_ds18b20Addr[6], g_ds18b20Addr[7]);
  }
  char json[600];
  snprintf(json, sizeof(json),
           "{\"ok\":true,"
           "\"ds18b20\":{\"valid\":%s,\"fresh\":%s,\"tempC\":%.2f,\"tempF\":%.2f,\"ageMs\":%ld,\"updates\":%lu,\"pin\":\"D27\",\"rom\":\"%s\"},"
           "\"fireflyAmbient\":{\"valid\":%s,\"fresh\":%s,\"tempF\":%.1f,\"ageMs\":%ld},"
           "\"fireflySetpoint\":{\"valid\":%s,\"tempF\":%u,\"ageMs\":%ld},"
           "\"readOnly\":true}",
           dsOk ? "true" : "false", dsFresh ? "true" : "false",
           static_cast<double>(dsOk ? g_ds18b20TempC : 0.0f),
           static_cast<double>(dsOk ? g_ds18b20TempF : 0.0f),
           dsAge, static_cast<unsigned long>(g_ds18b20Updates), rom,
           ffAmbOk ? "true" : "false", ffAmbFresh ? "true" : "false",
           static_cast<double>(ffAmbF), ffAmbAge,
           ffSpOk ? "true" : "false", static_cast<unsigned>(g_fireflySetpointF), ffSpAge);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

static uint16_t apiLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static uint32_t apiLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

static String apiRawPayloadHex(const ApiDcSnapshot& s) {
  if (!s.valid || s.dlc == 0) return String("");
  char buf[32];
  size_t pos = 0;
  for (uint8_t i = 0; i < s.dlc && i < 8; ++i) {
    if (i > 0) buf[pos++] = ' ';
    snprintf(buf + pos, sizeof(buf) - pos, "%02X", static_cast<unsigned>(s.data[i]));
    pos += 2;
  }
  buf[pos] = '\0';
  return String(buf);
}

static void appendDcSnapshotJson(String& out, const ApiDcSnapshot& s,
                                 uint32_t dgn, const char* message,
                                 const char* meaning, const char* sourceName,
                                 const char* confidence, const char* caveat,
                                 const String& extra, uint32_t now) {
  const uint32_t canId = (6UL << 26) | ((dgn & 0x3FFFFUL) << 8) |
                         static_cast<uint32_t>(s.sa);
  const String raw = apiRawPayloadHex(s);
  char head[720];
  snprintf(head, sizeof(head),
           "{\"valid\":%s,\"dgn\":\"%05lX\",\"message\":\"%s\","
           "\"canId\":\"%08lX\",\"framePriority\":6,"
           "\"sourceAddress\":\"%02X\",\"sourceAddressDec\":%u,"
           "\"sourceName\":\"%s\",\"dlc\":%u,\"rawPayload\":\"%s\","
           "\"meaning\":\"%s\",\"confidence\":\"%s\",\"caveat\":\"%s\"",
           s.valid ? "true" : "false", static_cast<unsigned long>(dgn), message,
           static_cast<unsigned long>(canId),
           static_cast<unsigned>(s.sa), static_cast<unsigned>(s.sa),
           sourceName, static_cast<unsigned>(s.dlc), raw.c_str(),
           meaning, confidence, caveat);
  out += head;
  if (s.valid) {
    char tail[96];
    snprintf(tail, sizeof(tail), ",\"ageMs\":%lu,\"updates\":%lu",
             static_cast<unsigned long>(now - s.ms),
             static_cast<unsigned long>(s.updates));
    out += tail;
    out += extra;
  } else {
    out += ",\"reason\":\"No frame received yet for this DGN.\"";
  }
  out += "}";
}

void handleApiDc() {
  ApiDcSnapshot house{}, soc{}, bmsChg{}, charger{}, inverter{};
  portENTER_CRITICAL(&g_sharedCanMux);
  house = g_sharedCan.dcHouse;
  soc = g_sharedCan.dcSoc;
  bmsChg = g_sharedCan.dcBmsCharger;
  charger = g_sharedCan.dcCharger;
  inverter = g_sharedCan.dcInverter;
  portEXIT_CRITICAL(&g_sharedCanMux);
  const uint32_t now = millis();

  String houseExtra;
  if (house.valid && house.dlc >= 8) {
    const uint16_t vRaw = apiLe16(house.data + 2);
    const uint32_t iRaw = apiLe32(house.data + 4);
    const int64_t iDelta = static_cast<int64_t>(iRaw) - 2000000000LL;
    const double volts = static_cast<double>(vRaw) * 0.05;
    const double amps = static_cast<double>(iDelta) * 0.001;
    char buf[700];
    snprintf(buf, sizeof(buf),
             ",\"instance\":%u,\"devicePriority\":%u,"
             "\"devicePriorityMeaning\":\"120 = battery/SOC device\","
             "\"voltageV\":%.2f,\"voltageRaw\":%u,\"voltageScaleV\":0.05,"
             "\"currentA\":%.3f,\"currentRawUnsigned\":%lu,"
             "\"currentFormula\":\"(raw - 2000000000) * 0.001 A\","
             "\"currentNegativeMeans\":\"charging (per Lithionics example)\","
             "\"note\":\"House bank. Negative current is a small charge; 0.000 A when idle.\"",
             static_cast<unsigned>(house.data[0]), static_cast<unsigned>(house.data[1]),
             volts, static_cast<unsigned>(vRaw), amps,
             static_cast<unsigned long>(iRaw));
    houseExtra = buf;
  }

  String socExtra;
  if (soc.valid && soc.dlc >= 7) {
    const uint16_t tRaw = apiLe16(soc.data + 2);
    const double tempC = static_cast<double>(tRaw) * 0.03125 - 273.0;
    const double tempF = tempC * 9.0 / 5.0 + 32.0;
    const double socPct = static_cast<double>(soc.data[4]) * 0.5;
    const uint16_t timeRaw = apiLe16(soc.data + 5);
    const bool timeOk = (timeRaw != 0xFFFF);
    char buf[700];
    snprintf(buf, sizeof(buf),
             ",\"instance\":%u,\"devicePriority\":%u,"
             "\"devicePriorityMeaning\":\"120 = battery/SOC device\","
             "\"temperatureC\":%.2f,\"temperatureF\":%.2f,\"temperatureRaw\":%u,"
             "\"temperatureFormula\":\"raw * 0.03125 - 273 C\","
             "\"socPercent\":%.1f,\"socRaw\":%u,\"socScalePercentPerBit\":0.5,"
             "\"timeRemainingRaw\":\"%04X\",\"timeRemainingAvailable\":%s,"
             "\"byte7Hex\":\"%02X\"",
             static_cast<unsigned>(soc.data[0]), static_cast<unsigned>(soc.data[1]),
             tempC, tempF, static_cast<unsigned>(tRaw), socPct,
             static_cast<unsigned>(soc.data[4]), static_cast<unsigned>(timeRaw),
             timeOk ? "true" : "false", static_cast<unsigned>(soc.data[7]));
    socExtra = buf;
  }

  String bmsChgExtra;
  if (bmsChg.valid && bmsChg.dlc >= 7) {
    const uint16_t vRaw = apiLe16(bmsChg.data + 1);
    const double volts = static_cast<double>(vRaw) * 0.05;
    const uint16_t cRaw = apiLe16(bmsChg.data + 3);
    const int32_t cDelta = static_cast<int32_t>(cRaw) - 32000;
    const double amps = static_cast<double>(cDelta) * 0.05;
    const uint16_t statusRaw = apiLe16(bmsChg.data + 5);
    char buf[700];
    snprintf(buf, sizeof(buf),
             ",\"batteryId\":%u,"
             "\"chargerVoltageV\":%.2f,\"chargerVoltageRaw\":%u,\"chargerVoltageScaleV\":0.05,"
             "\"chargerCurrentA\":%.1f,\"chargerCurrentRaw\":%u,"
             "\"chargerCurrentFormula\":\"(raw - 32000) * 0.05 A\","
             "\"chargerStatusRaw\":\"%04X\",\"chargerStatusDecoded\":false,"
             "\"byte7Hex\":\"%02X\"",
             static_cast<unsigned>(bmsChg.data[0]), volts,
             static_cast<unsigned>(vRaw), amps, static_cast<unsigned>(cRaw),
             static_cast<unsigned>(statusRaw), static_cast<unsigned>(bmsChg.data[7]));
    bmsChgExtra = buf;
  }

  String chargerExtra;
  if (charger.valid && charger.dlc >= 7) {
    const uint16_t vRaw = apiLe16(charger.data + 3);
    const double volts = static_cast<double>(vRaw) * 0.05;
    const uint16_t cRaw = apiLe16(charger.data + 5);
    const int32_t cDelta = static_cast<int32_t>(cRaw) - 32000;
    const double amps = static_cast<double>(cDelta) * 0.05;
    const int chargerTempC = static_cast<int>(charger.data[7]) - 40;
    const double chargerTempF = static_cast<double>(chargerTempC) * 9.0 / 5.0 + 32.0;
    char buf[700];
    snprintf(buf, sizeof(buf),
             ",\"instance\":%u,\"dcSourceInstance\":%u,\"chargerPriority\":%u,"
             "\"chargingVoltageV\":%.2f,\"chargingVoltageRaw\":%u,\"chargingVoltageScaleV\":0.05,"
             "\"chargingCurrentA\":%.2f,\"chargingCurrentRaw\":%u,"
             "\"chargingCurrentFormula\":\"(raw - 32000) * 0.05 A\","
             "\"chargerTempC\":%d,\"chargerTempF\":%.1f,"
             "\"chargerTempFormula\":\"byte 7 - 40 C\"",
             static_cast<unsigned>(charger.data[0]),
             static_cast<unsigned>(charger.data[1]),
             static_cast<unsigned>(charger.data[2]), volts,
             static_cast<unsigned>(vRaw), amps, static_cast<unsigned>(cRaw),
             chargerTempC, chargerTempF);
    chargerExtra = buf;
  }

  String inverterExtra;
  if (inverter.valid && inverter.dlc >= 5) {
    const uint16_t vRaw = apiLe16(inverter.data + 1);
    const double volts = static_cast<double>(vRaw) * 0.05;
    const uint16_t aRaw = apiLe16(inverter.data + 3);
    const int32_t aDelta = static_cast<int32_t>(aRaw) - 32000;
    const double amps = static_cast<double>(aDelta) * 0.05;
    char buf[700];
    snprintf(buf, sizeof(buf),
             ",\"instance\":%u,"
             "\"dcVoltageV\":%.2f,\"dcVoltageRaw\":%u,\"dcVoltageScaleV\":0.05,"
             "\"dcAmperageA\":%.2f,\"dcAmperageRaw\":%u,"
             "\"dcAmperageFormula\":\"(raw - 32000) * 0.05 A\","
             "\"bytes5to7Hex\":\"%02X %02X %02X\"",
             static_cast<unsigned>(inverter.data[0]), volts,
             static_cast<unsigned>(vRaw), amps, static_cast<unsigned>(aRaw),
             static_cast<unsigned>(inverter.data[5]),
             static_cast<unsigned>(inverter.data[6]),
             static_cast<unsigned>(inverter.data[7]));
    inverterExtra = buf;
  }

  String json;
  json.reserve(4096);
  json += "{\"ok\":true,\"readOnly\":true,\"bus\":\"250k RV-C\",\"items\":{";
  json += "\"houseBattery\":";
  appendDcSnapshotJson(json, house, 0x1FFFDUL, "DC_SOURCE_STATUS_1",
                       "House battery bank voltage and current.",
                       "Lithionics BMS (house battery)",
                       "Decoded from 1FFFD sample frames; 53.7-53.8 V and -0.4 to 0.0 A match the capture.",
                       "Current sign and offset come from the Lithionics example. Voltage/current are house bank values.",
                       houseExtra, now);
  json += ",\"houseBatterySoc\":";
  appendDcSnapshotJson(json, soc, 0x1FFFCUL, "DC_SOURCE_STATUS_2",
                       "House battery temperature and state of charge (SOC).",
                       "Lithionics BMS (house battery)",
                       "Decoded from 1FFFC sample frames; 13.00 C and 97.0% SOC match the capture.",
                       "Byte 7 = 0xFC is reserved/unclear. Time remaining is FF FF (not available).",
                       socExtra, now);
  json += ",\"bmsCharger\":";
  appendDcSnapshotJson(json, bmsChg, 0x0FF83UL, "PROP_BMS_STATUS_4",
                       "CAN charger voltage and current reported by the BMS. The current matches the BMS charge limit.",
                       "Lithionics BMS",
                       "Decoded from PROP_BMS_STATUS_4; 54.40 V matches the BMS desired charge voltage.",
                       "330 A is likely a limit, not measured output. Actual charger current is in 0x1FEA3 (about 2.9-4.1 A). Charger status raw 0x8565 is not decoded.",
                       bmsChgExtra, now);
  json += ",\"charger\":";
  appendDcSnapshotJson(json, charger, 0x1FEA3UL, "CHARGER_STATUS_2",
                       "Measured DC output from the charger/inverter: charging voltage, charging current and charger temperature.",
                       "Charger/inverter (KISAE, source 0x85)",
                       "Decoded from CHARGER_STATUS_2 samples; 53.90 V, 2.9-4.1 A and 26-27 C match the capture.",
                       "These are measured/status values, not control settings. The 30 A in 0x1FFC7 is a control setting.",
                       chargerExtra, now);
  json += ",\"inverter\":";
  appendDcSnapshotJson(json, inverter, 0x1FEE8UL, "INVERTER_DC_STATUS",
                       "Inverter DC input voltage and amperage.",
                       "Charger/inverter (KISAE, source 0x85)",
                       "Decoded from INVERTER_DC_STATUS samples; 53.90 V and 2.9-4.1 A match the charger output.",
                       "Current sign/direction is not independently verified. Bytes 5-7 are FF (not available).",
                       inverterExtra, now);
  json += "}}";

  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", json);
}

void logPeriodicStatus(uint32_t now) {
  const bool canActive = (now - g_lastCanRxMs) <= CAN_ACTIVE_WINDOW_MS;
  const uint32_t interval = canActive ? STATUS_ACTIVE_MS : STATUS_IDLE_MS;
  if ((now - g_lastStatusLogMs) < interval) return;
  g_lastStatusLogMs = now;
  Serial.printf("[STATUS] UI=%u MCP=%s | 250kRX=%lu 500kRX=%lu TX=%lu | Firefly=%s %uF | AP=%s | heap=%u largest=%u\n",
                static_cast<unsigned>(g_phase), mcpPhaseName(),
                static_cast<unsigned long>(g_250kRxCount),
                static_cast<unsigned long>(g_500kRxCount),
                static_cast<unsigned long>(g_500kTxCount),
                modeText(g_fireflyDesiredMode), g_fireflySetpointF,
                WiFi.softAPIP().toString().c_str(),
                ESP.getFreeHeap(), ESP.getMaxAllocHeap());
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
  .result{padding:8px 12px;border-radius:8px;margin:8px 0 0;font-size:13px;background:#374151;color:#9ca3af}
  .result.ok{background:#065f46;color:#a7f3d0}.result.bad{background:#7f1d1d;color:#fecaca}
  button{border:0;border-radius:10px;padding:28px 40px;font-weight:900;cursor:pointer;font-size:20px;min-height:72px;min-width:200px;display:block;width:100%;margin:10px 0}
  button:active{transform:scale(0.97)}
  .btn-pri{background:#2563eb;color:#fff}.btn-sec{background:#4f46e5;color:#fff}.btn-live{background:#16a34a;color:#fff}.btn-red{background:#dc2626;color:#fff}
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
  <div id="cmdResult" class="result">No command sent yet.</div>
</div>
<div id="goLiveModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:80;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:12px;padding:16px;max-width:460px">
    <h3 style="color:#fde68a;margin-top:0">GO LIVE during heat test</h3>
    <p style="color:#f3f4f6;font-size:14px">A heat test is running. To start LIVE, the bridge must stop the heat test first. It sends OFF until the heater is idle, then starts LIVE as pending.</p>
    <div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:12px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('goLiveModal').style.display='none'">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="goLiveTestStop()">Stop heat test, then LIVE pending</button>
    </div>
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
  <p>RX page showing primary Firefly frame status. The MCP2515 runs in Normal mode with software filter active; hardware accept-all. No data TX on the 250k bus, except the one Firefly panel-style heat OFF frame after a LIVE heater failure (Rule 21).</p>
  <button class="btn-sec" onclick="location.href='/test-250k'">Open 250k Test Page</button>
</div>
<div class="card">
  <h3>Access Point Settings</h3>
  <p>Change Wi-Fi AP name (SSID) and password. Saved in ESP32 NVS.</p>
  <button class="btn-sec" onclick="location.href='/settings'">Open Settings</button>
  <button class="btn-sec" onclick="location.href='/api'">Open API Page (battery voltage)</button>
  <button class="btn-red" onclick="turnWifiOff()">Turn Wi-Fi OFF</button>
  <p>Wi-Fi OFF disconnects this page. The CAN bridge keeps running. Turn Wi-Fi back on with the Buffy Bridge BLE app (paired) or with USB serial <b>wifi on</b> (115200 baud). The OFF state is saved across reboots.</p>
</div>
<div id="stopBridgeModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.8);z-index:90;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:520px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">Stop bridge - heater may be running</h2>
    <p style="color:#f3f4f6;font-size:14px">The bridge cannot confirm the heater is idle. Choose how to stop.</p>
    <ul style="color:#d1d5db;font-size:13px;margin:6px 0 10px 18px">
      <li><b>Stop + send OFF</b> (recommended): send OFF + heartbeat until the heater reports idle, or 7 minutes pass.</li>
      <li><b>Stop silently</b>: stop all bridge TX at once. No OFF is sent. The heater may keep running.</li>
      <li><b>Cancel</b>: keep the bridge running. No frame is sent.</li>
    </ul>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="closeStopBridge()">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#dc2626;color:#fff" onclick="closeStopBridge();act('stop_bridge_silent')">Stop silently (NO OFF)</button>
      <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#2563eb;color:#fff" onclick="closeStopBridge();act('stop_bridge')">Stop + send OFF</button>
    </div>
  </div>
</div>
<script>
function closeStopBridge(){ var m=document.getElementById('stopBridgeModal'); if(m) m.style.display='none'; }
async function requestStopBridge(){
  let s = null;
  try { const r = await fetch('/api/status', {cache:'no-store'}); s = await r.json(); } catch(e) {}
  const mayRun = (!s) || s.heatTestRunning === 'true' || s.liveHeatOn === 'true' || s.heaterIdle !== 'true';
  if (mayRun) {
    const m = document.getElementById('stopBridgeModal'); if(m){ m.style.display='flex'; return; }
  }
  act('stop_bridge');
}
</script>
<script>
async function postCmd(cmd){
  try {
    const r = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await r.text();
    try { return JSON.parse(t); } catch(e) { return {ok: r.ok, msg: t || ('HTTP ' + r.status)}; }
  } catch(e) { return {ok:false, msg:'Request failed: ' + e}; }
}
function cleanMsg(msg){
  return String(msg || '').trim().replace(/^(?:\[[A-Za-z0-9 _.-]+\]\s*)+/, '');
}
function fmtAge(ms){
  const n = Number(ms);
  if(ms === null || ms === undefined || isNaN(n) || n < 0) return 'never';
  if(n < 1000) return 'now';
  const s = Math.floor(n / 1000);
  if(s < 60) return s + ' s ago';
  if(s < 3600) return Math.floor(s / 60) + ' min ago';
  return Math.floor(s / 3600) + ' h ago';
}
function hasAge(ms){
  const n = Number(ms);
  return !(ms === null || ms === undefined || isNaN(n) || n < 0);
}
function ageClass(ms, freshMs){
  if(!hasAge(ms)) return 'bad';
  return Number(ms) <= freshMs ? 'ok' : 'warn';
}
function showCmdResult(id, j){
  const d = document.getElementById(id);
  if(!d) return;
  d.className = 'result ' + (j.ok ? 'ok' : 'bad');
  d.textContent = (j.ok ? 'PASS: ' : 'FAIL: ') + cleanMsg(j.msg);
}
let homeStatus = null;
function requestGoLive(){
  if(homeStatus && homeStatus.heatTestRunning === 'true' && homeStatus.livePending !== 'true'){
    const m = document.getElementById('goLiveModal'); if(m){ m.style.display = 'flex'; return; }
  }
  act('golive');
}
async function goLiveTestStop(){
  const m = document.getElementById('goLiveModal'); if(m) m.style.display = 'none';
  await act('golive');
}
async function turnWifiOff(){
  if(!confirm('Turn Wi-Fi OFF?\n\nThis web page will disconnect. The bridge keeps running.\nTurn Wi-Fi back on with the Buffy Bridge BLE app or with USB serial: wifi on\n\nThe OFF state is saved across reboots.')) return;
  const d = document.getElementById('cmdResult');
  const j = await postCmd('wifi off');
  if(j.ok){
    if(d){ d.className='result warn'; d.textContent='Wi-Fi is turning OFF. This page will disconnect now. Use the BLE app or USB serial "wifi on" to turn it back on.'; }
  } else {
    showCmdResult('cmdResult', j);
  }
}
async function act(cmd){
  const btn = document.getElementById('homeLiveBtn');
  btn.disabled = true;
  const d = document.getElementById('cmdResult');
  if(d){ d.className='result'; d.textContent='Sending "' + cmd + '"...'; }
  const j = await postCmd(cmd);
  showCmdResult('cmdResult', j);
  btn.disabled = false;
  if (cmd === 'golive' && j.ok) { location.href = '/bridge'; return; }
  refresh();
}
async function refresh(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    homeStatus = s;
    const p = s.phase;
    document.getElementById('homePhase').textContent = s.phaseName || ('Phase ' + p);
    document.getElementById('homePhase').className = 'badge ' + (p === 6 ? 'live' : (p === 0 ? 'ok' : 'warn'));
    document.getElementById('homeTx').textContent = s.liveMode === 'true' ? 'LIVE' : 'IDLE';
    document.getElementById('homeTx').className = 'badge ' + (s.liveMode === 'true' ? 'live' : 'bad');
    const liveBtn = document.getElementById('homeLiveBtn');
    const liveLabel = document.getElementById('homeLiveLabel');
    if (s.liveMode === 'true') {
      liveLabel.textContent = 'LIVE BRIDGE';
      liveLabel.className = 'badge live';
      liveBtn.textContent = 'STOP LIVE BRIDGE';
      liveBtn.className = 'btn-red';
      liveBtn.onclick = function(){ requestStopBridge(); };
    } else {
      liveLabel.textContent = 'IDLE';
      liveLabel.className = 'badge bad';
      liveBtn.textContent = 'GO LIVE';
      liveBtn.className = 'btn-live';
      liveBtn.onclick = function(){ requestGoLive(); };
    }
    document.getElementById('home250').textContent = s.rx250 + ' frames, last frame ' + fmtAge(s.age250Ms) + ', overflows ' + s.rxOverflows;
    document.getElementById('home250').className = 'badge ' + ageClass(s.age250Ms, 5000);
    document.getElementById('home500').textContent = (s.rx500||0) + ' RX / ' + (s.tx500||0) + ' TX, last heater frame ' + fmtAge(s.age500RxMs) + ', TWAI missed ' + s.twaiMiss + ', bus errors ' + s.twaiErr;
    document.getElementById('home500').className = 'badge ' + ageClass(s.age500RxMs, 5000);
    document.getElementById('homeErr').textContent = s.errTotal + (s.errRep > 1 ? ' (x' + s.errRep + ')' : '');
  } catch(e){}
}
setInterval(refresh, 2000);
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
  .warnflag{display:inline-block;margin-left:6px;padding:0 6px;border-radius:50%;background:#92400e;color:#fde68a;font-weight:900;text-decoration:none;font-size:12px}
  .warnflag:hover{background:#b45309}
  .result{padding:8px 12px;border-radius:8px;margin:8px 0 0;font-size:13px;background:#374151;color:#9ca3af}
  .result.ok{background:#065f46;color:#a7f3d0}.result.bad{background:#7f1d1d;color:#fecaca}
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
    </div>
    <div style="margin-top:8px;display:flex;gap:8px;flex-wrap:wrap">
      <button id="btnGoLiveTop" class="btn-live" style="font-size:18px;padding:20px 32px;min-height:60px">GO LIVE</button>
      <button id="btnForceOff" class="btn-red" style="font-size:16px;padding:16px 22px;min-height:52px" onclick="openForceOffConfirm()">FORCE HEATER OFF</button>
    </div>
  </div>
  <div class="msg" id="msgLine">Listening passively on both buses. TX is locked until you approve it via the web UI.</div>
  <div id="cmdResult" class="result">No command sent yet.</div>
</div>

<div class="card">
  <h2>Heater Status (500k TWAI)</h2>
  <div class="entity-box">
    <div class="kv"><b>Bridge Phase</b><span id="hPhase">-</span></div>
    <div class="kv"><b>MCP Phase</b><span id="hMcp">-</span></div>
    <div class="kv"><b>Heater State (0x2C4)</b><span id="hState">-</span></div>
    <div class="kv"><b>Heater Fault (0x2C4)</b><span id="hFault">-</span></div>
    <div class="kv"><b>Heater Status Frame Seen</b><span id="hStatAge">-</span></div>
    <div class="kv"><b>Heater Heartbeat Seen (0x625)</b><span id="hAliveAge">-</span></div>
    <div class="kv"><b>Cooling Active</b><span id="hCool">-</span></div>
    <div class="kv"><b>Sim Cooling</b><span id="hCoolSim">-</span></div>
    <div class="kv"><b>Settle Remaining</b><span id="hSettle">-</span> s</div>
    <div class="kv"><b>Heater Frames RX / Bridge TX</b><span id="h500RxTx">- / -</span></div>
    <div class="kv"><b>Last 500k Heater Frame</b><span id="hLast500">-</span></div>
    <div class="kv"><b>Last 500k TX Frame</b><span id="hLastTx">-</span></div>
    <div class="kv"><b>Failed TX</b><span id="hTxFailed">-</span></div>
    <div class="kv"><b>TWAI Missed / Bus Errors</b><span id="hTwai">- / -</span></div>
  </div>
</div>

<div class="card">
  <h2>Firefly Status (250k MCP2515 Normal RX, software filter active; hardware accept-all)</h2>
  <div class="entity-box">
    <div class="kv"><b>Thermostat Mode (1FFE2)</b><span id="fMode">no data yet</span></div>
    <div class="kv"><b>Thermostat Frame Seen</b><span id="fLastMode">never</span></div>
    <div class="kv"><b>Setpoint</b><span id="fSpF">no data yet</span></div>
    <div class="kv"><b>Setpoint Frame Seen</b><span id="fLastSp">never</span></div>
    <div class="kv"><b>Ambient Temp (1FF9C)</b><span id="fRoom">no data yet</span></div>
    <div class="kv"><b>Ambient State</b><span id="fRoomFresh">-</span></div>
    <div class="kv"><b>Ambient Frame Seen</b><span id="fLastRoom">never</span></div>
    <div class="kv"><b>Last 250k Frame (any ID)</b><span id="fLast250Rx">never</span></div>
    <div class="kv"><b>250k Frames Received</b><span id="fRx250">0</span></div>
    <div class="kv"><b>RX Overflows (250k)</b><span id="fOvr">0</span></div>
    <div class="kv"><b>MCP Bus Errors (EFLG)</b><span id="fErrEv">0</span><a class="warnflag" href="/mcp-safety" title="What do MCP errors mean? Click for details.">!</a></div>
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
  <h2>Recent 250k Firefly Frames (MCP2515 Normal RX, software filter active; hardware accept-all)</h2>
  <pre id="recent250">Waiting for frames...</pre>
</div>

<div class="card">
  <h2>Recent TX / RX Frames (500k TWAI)</h2>
  <pre id="txFrames">No frames sent yet...</pre>
</div>

<div class="card" id="issueCard" style="display:none;border-color:#f87171">
  <h2 style="color:#fecaca">Bridge Issues</h2>
  <div id="issueList"></div>
  <p>The bridge holds normal bridging while a bus has a problem. It stays LIVE and keeps checking. Bridging resumes by itself when the problem clears. Press STOP LIVE BRIDGE to end LIVE. The FORCE HEATER OFF button always works.</p>
</div>

<div id="goLiveModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:80;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:12px;padding:16px;max-width:460px">
    <h3 style="color:#fde68a;margin-top:0">GO LIVE during heat test</h3>
    <p style="color:#f3f4f6;font-size:14px">A heat test is running. To start LIVE, the bridge must stop the heat test first. It sends OFF until the heater is idle, then starts LIVE as pending.</p>
    <div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:12px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('goLiveModal').style.display='none'">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="goLiveTestStop()">Stop heat test, then LIVE pending</button>
    </div>
  </div>
</div>

<div id="issueModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,0.75);z-index:50;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:520px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">Bus problem - bridge needs attention</h2>
    <div id="issueModalList"></div>
    <p>The bridge holds normal bridging while a bus has a problem. Stay LIVE and wait for it to clear, or stop live now.</p>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" onclick="dismissIssue()">Keep waiting</button>
      <button class="btn-red" onclick="dismissIssue();openForceOffConfirm()">Force OFF...</button>
      <button class="btn-red" onclick="requestStopBridge()">STOP LIVE</button>
    </div>
  </div>
</div>

<div id="forceOffModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,0.8);z-index:60;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:520px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">WARNING: Force heater OFF?</h2>
    <p>This sends the OFF command to the heater right now. It keeps sending OFF and heartbeat until the heater reports idle, or 7 minutes pass. It works even when TX is held by a bus problem.</p>
    <p>Use this if the heater was left running and you do not know why. The bridge will delay new HEAT commands for 30 seconds after it finishes.</p>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" onclick="closeForceOffConfirm()">Cancel</button>
      <button class="btn-red" onclick="confirmForceOff()">Yes - FORCE OFF</button>
    </div>
  </div>
</div>

<div id="forceOffLiveModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,0.8);z-index:60;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:560px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">WARNING: Force heater OFF - bridge is LIVE</h2>
    <p>The bridge is LIVE and is controlling the heater. Choose what to do. OFF is sent and repeats until the heater reports idle, or 7 minutes pass.</p>
    <ul style="color:#d1d5db;font-size:13px;margin:6px 0 10px 18px">
      <li><b>Stop LIVE and then send OFF</b>: end LIVE and go to passive listen. OFF + heartbeat are still sent until the heater is idle.</li>
      <li><b>Continue LIVE - send OFF</b>: keep LIVE on. After the heater is idle, normal bridging continues. New HEAT is delayed 30 seconds.</li>
      <li><b>Cancel</b>: do nothing. No frame is sent.</li>
    </ul>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" onclick="closeForceOffConfirm()">Cancel</button>
      <button class="btn-red" onclick="continueLiveForceOff()">Continue LIVE - send OFF</button>
      <button class="btn-red" onclick="stopLiveForceOff()">Stop LIVE and then send OFF</button>
    </div>
  </div>
</div>

<div id="stopBridgeModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.8);z-index:90;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:520px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">Stop bridge - heater may be running</h2>
    <p style="color:#f3f4f6;font-size:14px">The bridge cannot confirm the heater is idle. Choose how to stop.</p>
    <ul style="color:#d1d5db;font-size:13px;margin:6px 0 10px 18px">
      <li><b>Stop + send OFF</b> (recommended): send OFF + heartbeat until the heater reports idle, or 7 minutes pass.</li>
      <li><b>Stop silently</b>: stop all bridge TX at once. No OFF is sent. The heater may keep running.</li>
      <li><b>Cancel</b>: keep the bridge running. No frame is sent.</li>
    </ul>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="closeStopBridge()">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#dc2626;color:#fff" onclick="closeStopBridge();act('stop_bridge_silent')">Stop silently (NO OFF)</button>
      <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#2563eb;color:#fff" onclick="closeStopBridge();act('stop_bridge')">Stop + send OFF</button>
    </div>
  </div>
</div>
<script>
function closeStopBridge(){ var m=document.getElementById('stopBridgeModal'); if(m) m.style.display='none'; }
async function requestStopBridge(){
  let s = null;
  try { const r = await fetch('/api/status', {cache:'no-store'}); s = await r.json(); } catch(e) {}
  const mayRun = (!s) || s.heatTestRunning === 'true' || s.liveHeatOn === 'true' || s.heaterIdle !== 'true';
  if (mayRun) {
    const m = document.getElementById('stopBridgeModal'); if(m){ m.style.display='flex'; return; }
  }
  act('stop_bridge');
}
</script>
<script>
function el(id){return document.getElementById(id);}
async function postCmd(cmd){
  try {
    const r = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await r.text();
    try { return JSON.parse(t); } catch(e) { return {ok: r.ok, msg: t || ('HTTP ' + r.status)}; }
  } catch(e) { return {ok:false, msg:'Request failed: ' + e}; }
}
function cleanMsg(msg){
  return String(msg || '').trim().replace(/^(?:\[[A-Za-z0-9 _.-]+\]\s*)+/, '');
}
function showCmdResult(id, j){
  const d = document.getElementById(id);
  if(!d) return;
  d.className = 'result ' + (j.ok ? 'ok' : 'bad');
  d.textContent = (j.ok ? 'PASS: ' : 'FAIL: ') + cleanMsg(j.msg);
}
let issueDismissedKey = '';
let lastIssueKey = '';
let lastBridgeStatus = null;
function requestGoLive(){
  if(lastBridgeStatus && lastBridgeStatus.heatTestRunning === 'true' && lastBridgeStatus.livePending !== 'true'){
    const m = document.getElementById('goLiveModal'); if(m){ m.style.display = 'flex'; return; }
  }
  act('golive');
}
async function goLiveTestStop(){
  const m = document.getElementById('goLiveModal'); if(m) m.style.display = 'none';
  await act('golive');
}
function dismissIssue(){
  issueDismissedKey = lastIssueKey;
  const m = document.getElementById('issueModal');
  if(m) m.style.display = 'none';
}
async function openForceOffConfirm(){
  let live = false;
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    live = (s.liveMode === 'true') || (s.phase === 6);
  }catch(e){}
  const m = document.getElementById(live ? 'forceOffLiveModal' : 'forceOffModal');
  if(m) m.style.display = 'flex';
}
function closeForceOffConfirm(){
  const a = document.getElementById('forceOffModal');
  const b = document.getElementById('forceOffLiveModal');
  if(a) a.style.display = 'none';
  if(b) b.style.display = 'none';
}
async function confirmForceOff(){
  closeForceOffConfirm();
  await act('force_off');
}
async function continueLiveForceOff(){
  closeForceOffConfirm();
  await act('force_off');
}
async function stopLiveForceOff(){
  closeForceOffConfirm();
  await act('force_off_stop');
}
async function act(cmd){
  document.querySelectorAll('button:not([onclick*="test_off"])').forEach(b=>{b.classList.add('sent');b.disabled=true});
  const d = document.getElementById('cmdResult');
  if(d){ d.className='result'; d.textContent='Sending "' + cmd + '"...'; }
  try {
    const j = await postCmd(cmd);
    showCmdResult('cmdResult', j);
  } finally {
    document.querySelectorAll('button.sent').forEach(b=>{b.classList.remove('sent');b.disabled=false});
    refresh();
  }
}
async function refresh(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    lastBridgeStatus = s;
    const p = s.phase;
    const isLive = (p === 6);
    const issues = [];
    if (s.issue250 === 'true') issues.push('250k Firefly bus: ' + (s.issue250Msg || 'problem'));
    if (s.issue500 === 'true') issues.push('500k Heater bus: ' + (s.issue500Msg || 'problem'));
    const issueCard = el('issueCard');
    if (issueCard) {
      issueCard.style.display = issues.length ? 'block' : 'none';
      el('issueList').innerHTML = issues.map(function(x){ return '<div class="result bad" style="margin-top:6px">' + x + '</div>'; }).join('');
    }
    // Key on problem flags only, not the text: text contains changing seconds.
    const issueKey = (s.issue250 === 'true' ? '1' : '0') + '|' + (s.issue500 === 'true' ? '1' : '0');
    lastIssueKey = issueKey;
    if (issues.length) {
      if (issueKey !== issueDismissedKey) {
        el('issueModalList').innerHTML = issues.map(function(x){ return '<div class="result bad" style="margin-top:6px">' + x + '</div>'; }).join('');
        el('issueModal').style.display = 'flex';
      }
    } else {
      issueDismissedKey = '';
      el('issueModal').style.display = 'none';
    }

    const livePending = (s.livePending === 'true') && !isLive;
    el('phaseBadge').textContent = livePending ? 'LIVE PENDING - TEST STOP' : (isLive ? (issues.length ? 'LIVE - WAITING' : 'LIVE BRIDGE') : (p === 0 ? 'PASSIVE' : ('TEST STEP ' + p)));
    el('phaseBadge').className = 'badge ' + (livePending ? 'warn' : (isLive ? (issues.length ? 'warn' : 'live') : 'warn'));

    el('txBadge').textContent = livePending ? 'LIVE PENDING' : (s.liveMode === 'true' ? 'LIVE BRIDGE' : 'IDLE');
    el('txBadge').className = 'badge ' + (livePending ? 'warn' : (s.liveMode === 'true' ? 'live' : 'bad'));

    el('b250Badge').textContent = '250k RX: ' + s.rx250 + ' (last ' + fmtAge(s.age250Ms) + ')';
    el('b250Badge').className = 'badge ' + ageClass(s.age250Ms, 5000);

    el('b500Badge').textContent = '500k heater RX: ' + (s.rx500||0) + ' (last ' + fmtAge(s.age500RxMs) + ')';
    el('b500Badge').className = 'badge ' + ageClass(s.age500RxMs, 5000);

    const topBtn = el('btnGoLiveTop');
    topBtn.style.display = 'inline-block';
    if(livePending){
      topBtn.textContent = 'LIVE PENDING - STOPPING TEST';
      topBtn.className = 'btn-sec';
      topBtn.disabled = true;
      topBtn.onclick = null;
    } else if(isLive){
      topBtn.disabled = false;
      topBtn.textContent = 'STOP LIVE BRIDGE';
      topBtn.className = 'btn-red';
      topBtn.onclick = function(){ requestStopBridge(); };
    } else {
      topBtn.disabled = false;
      topBtn.textContent = 'GO LIVE';
      topBtn.className = 'btn-live';
      topBtn.onclick = function(){ requestGoLive(); };
    }
    el('msgLine').textContent = s.msg;

    const hasHeaterStatus = (s.hasHeaterStatus === 'true');
    el('hPhase').textContent = s.phaseName || ('Phase ' + s.phase);
    el('hPhase').className = 'badge ' + (s.phase === 6 ? (issues.length ? 'warn' : 'live') : (s.phase === 0 ? 'ok' : 'warn'));
    el('hMcp').textContent = s.corePhase || '-';
    el('hMcp').className = 'badge ' + (s.corePhase === 'RUNNING' ? 'ok' : 'warn');
    el('hState').textContent = hasHeaterStatus ? ('0x' + s.stateHex) : 'no status frame yet';
    el('hFault').textContent = hasHeaterStatus ? ('0x' + s.faultHex) : 'no status frame yet';
    el('hStatAge').textContent = fmtAge(s.ageHeaterStatusMs);
    el('hStatAge').className = 'badge ' + ageClass(s.ageHeaterStatusMs, 5000);
    el('hAliveAge').textContent = fmtAge(s.ageHeaterAliveMs);
    el('hAliveAge').className = 'badge ' + ageClass(s.ageHeaterAliveMs, 5000);
    el('hCool').textContent = s.cool === 'true' ? 'YES' : 'NO';
    el('hCool').className = 'badge ' + (s.cool === 'true' ? 'bad' : 'ok');
    el('hCoolSim').textContent = s.coolSim === 'true' ? 'YES' : 'NO';
    el('hSettle').textContent = s.settleRemS;
    el('h500RxTx').textContent = s.rx500 + ' / ' + s.tx500;
    el('hTxFailed').textContent = s.txFailed;
    el('hLast500').textContent = hasAge(s.age500RxMs) ? ('0x' + s.last500 + ' — ' + fmtAge(s.age500RxMs)) : 'never';
    el('hLastTx').textContent = hasAge(s.age500TxMs) ? (s.tx500 + ' sent, last ' + fmtAge(s.age500TxMs)) : 'no TX yet';
    el('hTwai').textContent = s.twaiMiss + ' / ' + s.twaiErr;

    const hasMode = (s.hasThermostat === 'true');
    const hasSet = (s.hasSetpoint === 'true');
    const hasRoom = (s.hasRoom === 'true');
    el('fMode').textContent = hasMode ? (s.ffMode + ' (' + fmtAge(s.ageThermostatMs) + ')') : 'no data yet';
    el('fMode').className = 'badge ' + (hasMode ? (s.ffMode === 'OFF' ? 'bad' : (s.ffMode === 'HEAT' ? 'ok' : 'warn')) : 'bad');
    el('fLastMode').textContent = fmtAge(s.ageThermostatMs);
    if (!hasSet) {
      el('fSpF').textContent = 'no data yet';
    } else if (s.ffSpOor === 'true') {
      el('fSpF').innerHTML = '<span style="color:#f87171;font-weight:bold">Firefly ' + s.ffSpFireflyF + ' °F</span> &rarr; using ' + s.ffSpF + ' °F (' + fmtAge(s.ageSetpointMs) + ')';
    } else {
      el('fSpF').textContent = s.ffSpF + ' °F (' + fmtAge(s.ageSetpointMs) + ')';
    }
    el('fLastSp').textContent = fmtAge(s.ageSetpointMs);
    el('fRoom').textContent = hasRoom ? (s.roomF + ' °F (' + fmtAge(s.ageRoomMs) + ')') : 'no data yet';
    el('fRoom').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : (hasRoom ? 'warn' : 'bad'));
    el('fRoomFresh').textContent = s.roomFresh === 'true' ? 'FRESH' : (hasRoom ? 'STALE' : 'no data yet');
    el('fRoomFresh').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : (hasRoom ? 'warn' : 'bad'));
    el('fLastRoom').textContent = fmtAge(s.ageRoomMs);
    el('fLast250Rx').textContent = hasAge(s.age250Ms) ? ('0x' + s.last250Id + ' — ' + fmtAge(s.age250Ms)) : 'never';
    el('fRx250').textContent = s.rx250 + (hasAge(s.age250Ms) ? ' (frames arriving, last ' + fmtAge(s.age250Ms) + ')' : ' (no frames yet)');
    el('fOvr').textContent = s.rxOverflows;
    el('fErrEv').textContent = s.mcpErrEvents;
    el('fErrEv').title = 'Last MCP2515 EFLG = 0x' + (s.mcpLastEflg||0).toString(16).toUpperCase().padStart(2,'0');

    el('t250').textContent = s.rx250 + ' frames, last frame ' + fmtAge(s.age250Ms) + ', overflows ' + s.rxOverflows;
    el('t500').textContent = (s.rx500||0) + ' RX / ' + (s.tx500||0) + ' TX, last heater frame ' + fmtAge(s.age500RxMs);
    el('tFf').textContent = (hasMode ? (s.ffMode + ' @ ' + s.ffSpF + ' °F, last frame ' + fmtAge(s.ageThermostatMs)) : 'no thermostat frame yet');
    el('tRoom').textContent = (hasRoom ? (s.roomF + ' °F ' + (s.roomFresh === 'true' ? 'FRESH' : 'STALE') + ', last frame ' + fmtAge(s.ageRoomMs)) : 'no ambient frame yet');
    el('tHeat').textContent = 'MCP ' + s.corePhase + ' | Heater state ' + (hasHeaterStatus ? ('0x' + s.stateHex + ' fault 0x' + s.faultHex + ', status frame ' + fmtAge(s.ageHeaterStatusMs)) : 'no status frame yet');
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
function fmtAge(ms){
  const n = Number(ms);
  if(ms === null || ms === undefined || isNaN(n) || n < 0) return 'never';
  if(n < 1000) return 'now';
  const s = Math.floor(n / 1000);
  if(s < 60) return s + ' s ago';
  if(s < 3600) return Math.floor(s / 60) + ' min ago';
  return Math.floor(s / 3600) + ' h ago';
}
function hasAge(ms){
  const n = Number(ms);
  return !(ms === null || ms === undefined || isNaN(n) || n < 0);
}
function ageClass(ms, freshMs){
  if(!hasAge(ms)) return 'bad';
  return Number(ms) <= freshMs ? 'ok' : 'warn';
}
setInterval(refresh, 2000);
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
  .btn-sec{background:#4f46e5;color:#fff}.btn-live{background:#16a34a;color:#fff}.btn-warn{background:#d97706;color:#fff}.btn-red{background:#dc2626;color:#fff}
  button:disabled{opacity:.4;cursor:not-allowed;filter:grayscale(1)}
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
  .warnflag{display:inline-block;margin-left:6px;padding:0 6px;border-radius:50%;background:#92400e;color:#fde68a;font-weight:900;text-decoration:none;font-size:12px}
  .warnflag:hover{background:#b45309}
  .live-toggle{background:#1f2937;border:1px solid #374151;border-radius:8px;padding:12px;margin-bottom:16px;display:flex;gap:8px;flex-wrap:wrap;align-items:center;justify-content:space-between}
  .live-controls{display:flex;gap:8px;flex-wrap:wrap;align-items:center}
  .live-controls button{width:auto;min-width:140px;margin:0;padding:16px 20px;min-height:56px;font-size:16px}
</style>
</head>
<body>

<div class="card">
  <h2 style="margin-top:0">250k Firefly CAN Test</h2>
  <p>RX page showing the status of primary Firefly frames decoded from the 250k MCP2515 bus. The MCP2515 runs in Normal mode with the acceptance filter active. It sends no data frames on the 250k bus, except the one Firefly panel-style heat OFF frame after a LIVE heater failure (Rule 21).</p>
</div>

<div class="nav-row">
  <button class="btn-sec" onclick="location.href='/'">Home</button>
  <button class="btn-sec" onclick="history.back()">Back</button>
</div>

<div id="goLiveModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:80;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:12px;padding:16px;max-width:460px">
    <h3 style="color:#fde68a;margin-top:0">GO LIVE during heat test</h3>
    <p style="color:#f3f4f6;font-size:14px">A heat test is running. To start LIVE, the bridge must stop the heat test first. It sends OFF until the heater is idle, then starts LIVE as pending.</p>
    <div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:12px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('goLiveModal').style.display='none'">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="goLiveTestStop()">Stop heat test, then LIVE pending</button>
    </div>
  </div>
</div>

<div class="live-toggle" id="liveToggle250k">
  <span><strong id="liveLabel250k">IDLE</strong> — Bridge TX</span>
  <div class="live-controls">
    <button id="stopAllTestsBtn" class="btn-warn" onclick="stopAll()">Stop all tests</button>
    <button id="liveBtn250k" class="btn-live" onclick="requestGoLive()">GO LIVE</button>
  </div>
</div>

<div class="card">
  <h3>MCP2515 (250k) Self-Test</h3>
  <p id="mcpTestDesc">Runs init attempts for 15s. After 10 consecutive failures it tries reset, CS toggle, flag clear, and 100k/500k/1M/10M SPI recovery.</p>
  <p id="testButtonsDesc250k" style="font-size:13px;color:#d1d5db;margin:6px 0 12px">Bridge is IDLE. Test buttons are enabled.</p>
  <button id="mcpTestBtn" class="btn-sec" onclick="runMcpTest()">Run MCP Test (15s)</button>
  <button id="mcpLoopbackBtn" class="btn-sec" onclick="runMcpLoopback()">Run MCP Loopback</button>
  <button id="listen250kfBtn" class="btn-sec" onclick="act('listen250kf')">Listen 250k Filtered (Firefly IDs Only)</button>
  <button id="listen250kBtn" class="btn-sec" onclick="act('listen250k')">Listen 250k (MCP2515 - RX Only)</button>
  <div id="cmdResult250k" class="result none">No command sent yet.</div>
  <div id="testResult250k" class="result none">No test run yet.</div>
  <div id="mcpTestResult" class="result none">No test run yet.</div>
  <div id="mcpTestLog" style="margin-top:8px;font-size:12px;opacity:.8"></div>
  <div>Comms: <span id="mcpTestComms">-</span> CANSTAT: <span id="mcpTestCanStat">0x00</span> EFLG: <span id="mcpTestEflg">0x00</span></div>
</div>

<div class="card">
  <h3>Primary Firefly Frame Status (250k MCP2515 Normal RX, software filter active; hardware accept-all)</h3>
  <div class="grid">
    <div class="kv"><b>Thermostat Mode (1FFE2)</b><span id="ffMode250k">no data yet</span></div>
    <div class="kv"><b>Thermostat Frame Seen</b><span id="lastModeMs250k">never</span></div>
    <div class="kv"><b>Setpoint</b><span id="ffSpF250k">no data yet</span></div>
    <div class="kv"><b>Setpoint Frame Seen</b><span id="lastSetpointMs250k">never</span></div>
    <div class="kv"><b>Ambient Temp (1FF9C)</b><span id="roomF250k">no data yet</span></div>
    <div class="kv"><b>Ambient State</b><span id="roomFresh250k">-</span></div>
    <div class="kv"><b>Ambient Frame Seen</b><span id="lastRoomMs250k">never</span></div>
    <div class="kv"><b>Last 250k Frame (any ID)</b><span id="last250RxMs250k">never</span></div>
    <div class="kv"><b>250k Frames Received</b><span id="rx250250k">0</span></div>
    <div class="kv"><b>RX Overflows (250k)</b><span id="ovf250k">0</span></div>
    <div class="kv"><b>MCP Bus Errors (EFLG)</b><span id="errEv250k">0</span><a class="warnflag" href="/mcp-safety" title="What do MCP errors mean? Click for details.">!</a></div>
  </div>
  <p style="font-size:12px;color:#9ca3af">Mode values: OFF=heater off, COOL=cooling active (forces heater OFF), HEAT=heater heating, AUTO/FAN_ONLY/AUX_HEAT=heater OFF</p>
</div>

<div class="card">
  <h3>Recent 250k Firefly Frames (MCP2515 Normal RX, software filter active; hardware accept-all)</h3>
  <pre id="recent250250k">Waiting for frames...</pre>
</div>

<div id="runningTestModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:85;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:12px;padding:16px;max-width:460px;width:100%">
    <h3 style="color:#fde68a;margin-top:0">Test in progress</h3>
    <p id="runningTestText" style="color:#f3f4f6;font-size:14px"></p>
    <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#2563eb;color:#fff" onclick="ackRunningTest()">OK, I understand</button>
  </div>
</div>
<script>
let runningTestAckedSig = '';
let runningTestCurSig = '';
function showRunningTestModal(s){
  const parts = [];
  if(s.liveMode === 'true') parts.push('The bridge is LIVE. Tests are disabled until STOP LIVE.');
  if(s.heatTestRunning === 'true') parts.push('A heat test is running.');
  if(s.mcpTestActive === 'true') parts.push('The MCP2515 self-test is running.');
  if(s.mcpListening === 'true') parts.push('A 250k listen test is running.');
  if(s.listen500 === 'true') parts.push('A 500k listen-only test is running (no TX). Stop all tests to end it.');
  if(s.stopping === 'true') parts.push('A stop (OFF) sequence is in progress. Wait for the heater to report idle.');
  const sig = parts.join('|');
  const m = document.getElementById('runningTestModal');
  if(!m) return;
  if(!sig){ runningTestAckedSig = ''; runningTestCurSig = ''; m.style.display = 'none'; return; }
  runningTestCurSig = sig;
  if(sig === runningTestAckedSig) return;
  document.getElementById('runningTestText').textContent = parts.join(' ') + ' Wait for it to finish, or use Stop all tests.';
  m.style.display = 'flex';
}
function ackRunningTest(){
  runningTestAckedSig = runningTestCurSig;
  const m = document.getElementById('runningTestModal'); if(m) m.style.display = 'none';
}
</script>

<div id="stopBridgeModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.8);z-index:90;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:520px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">Stop bridge - heater may be running</h2>
    <p style="color:#f3f4f6;font-size:14px">The bridge cannot confirm the heater is idle. Choose how to stop.</p>
    <ul style="color:#d1d5db;font-size:13px;margin:6px 0 10px 18px">
      <li><b>Stop + send OFF</b> (recommended): send OFF + heartbeat until the heater reports idle, or 7 minutes pass.</li>
      <li><b>Stop silently</b>: stop all bridge TX at once. No OFF is sent. The heater may keep running.</li>
      <li><b>Cancel</b>: keep the bridge running. No frame is sent.</li>
    </ul>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="closeStopBridge()">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#dc2626;color:#fff" onclick="closeStopBridge();act('stop_bridge_silent')">Stop silently (NO OFF)</button>
      <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#2563eb;color:#fff" onclick="closeStopBridge();act('stop_bridge')">Stop + send OFF</button>
    </div>
  </div>
</div>
<script>
function closeStopBridge(){ var m=document.getElementById('stopBridgeModal'); if(m) m.style.display='none'; }
async function requestStopBridge(){
  let s = null;
  try { const r = await fetch('/api/status', {cache:'no-store'}); s = await r.json(); } catch(e) {}
  const mayRun = (!s) || s.heatTestRunning === 'true' || s.liveHeatOn === 'true' || s.heaterIdle !== 'true';
  if (mayRun) {
    const m = document.getElementById('stopBridgeModal'); if(m){ m.style.display='flex'; return; }
  }
  act('stop_bridge');
}
</script>
<script>
async function postCmd(cmd){
  try {
    const r = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await r.text();
    try { return JSON.parse(t); } catch(e) { return {ok: r.ok, msg: t || ('HTTP ' + r.status)}; }
  } catch(e) { return {ok:false, msg:'Request failed: ' + e}; }
}
function cleanMsg(msg){
  return String(msg || '').trim().replace(/^(?:\[[A-Za-z0-9 _.-]+\]\s*)+/, '');
}
function showCmdResult(id, j){
  const d = document.getElementById(id);
  if(!d) return;
  d.className = 'result ' + (j.ok ? 'ok' : 'bad');
  d.textContent = (j.ok ? 'PASS: ' : 'FAIL: ') + cleanMsg(j.msg);
}
async function act(cmd){
  document.querySelectorAll('button:not([onclick*="test_off"])').forEach(b=>{b.classList.add('sent');b.disabled=true});
  const d = document.getElementById('cmdResult250k');
  if(d){ d.className='result none'; d.textContent='Sending "' + cmd + '"...'; }
  try {
    const j = await postCmd(cmd);
    showCmdResult('cmdResult250k', j);
    if(cmd === 'golive' && j.ok){ location.href = '/bridge'; return; }
  } finally {
    document.querySelectorAll('button.sent').forEach(b=>{b.classList.remove('sent');b.disabled=false});
    refresh();
  }
}
function el(id){return document.getElementById(id);}
let lastStatus = null;
function stopAll(){
  act('stop_all');
}
function requestGoLive(){
  if(lastStatus && lastStatus.heatTestRunning === 'true' && lastStatus.livePending !== 'true'){
    const m = document.getElementById('goLiveModal'); if(m){ m.style.display = 'flex'; return; }
  }
  act('golive');
}
async function goLiveTestStop(){
  const m = document.getElementById('goLiveModal'); if(m) m.style.display = 'none';
  await act('golive');
}
function fmtAge(ms){
  const n = Number(ms);
  if(ms === null || ms === undefined || isNaN(n) || n < 0) return 'never';
  if(n < 1000) return 'now';
  const s = Math.floor(n / 1000);
  if(s < 60) return s + ' s ago';
  if(s < 3600) return Math.floor(s / 60) + ' min ago';
  return Math.floor(s / 3600) + ' h ago';
}
function hasAge(ms){
  const n = Number(ms);
  return !(ms === null || ms === undefined || isNaN(n) || n < 0);
}
async function runMcpTest(){
  const btn = document.getElementById('mcpTestBtn');
  const res = document.getElementById('mcpTestResult');
  btn.disabled = true;
  res.className = 'result none';
  res.textContent = 'Running MCP2515 test for 15s...';
  const log0 = document.getElementById('mcpTestLog'); if(log0) log0.textContent = '';
  const j0 = await postCmd('mcp_test');
  if(!j0.ok){
    res.className = 'result bad';
    res.textContent = 'FAIL — ' + (cleanMsg(j0.msg) || 'MCP test was not started.');
    btn.disabled = false;
    return;
  }
  refresh();
  const poll = setInterval(async () => {
    try{
      const r = await fetch('/api/status', {cache:'no-store'});
      const s = await r.json();
      const c = document.getElementById('mcpTestComms'); if(c) c.textContent = s.mcpTestComms || '-';
      const cs = document.getElementById('mcpTestCanStat'); if(cs) cs.textContent = '0x' + (s.mcpTestCanStat||0).toString(16).toUpperCase().padStart(2,'0');
      const ef = document.getElementById('mcpTestEflg'); if(ef) ef.textContent = '0x' + (s.mcpTestEflg||0).toString(16).toUpperCase().padStart(2,'0');
      updateTestButtons(s);
      if(s.mcpTestActive === true || s.mcpTestActive === 'true'){
        res.className = 'result warn';
        res.textContent = 'Testing... attempt ' + s.mcpTestAttempts + ', fail streak ' + s.mcpTestFailStreak + ', recovery ' + s.mcpTestRecovery;
        const log = document.getElementById('mcpTestLog'); if(log) log.textContent = s.mcpTestMsg || '';
      } else {
        clearInterval(poll);
        btn.disabled = false;
        const stopped = (s.mcpTestMsg || '').indexOf('Stopped') === 0;
        const ok = (s.mcpTestOk === true || s.mcpTestOk === 'true');
        res.className = 'result ' + (stopped ? 'warn' : (ok ? 'ok' : 'bad'));
        res.textContent = (stopped ? 'STOPPED' : (ok ? 'PASS' : 'FAIL')) + ' — ' + (s.mcpTestMsg || '');
        const log = document.getElementById('mcpTestLog'); if(log) log.textContent = s.mcpTestMsg || '';
        refresh();
      }
    } catch(e){}
  }, 500);
}
  async function runMcpLoopback(){
    const res = document.getElementById('mcpTestResult');
    const btn = document.getElementById('mcpLoopbackBtn');
    btn.disabled = true;
    res.className = 'result none';
    res.textContent = 'Running loopback...';
    const j = await postCmd('mcp_loopback');
    let txt = cleanMsg(j.msg).replace(/^(PASS|FAIL)\s*[: ]?\s*/, '');
    res.className = 'result ' + (j.ok ? 'ok' : 'bad');
    res.textContent = (j.ok ? 'LOOPBACK PASS' : 'LOOPBACK FAIL') + (txt ? ' — ' + txt : '');
    refresh();
    btn.disabled = false;
  }
  function updateTestButtons(s){
    const live = (s.liveMode === 'true');
    const testActive = (s.mcpTestActive === 'true');
    const listening = (s.mcpListening === 'true');
    const heat = (s.heatTestRunning === 'true');
    const stopping = (s.stopping === 'true');
    const listen500 = (s.listen500 === 'true');
    const running = testActive || listening || heat || stopping || listen500;
    ['mcpTestBtn','mcpLoopbackBtn','listen250kfBtn','listen250kBtn'].forEach(function(id){
      const b = el(id);
      if(!b) return;
      if(b.classList.contains('sent')) return;
      if(live){
        b.disabled = true;
        b.title = 'Bridge is LIVE. Press STOP LIVE first.';
        return;
      }
      b.disabled = running;
      b.title = running ? 'A test is in progress. Only Stop all tests is available until it completes.' : '';
    });
    const stopBtn = el('stopAllTestsBtn');
    if(stopBtn && !stopBtn.classList.contains('sent')){
      stopBtn.disabled = live;
      stopBtn.title = live ? 'Bridge is LIVE. Press STOP LIVE first.' : (running ? 'Stop the running test' : 'Stop all tests');
    }
    const desc = el('testButtonsDesc250k');
    if(desc) desc.textContent = live ? 'Bridge is LIVE. Test buttons are disabled until STOP LIVE.' : (running ? 'A test is in progress. Only Stop all tests is available until it completes.' : 'Bridge is IDLE. Test buttons are enabled.');
  }
  async function refresh(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    const liveMode = s.liveMode === 'true';
    lastStatus = s;
    updateTestButtons(s);
    showRunningTestModal(s);

    const liveBtn = el('liveBtn250k');
    const liveLabel = el('liveLabel250k');
    if(liveMode){
      liveLabel.textContent = 'LIVE BRIDGE';
      liveLabel.className = 'badge live';
      liveBtn.textContent = 'STOP LIVE BRIDGE';
      liveBtn.className = 'btn-red';
      liveBtn.onclick = function(){ requestStopBridge(); };
    } else {
      liveLabel.textContent = 'IDLE';
      liveLabel.className = 'badge bad';
      liveBtn.textContent = 'GO LIVE';
      liveBtn.className = 'btn-live';
      liveBtn.onclick = function(){ requestGoLive(); };
    }

    const hasMode = (s.hasThermostat === 'true');
    const hasSet = (s.hasSetpoint === 'true');
    const hasRoom = (s.hasRoom === 'true');
    el('ffMode250k').textContent = hasMode ? (s.ffMode + ' (' + fmtAge(s.ageThermostatMs) + ')') : 'no data yet';
    el('ffMode250k').className = 'badge ' + (hasMode ? (s.ffMode === 'OFF' ? 'bad' : (s.ffMode === 'HEAT' ? 'ok' : 'warn')) : 'bad');
    el('lastModeMs250k').textContent = fmtAge(s.ageThermostatMs);
    if (!hasSet) {
      el('ffSpF250k').textContent = 'no data yet';
    } else if (s.ffSpOor === 'true') {
      el('ffSpF250k').innerHTML = '<span style="color:#f87171;font-weight:bold">Firefly ' + s.ffSpFireflyF + ' °F</span> &rarr; using ' + s.ffSpF + ' °F (' + fmtAge(s.ageSetpointMs) + ')';
    } else {
      el('ffSpF250k').textContent = s.ffSpF + ' °F (' + fmtAge(s.ageSetpointMs) + ')';
    }
    el('lastSetpointMs250k').textContent = fmtAge(s.ageSetpointMs);
    el('roomF250k').textContent = hasRoom ? (s.roomF + ' °F (' + fmtAge(s.ageRoomMs) + ')') : 'no data yet';
    el('roomF250k').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : (hasRoom ? 'warn' : 'bad'));
    el('roomFresh250k').textContent = s.roomFresh === 'true' ? 'FRESH' : (hasRoom ? 'STALE' : 'no data yet');
    el('roomFresh250k').className = 'badge ' + (s.roomFresh === 'true' ? 'ok' : (hasRoom ? 'warn' : 'bad'));
    el('lastRoomMs250k').textContent = fmtAge(s.ageRoomMs);
    el('last250RxMs250k').textContent = hasAge(s.age250Ms) ? ('0x' + s.last250Id + ' — ' + fmtAge(s.age250Ms)) : 'never';
    el('rx250250k').textContent = s.rx250 + (hasAge(s.age250Ms) ? ' (frames arriving, last ' + fmtAge(s.age250Ms) + ')' : ' (no frames yet)');
    el('ovf250k').textContent = s.rxOverflows;
    el('errEv250k').textContent = s.mcpErrEvents;
    el('errEv250k').title = 'Last MCP2515 EFLG = 0x' + (s.mcpLastEflg||0).toString(16).toUpperCase().padStart(2,'0');
    el('mcpTestComms').textContent = s.mcpTestComms || '-';
    el('mcpTestCanStat').textContent = '0x' + (s.mcpTestCanStat||0).toString(16).toUpperCase().padStart(2,'0');
    el('mcpTestEflg').textContent = '0x' + (s.mcpTestEflg||0).toString(16).toUpperCase().padStart(2,'0');

    const tr = el('testResult250k');
    if(tr){
      if(hasAge(s.ageTestMs)){
        const ok = s.lastTestOk === 'true';
        const names = {'mcp_test':'MCP2515 self-test (15 s)','mcp_loopback':'MCP2515 loopback','listen250k':'250k listen (all IDs)','listen250kf':'250k listen (Firefly IDs only)','stop_all':'Stop all','stop_all_and_off':'Stop all + OFF probe'};
        const nm = names[s.lastTestCmd] || s.lastTestCmd;
        const detail = cleanMsg(s.lastTestMsg || '').replace(/^(PASS|FAIL)\s*[:—-]?\s*/, '');
        tr.className = 'result ' + (ok ? 'ok' : 'bad');
        tr.textContent = nm + ' — ' + (ok ? 'PASS: ' : 'FAIL: ') + (detail || (ok ? 'command accepted.' : 'command was blocked or failed.'));
      } else {
        tr.className = 'result none';
        tr.textContent = 'No test run yet.';
      }
    }

    el('recent250250k').textContent = s.frames && s.frames.length ? s.frames.join('\n') : 'No 250k frames yet...';
  } catch(e){}
}
setInterval(refresh, 2000);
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
  button:disabled{opacity:.4;cursor:not-allowed;filter:grayscale(1)}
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
  .live-toggle{background:#1f2937;border:1px solid #374151;border-radius:8px;padding:12px;margin-bottom:16px;display:flex;gap:8px;flex-wrap:wrap;align-items:center;justify-content:space-between}
  .live-controls{display:flex;gap:8px;flex-wrap:wrap;align-items:center}
  .live-controls button{width:auto;min-width:140px;margin:0;padding:16px 20px;min-height:56px;font-size:16px}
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

<div id="goLiveModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:80;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:12px;padding:16px;max-width:460px">
    <h3 style="color:#fde68a;margin-top:0">GO LIVE during heat test</h3>
    <p style="color:#f3f4f6;font-size:14px">A heat test is running. To start LIVE, the bridge must stop the heat test first. It sends OFF until the heater is idle, then starts LIVE as pending.</p>
    <div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:12px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('goLiveModal').style.display='none'">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="goLiveTestStop()">Stop heat test, then LIVE pending</button>
    </div>
  </div>
</div>

<div class="live-toggle" id="liveToggle500k">
  <span><strong id="liveLabel500k">IDLE</strong> — Bridge TX</span>
  <div class="live-controls">
    <button id="stopAllTestsBtn" class="btn-warn" onclick="stopAll()">Stop all tests</button>
    <button id="liveBtn500k" class="btn-live" onclick="requestGoLive()">GO LIVE</button>
  </div>
</div>

<div id="testWarnModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:70;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:420px">
    <h3 style="color:#fecaca;margin-top:0">Test stopped - warning</h3>
    <p id="testWarnText" style="color:#f3f4f6;font-size:14px"></p>
    <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('testWarnModal').style.display='none'">OK</button>
  </div>
</div>
<div id="noAckModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.65);z-index:60;align-items:center;justify-content:center">
  <div style="background:#1f2937;border:1px solid #374151;border-radius:10px;padding:16px;max-width:380px">
    <h3 style="color:#fecaca;margin-top:0">No frame ACK</h3>
    <p style="color:#f3f4f6;font-size:14px">The frame was sent, but no device on the 500k heater bus acknowledged it (no ACK). The test continues. Check heater power and the 500k CAN wiring.</p>
    <div style="display:flex;gap:8px;margin-top:12px">
      <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('noAckModal').style.display='none'">OK</button>
    </div>
  </div>
</div>

<div id="tempOorModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.65);z-index:65;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:10px;padding:16px;max-width:380px">
    <h3 style="color:#fde68a;margin-top:0">Temperature adjusted</h3>
    <p id="tempOorText" style="color:#f3f4f6;font-size:14px"></p>
    <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="document.getElementById('tempOorModal').style.display='none'">OK</button>
  </div>
</div>

<div class="card">
  <h3>Last Test Result</h3>
  <div id="testResult500k" class="result none">No test run yet.</div>
  <div id="cmdResult500k" class="result none">No command sent yet.</div>
</div>

<div class="card">
  <h3>500k Heater Bus Status</h3>
  <div class="grid">
    <div class="kv"><b>Heater Frames RX</b><span id="h500Rx">0</span></div>
    <div class="kv"><b>Last 500k Heater Frame</b><span id="h500LastRx">never</span></div>
    <div class="kv"><b>Heater Status Frame Seen (0x2C4)</b><span id="h500Stat">never</span></div>
    <div class="kv"><b>Heater Heartbeat Seen (0x625)</b><span id="h500Alive">never</span></div>
    <div class="kv"><b>Heater State / Fault</b><span id="h500State">no status frame yet</span></div>
    <div class="kv"><b>Frames Sent (TX)</b><span id="h500Tx">0</span></div>
    <div class="kv"><b>Last TX Frame</b><span id="h500LastTx">no TX yet</span></div>
    <div class="kv"><b>Failed TX</b><span id="h500Fail">0</span></div>
    <div class="kv"><b>TWAI Missed / Bus Errors</b><span id="h500Twai">0 / 0</span></div>
    <div class="kv"><b>No ACK Events</b><span id="h500NoAck">0</span></div>
  </div>
</div>

<div class="card">
  <h3>Test Buttons (500k CAN)</h3>
  <p id="testButtonsDesc500k" style="font-size:13px;color:#d1d5db;margin:6px 0 12px">Bridge is IDLE. Test buttons are enabled.</p>
  <div id="testControls500k" style="display:flex;flex-wrap:wrap;gap:12px">
  <button class="btn-sec" onclick="act('listen500')">Listen 500k only (no TX, Stop all to end)</button>
  <div style="display:flex;gap:8px;align-items:center;flex-wrap:wrap">
    <span style="font-size:13px;color:#d1d5db">Setpoint °F</span>
    <button type="button" class="btn-sec" style="width:auto;min-width:36px;padding:8px 10px;margin:0" onclick="stepTemp('heatSetpointF',-1)" title="Decrease setpoint">▼</button>
    <input type="number" id="heatSetpointF" min="41" max="100" value="80" style="width:70px" title="OEM controller heater range 41-100 F">
    <button type="button" class="btn-sec" style="width:auto;min-width:36px;padding:8px 10px;margin:0" onclick="stepTemp('heatSetpointF',1)" title="Increase setpoint">▲</button>
    <span style="font-size:13px;color:#d1d5db">Fake ambient °F</span>
    <button type="button" class="btn-sec" style="width:auto;min-width:36px;padding:8px 10px;margin:0" onclick="stepTemp('heatAmbientF',-1)" title="Decrease fake ambient">▼</button>
    <input type="number" id="heatAmbientF" min="41" max="100" value="65" style="width:70px" title="Fake ambient temp for the heat test (OEM controller range 41-100 F)">
    <button type="button" class="btn-sec" style="width:auto;min-width:36px;padding:8px 10px;margin:0" onclick="stepTemp('heatAmbientF',1)" title="Increase fake ambient">▲</button>
    <button class="btn-red" onclick="act('test_heat ' + el('heatSetpointF').value + ' ' + el('heatAmbientF').value)">Test Live HEAT (500k TWAI) @ <span id="heatSpVal">80</span>°F</button>
    <button class="btn-red" onclick="act('oem_heat ' + el('heatSetpointF').value + ' ' + el('heatAmbientF').value)">OEM start heat</button>
    <button class="btn-red" onclick="act('oem_heat_ff ' + el('heatSetpointF').value)" title="Uses Firefly 250k ambient; ignores fake ambient. Fails to start if no Firefly ambient is available.">OEM heat with FF ambient</button>
    <button class="btn-red" onclick="act('oem_heat_ds ' + el('heatSetpointF').value)" title="Uses the DS18B20 sensor on D27 as ambient and the Setpoint box. Fails to start if the sensor has no fresh reading.">OEM heat with DS18B20 ambient</button>
  </div>
  <button id="heatOffBtn500k" class="btn-pri" onclick="act('send_off')">Heat OFF (send OFF frame, 500k TWAI)</button>
  <button class="btn-sec" onclick="act('wake500')">Send heartbeat wakeup</button>
  <button class="btn-sec" onclick="act('burst500')">Send wake burst (87 ms 0x60D burst)</button>
  <button class="btn-sec" onclick="act('temp-only-bridge')">Temp-Only Bridge (250k ambient -> 500k, TX)</button>
  </div>
</div>

<div class="card">
  <h3>Sent Test / Control Frames (500k TWAI)</h3>
  <pre id="txFrames500k">No frames sent yet...</pre>
</div>

<div id="runningTestModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.75);z-index:85;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f59e0b;border-radius:12px;padding:16px;max-width:460px;width:100%">
    <h3 style="color:#fde68a;margin-top:0">Test in progress</h3>
    <p id="runningTestText" style="color:#f3f4f6;font-size:14px"></p>
    <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#2563eb;color:#fff" onclick="ackRunningTest()">OK, I understand</button>
  </div>
</div>
<script>
let runningTestAckedSig = '';
let runningTestCurSig = '';
function showRunningTestModal(s){
  const parts = [];
  if(s.liveMode === 'true') parts.push('The bridge is LIVE. Tests are disabled until STOP LIVE.');
  if(s.heatTestRunning === 'true') parts.push('A heat test is running.');
  if(s.mcpTestActive === 'true') parts.push('The MCP2515 self-test is running.');
  if(s.mcpListening === 'true') parts.push('A 250k listen test is running.');
  if(s.listen500 === 'true') parts.push('A 500k listen-only test is running (no TX). Stop all tests to end it.');
  if(s.stopping === 'true') parts.push('A stop (OFF) sequence is in progress. Wait for the heater to report idle.');
  const sig = parts.join('|');
  const m = document.getElementById('runningTestModal');
  if(!m) return;
  if(!sig){ runningTestAckedSig = ''; runningTestCurSig = ''; m.style.display = 'none'; return; }
  runningTestCurSig = sig;
  if(sig === runningTestAckedSig) return;
  document.getElementById('runningTestText').textContent = parts.join(' ') + ' Wait for it to finish, or use Stop all tests.';
  m.style.display = 'flex';
}
function ackRunningTest(){
  runningTestAckedSig = runningTestCurSig;
  const m = document.getElementById('runningTestModal'); if(m) m.style.display = 'none';
}
</script>

<div id="stopBridgeModal" style="display:none;position:fixed;inset:0;background:rgba(0,0,0,.8);z-index:90;align-items:center;justify-content:center;padding:12px">
  <div style="background:#1f2937;border:1px solid #f87171;border-radius:12px;padding:16px;max-width:520px;width:100%">
    <h2 style="color:#fecaca;margin-top:0">Stop bridge - heater may be running</h2>
    <p style="color:#f3f4f6;font-size:14px">The bridge cannot confirm the heater is idle. Choose how to stop.</p>
    <ul style="color:#d1d5db;font-size:13px;margin:6px 0 10px 18px">
      <li><b>Stop + send OFF</b> (recommended): send OFF + heartbeat until the heater reports idle, or 7 minutes pass.</li>
      <li><b>Stop silently</b>: stop all bridge TX at once. No OFF is sent. The heater may keep running.</li>
      <li><b>Cancel</b>: keep the bridge running. No frame is sent.</li>
    </ul>
    <div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:10px">
      <button class="btn-sec" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0" onclick="closeStopBridge()">Cancel</button>
      <button class="btn-red" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#dc2626;color:#fff" onclick="closeStopBridge();act('stop_bridge_silent')">Stop silently (NO OFF)</button>
      <button class="btn-pri" style="width:auto;min-width:80px;padding:12px 16px;min-height:44px;margin:0;background:#2563eb;color:#fff" onclick="closeStopBridge();act('stop_bridge')">Stop + send OFF</button>
    </div>
  </div>
</div>
<script>
function closeStopBridge(){ var m=document.getElementById('stopBridgeModal'); if(m) m.style.display='none'; }
async function requestStopBridge(){
  let s = null;
  try { const r = await fetch('/api/status', {cache:'no-store'}); s = await r.json(); } catch(e) {}
  const mayRun = (!s) || s.heatTestRunning === 'true' || s.liveHeatOn === 'true' || s.heaterIdle !== 'true';
  if (mayRun) {
    const m = document.getElementById('stopBridgeModal'); if(m){ m.style.display='flex'; return; }
  }
  act('stop_bridge');
}
</script>
<script>
async function postCmd(cmd){
  try {
    const r = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await r.text();
    try { return JSON.parse(t); } catch(e) { return {ok: r.ok, msg: t || ('HTTP ' + r.status)}; }
  } catch(e) { return {ok:false, msg:'Request failed: ' + e}; }
}
function cleanMsg(msg){
  return String(msg || '').trim().replace(/^(?:\[[A-Za-z0-9 _.-]+\]\s*)+/, '');
}
function showCmdResult(id, j){
  const d = document.getElementById(id);
  if(!d) return;
  d.className = 'result ' + (j.ok ? 'ok' : 'bad');
  d.textContent = (j.ok ? 'PASS: ' : 'FAIL: ') + cleanMsg(j.msg);
}
async function act(cmd){
  document.querySelectorAll('button:not([onclick*="test_off"])').forEach(b=>{b.classList.add('sent');b.disabled=true});
  const d = document.getElementById('cmdResult500k');
  if(d){ d.className='result none'; d.textContent='Sending "' + cmd + '"...'; }
  try {
    const j = await postCmd(cmd);
    showCmdResult('cmdResult500k', j);
    if(cmd === 'golive' && j.ok){ location.href = '/bridge'; return; }
  } finally {
    document.querySelectorAll('button.sent').forEach(b=>{b.classList.remove('sent');b.disabled=false});
    refresh();
  }
}
function el(id){return document.getElementById(id);}
function fmtAge(ms){
  const n = Number(ms);
  if(ms === null || ms === undefined || isNaN(n) || n < 0) return 'never';
  if(n < 1000) return 'now';
  const s = Math.floor(n / 1000);
  if(s < 60) return s + ' s ago';
  if(s < 3600) return Math.floor(s / 60) + ' min ago';
  return Math.floor(s / 3600) + ' h ago';
}
function hasAge(ms){
  const n = Number(ms);
  return !(ms === null || ms === undefined || isNaN(n) || n < 0);
}
let lastStatus = null;
let lastNoAckSeq = null;
let lastTestWarnSeq = null;
function stopAll(){
  act('stop_all');
}
function requestGoLive(){
  if(lastStatus && lastStatus.heatTestRunning === 'true' && lastStatus.livePending !== 'true'){
    const m = document.getElementById('goLiveModal'); if(m){ m.style.display = 'flex'; return; }
  }
  act('golive');
}
async function goLiveTestStop(){
  const m = document.getElementById('goLiveModal'); if(m) m.style.display = 'none';
  await act('golive');
}
el('heatSetpointF').addEventListener('input', function(){
  el('heatSpVal').textContent = this.value;
});
function stepTemp(id, delta){
  const inp = el(id);
  if(!inp) return;
  const min = parseInt(inp.min, 10);
  const max = parseInt(inp.max, 10);
  let v = parseInt(inp.value, 10);
  if(isNaN(v)) v = isNaN(min) ? 0 : min;
  v += delta;
  if(!isNaN(min) && v < min) v = min;
  if(!isNaN(max) && v > max) v = max;
  inp.value = v;
  inp.dispatchEvent(new Event('input', {bubbles:true}));
}
function checkTempInput(inp, label){
  if(!inp || inp.value === '') return;
  const min = parseInt(inp.min, 10);
  const max = parseInt(inp.max, 10);
  const v = Number(inp.value);
  if(!isFinite(v) || isNaN(min) || isNaN(max)) return;
  let out = v;
  if(out < min) out = min;
  else if(out > max) out = max;
  if(out !== v){
    inp.value = out;
    inp.dispatchEvent(new Event('input', {bubbles:true}));
    const t = document.getElementById('tempOorText');
    if(t) t.textContent = label + ' ' + v + ' °F is outside the ' + min + '-' + max + ' °F range. Reset to ' + out + ' °F.';
    const m = document.getElementById('tempOorModal');
    if(m) m.style.display = 'flex';
  }
}
el('heatSetpointF').addEventListener('change', function(){ checkTempInput(this, 'Setpoint'); });
el('heatAmbientF').addEventListener('change', function(){ checkTempInput(this, 'Fake ambient'); });
async function refresh(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    const liveMode = s.liveMode === 'true';
    lastStatus = s;
    showRunningTestModal(s);
    if(lastNoAckSeq === null) lastNoAckSeq = s.noAckSeq;
    else if(s.noAckSeq !== lastNoAckSeq){
      lastNoAckSeq = s.noAckSeq;
      const na = document.getElementById('noAckModal'); if(na) na.style.display = 'flex';
    }
    if(lastTestWarnSeq === null) lastTestWarnSeq = s.testWarnSeq;
    else if(s.testWarnSeq !== lastTestWarnSeq){
      lastTestWarnSeq = s.testWarnSeq;
      if(s.testWarn){
        el('testWarnText').textContent = s.testWarn;
        el('testWarnModal').style.display = 'flex';
      }
    }

    const liveBtn = el('liveBtn500k');
    const liveLabel = el('liveLabel500k');
    if(liveMode){
      liveLabel.textContent = 'LIVE BRIDGE';
      liveLabel.className = 'badge live';
      liveBtn.textContent = 'STOP LIVE BRIDGE';
      liveBtn.className = 'btn-red';
      liveBtn.onclick = function(){ requestStopBridge(); };
    } else {
      liveLabel.textContent = 'IDLE';
      liveLabel.className = 'badge bad';
      liveBtn.textContent = 'GO LIVE';
      liveBtn.className = 'btn-live';
      liveBtn.onclick = function(){ requestGoLive(); };
    }

    const hasStat = (s.hasHeaterStatus === 'true');
    el('h500Rx').textContent = (s.rx500||0) + (hasAge(s.age500RxMs) ? ' (last ' + fmtAge(s.age500RxMs) + ')' : ' (none yet)');
    el('h500LastRx').textContent = hasAge(s.age500RxMs) ? ('0x' + s.last500 + ' — ' + fmtAge(s.age500RxMs)) : 'never';
    el('h500Stat').textContent = fmtAge(s.ageHeaterStatusMs);
    el('h500Alive').textContent = fmtAge(s.ageHeaterAliveMs);
    el('h500State').textContent = hasStat ? ('0x' + s.stateHex + ' / 0x' + s.faultHex + ' (' + fmtAge(s.ageHeaterStatusMs) + ')') : 'no status frame yet';
    el('h500Tx').textContent = (s.tx500||0) + (hasAge(s.age500TxMs) ? ' (last ' + fmtAge(s.age500TxMs) + ')' : '');
    el('h500LastTx').textContent = hasAge(s.age500TxMs) ? fmtAge(s.age500TxMs) : 'no TX yet';
    el('h500Fail').textContent = s.txFailed;
    el('h500Twai').textContent = s.twaiMiss + ' / ' + s.twaiErr;
    el('h500NoAck').textContent = s.noAckSeq;

    const resDiv = el('testResult500k');
    if(s.listen500 === 'true'){
      resDiv.className = 'result';
      resDiv.textContent = 'Listen 500k test running: listening until Stop all tests, no TX...';
    } else if(hasAge(s.ageTestMs)){
      const ok = s.lastTestOk === 'true';
              const names = {'test_off':'Test OFF','test_heat':'Test HEAT','oem_heat':'OEM start heat','oem_heat_ff':'OEM heat with FF ambient','oem_heat_ds':'OEM heat with DS18B20 ambient','wake500':'Bus wakeup frame','hb500':'Heartbeat frame (0x60D)','burst500':'Wake burst (87 ms 0x60D)','listen500':'500k listen-only test (no TX)','temp-only-bridge':'Temp-only bridge','send_off':'Heat OFF','stop_all':'Stop all','stop_all_and_off':'Stop all + stop frame'};
      const nm = names[s.lastTestCmd] || s.lastTestCmd;
      const detail = cleanMsg(s.lastTestMsg || '').replace(/^(PASS|FAIL)\s*[:—-]?\s*/, '');
      const suffix = detail ? (' — ' + (ok ? 'PASS: ' : 'FAIL: ') + detail) : (ok ? ' — PASS: done.' : ' — FAIL: command was blocked or not accepted.');
      resDiv.className = 'result ' + (ok ? 'ok' : 'bad');
      resDiv.textContent = nm + suffix;
    } else {
      resDiv.className = 'result none';
      resDiv.textContent = 'No test run yet.';
    }

    const heatRunning = s.heatTestRunning === 'true';
    const stopping = s.stopping === 'true';
    const listening500 = s.listen500 === 'true';
    const testRunning = (s.mcpTestActive === 'true') || (s.mcpListening === 'true') || listening500 || heatRunning || stopping;
    el('testButtonsDesc500k').textContent = liveMode
      ? 'LIVE BRIDGE is active. Test buttons are disabled until STOP LIVE.'
      : (stopping ? 'Stop (OFF) sequence in progress. Wait for the heater to report IDLE.' : (testRunning ? (heatRunning ? 'Live HEAT is running. Only Stop all tests and Heat OFF are available.' : (listening500 ? '500k listen-only test is running (no TX). Only Stop all tests is available.' : 'A test is in progress. Only Stop all tests is available until it completes.')) : 'Bridge is IDLE. Test buttons are enabled.'));

    const stopBtn = el('stopAllTestsBtn');
    if(stopBtn){
      stopBtn.disabled = liveMode;
      stopBtn.title = liveMode ? 'Bridge is LIVE. Press STOP LIVE first.' : (testRunning ? 'Stop the running test' : 'Stop all tests');
    }
    const btns = document.querySelectorAll('#testControls500k button');
    btns.forEach(b => {
      if(liveMode){
        b.disabled = true;
        b.title = 'Bridge is LIVE. Press STOP LIVE first.';
      } else if(b.id === 'heatOffBtn500k' && heatRunning){
        b.disabled = false;
        b.title = 'Send the 500k OFF stop frame';
      } else {
        b.disabled = testRunning;
        b.title = testRunning ? 'A test is in progress. Wait until it completes or use Stop all tests.' : '';
      }
    });

    el('txFrames500k').textContent = s.txFrames && s.txFrames.length ? s.txFrames.join('\n') : 'No frames sent yet...';
  } catch(e){}
}
setInterval(refresh, 2000);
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
.btn-green{background:#16a34a;color:#fff}
.btn-yellow{background:#eab308;color:#111827}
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
    <label>AP Password</label>
    <input id="pass" name="pass" type="password" maxlength="63" autocomplete="new-password" placeholder="Leave empty to keep current">
    <p>8 to 63 printable ASCII characters. Saved in ESP32 flash (NVS). Leave empty to keep the current password. The password is never shown here or returned by an API.</p>
    <label>Notify LED flash rate (seconds per blink)</label>
    <input id="notifyRate" name="notifyRate" type="number" min="0.1" max="5" step="0.1" value="0.5" required>
    <p>Default 0.5 s. Range 0.1 to 5.0 s. The error blink gap is 2x this rate (6x with more than one error).</p>
    <label>BLE Pair Code (6 digits)</label>
    <input id="blePairCode" name="blePairCode" type="text" inputmode="numeric" pattern="[0-9]{6}" maxlength="6" required>
    <p>Six digits (0-9) typed on the phone when it pairs with the bridge over BLE. Default 222333 (phone keypad form of the AP default "abcdef"). Saving a new code clears all paired phones.</p>
    <p class="warn">Changing the AP name will disconnect this page. Reconnect to the new network and reopen the bridge URL after saving.</p>
    <div style="display:flex;flex-direction:column;gap:8px;margin-top:12px">
      <button class="btn-pri" type="submit">Save & Apply</button>
      <button type="button" class="btn-sec" onclick="location.href='/'">Cancel</button>
      <button type="button" id="dbgToggle" class="btn-green" onclick="toggleDebug()">Turn debug on</button>
  <button type="button" class="btn-red" style="margin-left:auto" onclick="resetAp()">Reset to Defaults</button>
  <button type="button" class="btn-red" onclick="turnWifiOff()">Turn Wi-Fi OFF</button>
    </div>
  </form>
  <p id="dbgState" style="margin-top:10px">Debug mode: ...</p>
  <p id="msg" style="margin-top:10px"></p>
</div>
<script>
function showMsg(ok, text){
  const msg = document.getElementById('msg');
  msg.style.color = ok ? '#a7f3d0' : '#fecaca';
  msg.textContent = (ok ? 'PASS: ' : 'FAIL: ') + text;
}
async function postCmd(cmd){
  try {
    const r = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await r.text();
    try { return JSON.parse(t); } catch(e) { return {ok: r.ok, msg: t || ('HTTP ' + r.status)}; }
  } catch(e) { return {ok:false, msg:'Request failed: ' + e}; }
}
let dbgOn = false;
let currentSsid = '';
let currentCode = '';
async function turnWifiOff(){
  if(!confirm('Turn Wi-Fi OFF?\n\nThis web page will disconnect. The bridge keeps running.\nTurn Wi-Fi back on with the Buffy Bridge BLE app or with USB serial: wifi on\n\nThe OFF state is saved across reboots.')) return;
  const j = await postCmd('wifi off');
  if(j.ok){ showMsg(true, 'Wi-Fi is turning OFF. This page will disconnect now. Use the BLE app or USB serial "wifi on" to turn it back on.'); }
  else { showMsg(false, j.msg || 'Wi-Fi off failed'); }
}
function renderDebugButton(){
  const b = document.getElementById('dbgToggle');
  if(!b) return;
  if(dbgOn){
    b.textContent = 'Turn debug off';
    b.className = 'btn-yellow';
  } else {
    b.textContent = 'Turn debug on';
    b.className = 'btn-green';
  }
}
async function loadDebug(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    dbgOn = (s.debugMode === 'true');
    document.getElementById('dbgState').textContent = 'Debug mode: ' + (dbgOn ? 'ON' : 'OFF');
    renderDebugButton();
  }catch(e){}
}
async function toggleDebug(){
  const state = dbgOn ? 'off' : 'on';
  const b = document.getElementById('dbgToggle');
  b.disabled = true;
  const j = await postCmd('debug ' + state);
  showMsg(j.ok, (j.msg || '').replace(/^\[[A-Za-z0-9 _.-]+\]\s*/, ''));
  await loadDebug();
  b.disabled = false;
}
async function resetAp(){
  if(!confirm('Reset AP name, AP password, LED rate and BLE pair code to defaults? Paired phones will be cleared.')) return;
  try{
    const r = await fetch('/settings/reset', {method:'POST'});
    const t = await r.text();
    if(r.ok){ showMsg(true, 'AP settings reset to defaults. Reconnect to the default AP and reload.'); }
    else { showMsg(false, 'Reset failed: ' + t); }
  }catch(e){ showMsg(false, 'Reset failed: ' + e); }
}
async function load(){
  const r = await fetch('/api/settings');
  const j = await r.json();
  currentSsid = j.ssid || '';
  document.getElementById('ssid').value = currentSsid;
  currentCode = j.blePairCode || '';
  document.getElementById('blePairCode').value = currentCode;
  if (j.ledRate !== undefined) {
    document.getElementById('notifyRate').value = Number(j.ledRate).toFixed(1);
  }
  loadDebug();
}
document.getElementById('settingsForm').addEventListener('submit', async (e)=>{
  e.preventDefault();
  const ssid = document.getElementById('ssid').value;
  const notifyRate = document.getElementById('notifyRate').value;
  const blePairCode = document.getElementById('blePairCode').value.trim();
  const pass = document.getElementById('pass').value;
  if(!/^[0-9]{6}$/.test(blePairCode)){ showMsg(false, 'BLE pair code must be exactly 6 digits'); return; }
  if(pass.length > 0 && (pass.length < 8 || pass.length > 63)){ showMsg(false, 'AP password must be 8 to 63 characters'); return; }
  const form = new FormData();
  form.append('ssid', ssid);
  form.append('notifyRate', notifyRate);
  form.append('blePairCode', blePairCode);
  form.append('pass', pass);
  try{
    const r = await fetch('/settings/save', {method:'POST', body:form});
    const t = await r.text();
    if(r.ok){
      document.getElementById('pass').value = '';
      if(ssid !== currentSsid){
        showMsg(true, 'Saved. Reconnect to AP "' + ssid + '" and reload.');
        setTimeout(()=>location.href='/', 1500);
      } else if (pass.length > 0) {
        showMsg(true, 'Saved. AP password changed. Reconnect to the AP with the new password and reload.');
        setTimeout(()=>location.href='/', 1500);
      } else if (blePairCode !== currentCode) {
        currentCode = blePairCode;
        showMsg(true, 'Saved. BLE pair code is now ' + blePairCode + '. Paired phones were cleared; pair again with the new code.');
      } else {
        currentSsid = ssid;
        showMsg(true, 'Saved. LED flash rate is ' + Number(notifyRate).toFixed(1) + ' s.');
      }
    }
    else { showMsg(false, 'Save failed: ' + t); }
  }catch(e){ showMsg(false, 'Save failed: ' + e); }
});
load();
</script>
</body>
</html>
)rawliteral";

const char MCP_SAFETY_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MCP2515 Bus Safety — Firefly -> Espar Bridge</title>
<style>
  body{font-family:system-ui,-apple-system,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:12px;max-width:780px;margin-inline:auto}
  .card{background:#1f2937;border:1px solid #374151;border-radius:10px;padding:14px;margin-bottom:12px}
  h2{margin:0 0 8px;font-size:18px}
  h3{margin:14px 0 6px;font-size:15px;color:#93c5fd}
  p,li{font-size:13px;color:#d1d5db;line-height:1.5}
  ul{margin:6px 0 6px 18px;padding:0}
  .nav-row{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:12px}
  button{border:0;border-radius:10px;padding:12px 20px;font-weight:700;cursor:pointer;font-size:15px;min-height:44px;min-width:110px}
  .btn-sec{background:#4f46e5;color:#fff}
  .grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:8px;margin:8px 0}
  .kv{background:#111827;padding:8px 10px;border-radius:8px;font-size:13px}
  .kv b{display:block;color:#9ca3af;font-size:11px;text-transform:uppercase}
  .ok{color:#a7f3d0}.warn{color:#fde68a}.bad{color:#fecaca}
  code{background:#111827;padding:1px 5px;border-radius:4px;font-size:12px}
</style>
</head>
<body>
<div class="nav-row">
  <button class="btn-sec" onclick="location.href='/'">Home</button>
  <button class="btn-sec" onclick="history.back()">Back</button>
</div>

<div class="card">
  <h2>MCP2515 Bus Safety and Error Flags</h2>
  <p>This page explains how the 250k MCP2515 works on the Firefly bus, what it can do to the bus, and what the error counters mean.</p>
  <div class="grid">
    <div class="kv"><b>MCP Bus Errors (EFLG)</b><span id="sErrEv">-</span></div>
    <div class="kv"><b>Last EFLG</b><span id="sEflg">-</span></div>
    <div class="kv"><b>RX Overflows</b><span id="sOvr">-</span></div>
    <div class="kv"><b>250k RX Count</b><span id="sRx">-</span></div>
    <div class="kv"><b>Last 250k Frame</b><span id="sLastRx">-</span></div>
  </div>
  <p id="sHint" class="ok">Counters load from the bridge.</p>
</div>

<div class="card">
  <h3>1. What mode does the MCP2515 use now?</h3>
  <p>The 250k MCP2515 runs in <strong>Normal mode</strong>. In this mode the hardware filters work. The bridge sets both masks and six filters for the Firefly DGNs: <code>1FFE2</code>, <code>1FF9C</code>, <code>1FEF9</code>, <code>1FFE0</code>, <code>1FFE3</code>, <code>1FFF9</code>. The mask is <code>0x03FFFF00</code>, so priority and source address are ignored.</p>
  <p>In Normal mode the bridge only reads 250k Firefly frames, except the one Firefly panel-style heat OFF frame sent after a LIVE heater failure (Rule 21). The other 250k transmit is the explicit loopback test, and it is blocked while the bridge is LIVE.</p>
  <h3>2. Why did filters fail in older builds?</h3>
  <p>The MCP2515 datasheet (DS20001801K, section 10.3) says: in Listen-Only mode the chip receives all valid and invalid messages, <strong>regardless of filters and masks</strong>. Older code wrote the filters and then selected Listen-Only mode. So the filters were stored but never used. Filters work only in Normal mode.</p>
  <p>Listen-Only mode plus software filtering was rejected. It receives every frame on the bus and floods the receive buffers. The hardware filter in Normal mode stops the flood before the ESP32 reads the frame.</p>
</div>

<div class="card">
  <h3>3. Does the ACK disturb the bus?</h3>
  <p>No, the ACK does not make the real target miss a frame. In the ACK slot the sender sends a recessive bit. Every receiver that got the frame without error sends a dominant bit at the same time. All receivers that ACK do this on the same bit, so there is no collision and no arbitration between ACKs. The target still gets the frame if the frame is valid.</p>
  <p>Two facts to know:</p>
  <ul>
    <li>Every CAN node ACKs every error-free frame, even if its filter rejects that ID. ACK happens before the acceptance filter.</li>
    <li>An ACK only means "at least one node received the frame". It does not name the node. If the real target is off or failed and misses the frame, our ACK can hide that miss, so the sender does not retry. Our ACK did not cause the miss. This can happen with any node on a CAN bus.</li>
  </ul>
</div>

<div class="card">
  <h3>4. What about error frames?</h3>
  <p>This is the main bus risk in Normal mode. If the MCP2515 sees a bad frame (CRC error, bit error, form error), it sends an error frame. It does this for any frame, even IDs its filter rejects. An error frame destroys the frame on the bus, and the sender sends it again.</p>
  <p>Listen-Only mode never sends ACK or error frames. It is fully silent. The bridge keeps Normal mode because the hardware filter is required to stop the receive flood.</p>
  <p>A Normal mode node sends no error frames on a clean bus. It only does so if its wiring, termination, ground, power, bitrate, or crystal is bad. Use the counter below to check the bus.</p>
</div>

<div class="card">
  <h3>5. What the counters mean</h3>
  <ul>
    <li><strong>MCP Bus Errors (EFLG):</strong> counts each new episode where the MCP2515 error flag register (EFLG) shows a non-overflow error. The bits are EWARN (0x01), RXWAR (0x02), TXWAR (0x04), RXEP (0x08), TXEP (0x10), TXBO (0x20). Hover the counter on the test pages to see the last raw EFLG value.</li>
    <li><strong>RX Overflows:</strong> the MCP2515 receive buffers were full and frames were lost before the ESP32 read them. This is an ESP32 side counter, not a bus error. It can rise when the bus is very busy or the loop is slow.</li>
    <li><strong>Last EFLG:</strong> the raw MCP2515 error flag byte from the last check. <code>0x00</code> is good. <code>0x40</code> or <code>0x80</code> are RX overflows.</li>
  </ul>
  <h3>6. What to do if the error counter rises</h3>
  <ul>
    <li>Pause the bridge (STOP LIVE) and send Test OFF. Do not stay LIVE if the counter is rising.</li>
    <li>Check the 250k CAN wiring: CANH and CANL not swapped, short wires, common ground with the Firefly.</li>
    <li>Check termination on the bus. The bus should show about 60 ohms between CANH and CANL with power off.</li>
    <li>Check 5V at the MCP2515, 3.3V at the level shifter, and the level shifter OE pin.</li>
    <li>Check the MCP2515 crystal. The firmware assumes 8 MHz. A 16 MHz crystal makes the 250k setting wrong.</li>
    <li>Use <code>listen250kf</code> to confirm frames. Resume GO LIVE only after the error counter stays at 0.</li>
  </ul>
  <p class="warn">If the counter shows bus-off (TXBO) or keeps rising, keep the bridge stopped and fix the wiring first.</p>
</div>

<script>
async function refresh(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    const ev = s.mcpErrEvents || 0;
    const ovr = s.rxOverflows || 0;
    const eflg = s.mcpLastEflg || 0;
    document.getElementById('sErrEv').textContent = ev;
    document.getElementById('sErrEv').className = ev === 0 ? 'ok' : 'bad';
    document.getElementById('sEflg').textContent = '0x' + eflg.toString(16).toUpperCase().padStart(2,'0');
    document.getElementById('sOvr').textContent = ovr;
    document.getElementById('sRx').textContent = (s.rx250 || 0) + (s.age250Ms >= 0 ? ' (last frame ' + Math.floor(s.age250Ms / 1000) + ' s ago)' : ' (no frames yet)');
    document.getElementById('sLastRx').textContent = s.age250Ms >= 0 ? ('0x' + s.last250Id + ', ' + Math.floor(s.age250Ms / 1000) + ' s ago') : 'never';
    const hint = document.getElementById('sHint');
    if(ev === 0 && ovr === 0){ hint.className = 'ok'; hint.textContent = 'No MCP2515 bus errors or RX overflows. The bus looks clean.'; }
    else if(ev === 0){ hint.className = 'warn'; hint.textContent = 'No bus errors, but RX overflows happened. Some frames were lost. Check bus load and loop time.'; }
    else { hint.className = 'bad'; hint.textContent = 'MCP2515 bus errors were seen. Check the 250k wiring, termination, bitrate, and crystal before you stay LIVE.'; }
  }catch(e){}
}
setInterval(refresh, 2000);
refresh();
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
  button:disabled{opacity:.4;cursor:not-allowed;filter:grayscale(1)}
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
    <label for="dbgCmd">Command (e.g. STATUS, FRAMES 250K, GO LIVE, STOP_BRIDGE, HELLO, HEAT, OFF)</label>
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
async function postCmd(cmd){
  try {
    const r = await fetch('/api/action?cmd='+encodeURIComponent(cmd), {method:'POST'});
    const t = await r.text();
    try { return JSON.parse(t); } catch(e) { return {ok: r.ok, msg: t || ('HTTP ' + r.status)}; }
  } catch(e) { return {ok:false, msg:'Request failed: ' + e}; }
}
function cleanMsg(msg){
  return String(msg || '').trim().replace(/^(?:\[[A-Za-z0-9 _.-]+\]\s*)+/, '');
}
async function toggleDbg(state){
  el('dbgOut').textContent = 'Sending DEBUG ' + state.toUpperCase() + '...';
  const j = await postCmd('debug ' + state);
  el('dbgOut').textContent = (j.ok ? 'PASS: ' : 'FAIL: ') + cleanMsg(j.msg);
  refresh();
}
async function sendDbg(){
  const cmd = el('dbgCmd').value.trim();
  if(!cmd) { el('dbgOut').textContent = 'Type a command first.'; return; }
  el('dbgOut').textContent = '> ' + cmd + '\nSending...';
  const j = await postCmd(cmd);
  el('dbgOut').textContent = '> ' + cmd + '\n' + (j.ok ? 'PASS: ' : 'FAIL: ') + cleanMsg(j.msg);
  el('dbgCmd').value = '';
  refresh();
}
async function refresh(){
  try{
    const r = await fetch('/api/status', {cache:'no-store'});
    const s = await r.json();
    el('dbgState').textContent = s.debugMode === 'true' ? 'ON' : 'OFF';
  }catch(e){}
}
setInterval(refresh, 2000);
refresh();
</script>
</body>
</html>
)rawliteral";

// ============================================================================
// BLE GATT - Android app link
// ============================================================================
// Service with four open read/notify characteristics (compact JSON, refreshed
// once per second) and one secure control characteristic for Wi-Fi on/off.
// The control characteristic needs a paired (bonded, encrypted, passkey) phone.
// BLE still cannot send CAN frames or change bridge/heater state.
static const char* BLE_DEVICE_NAME = "Buffy-Bridge-32E";
static const char* BLE_SERVICE_UUID = "6f1a0001-7d3b-4c2e-9b41-425546465900";
static const char* BLE_CHAR_STATUS_UUID = "6f1a0002-7d3b-4c2e-9b41-425546465900";
static const char* BLE_CHAR_BATTERY_UUID = "6f1a0003-7d3b-4c2e-9b41-425546465900";
static const char* BLE_CHAR_TEMP_UUID = "6f1a0004-7d3b-4c2e-9b41-425546465900";
static const char* BLE_CHAR_DC_UUID = "6f1a0005-7d3b-4c2e-9b41-425546465900";
static const char* BLE_CHAR_CONTROL_UUID = "6f1a0006-7d3b-4c2e-9b41-425546465900";

static NimBLEServer* g_bleServer = nullptr;
static NimBLEService* g_bleService = nullptr;
static NimBLECharacteristic* g_bleCharStatus = nullptr;
static NimBLECharacteristic* g_bleCharBattery = nullptr;
static NimBLECharacteristic* g_bleCharTemp = nullptr;
static NimBLECharacteristic* g_bleCharDc = nullptr;
static NimBLECharacteristic* g_bleCharControl = nullptr;
static char g_bleLastCtrlMsg[80] = "Ready. Write: wifi on | wifi off";
static volatile bool g_bleConnected = false;
static uint16_t g_bleConnId = 0;
static uint32_t g_bleLastUpdateMs = 0;

static void bleBuildStatusJson(char* out, size_t n, uint32_t now) {
  float roomF = 0.0f;
  if (g_fireflyRoomValid) {
    float c = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    roomF = c * 9.0f / 5.0f + 32.0f;
  }
  const bool ffAmbFresh = g_fireflyRoomValid && controlRoomFresh(now);
  const uint16_t spF = g_fireflyRequestedSetpointValid ? g_fireflyRequestedSetpointF : g_fireflySetpointF;
  snprintf(out, n,
           "{\"ok\":true,\"fw\":\"32E-075ff30-ble\",\"upS\":%lu,\"live\":%s,\"phase\":%u,\"phaseName\":\"%s\","
           "\"heater\":{\"valid\":%s,\"fresh\":%s,\"state\":%u,\"fault\":%u,\"fan\":%s},"
           "\"firefly\":{\"mode\":\"%s\",\"ambientF\":%.1f,\"ambientValid\":%s,\"ambientFresh\":%s,\"setpointF\":%u,\"setpointValid\":%s},"
           "\"ds18b20\":{\"valid\":%s,\"fresh\":%s,\"tempC\":%.2f,\"tempF\":%.2f},"
           "\"batteryV\":%s,\"wifiOn\":%s,\"wirelessSwitchOn\":%s,\"sendStats\":%s,"
           "\"counters\":{\"rx250\":%lu,\"rx500\":%lu,\"tx500\":%lu,\"txFailed\":%lu,\"rxOverflows\":%lu,\"errors\":%lu,\"errLog\":%u,\"boot\":%u}}",
           static_cast<unsigned long>(now / 1000UL),
           g_liveMode ? "true" : "false",
           static_cast<unsigned>(g_phase), phaseText(g_phase),
           have_status ? "true" : "false", heaterFresh(now) ? "true" : "false",
           static_cast<unsigned>(heater_state), static_cast<unsigned>(heater_fault),
           fan_confirmed ? "true" : "false",
           modeText(g_fireflyDesiredMode), static_cast<double>(roomF),
           g_fireflyRoomValid ? "true" : "false", ffAmbFresh ? "true" : "false",
           static_cast<unsigned>(spF), g_hasFireflySetpoint ? "true" : "false",
           (g_ds18b20Valid && g_ds18b20Ms != 0) ? "true" : "false",
           ds18b20Fresh(now) ? "true" : "false",
           static_cast<double>(g_ds18b20TempC), static_cast<double>(g_ds18b20TempF),
           g_sharedCan.batteryValid ? "true" : "false",
           g_wifiOn ? "true" : "false",
           g_wirelessSwitchOn ? "true" : "false",
           g_sendStats ? "true" : "false",
           static_cast<unsigned long>(g_250kRxCount), static_cast<unsigned long>(g_500kRxCount),
           static_cast<unsigned long>(g_500kTxCount), static_cast<unsigned long>(g_txFailedCount),
           static_cast<unsigned long>(rx_overflows), static_cast<unsigned long>(g_totalErrorCount),
           static_cast<unsigned>(g_errLogCount), static_cast<unsigned>(g_errBoot));
}

static void bleBuildBatteryJson(char* out, size_t n, uint32_t now) {
  uint8_t valid = 0, sa = 0, pri = 0;
  uint16_t raw = 0;
  uint32_t ms = 0, updates = 0;
  portENTER_CRITICAL(&g_sharedCanMux);
  valid = g_sharedCan.batteryValid; raw = g_sharedCan.batteryRaw;
  sa = g_sharedCan.batterySa; pri = g_sharedCan.batteryPriority;
  ms = g_sharedCan.batteryMs; updates = g_sharedCan.batteryUpdates;
  portEXIT_CRITICAL(&g_sharedCanMux);
  if (valid) {
    snprintf(out, n,
             "{\"ok\":true,\"volts\":%.2f,\"valid\":true,\"sa\":\"%02X\",\"priority\":%u,\"ageMs\":%lu,\"updates\":%lu}",
             static_cast<double>(static_cast<float>(raw) * 0.05f),
             static_cast<unsigned>(sa), static_cast<unsigned>(pri),
             static_cast<unsigned long>(now - ms), static_cast<unsigned long>(updates));
  } else {
    snprintf(out, n, "{\"ok\":true,\"volts\":null,\"valid\":false}");
  }
}

static void bleBuildTempJson(char* out, size_t n, uint32_t now) {
  const bool dsOk = g_ds18b20Valid && g_ds18b20Ms != 0;
  const long dsAge = dsOk ? static_cast<long>(now - g_ds18b20Ms) : -1L;
  float ffAmbF = 0.0f;
  if (g_fireflyRoomValid) {
    float c = static_cast<float>(g_fireflyRoomRaw) / 10.0f - 50.0f;
    ffAmbF = c * 9.0f / 5.0f + 32.0f;
  }
  snprintf(out, n,
           "{\"ok\":true,\"ds18b20\":{\"valid\":%s,\"fresh\":%s,\"tempC\":%.2f,\"tempF\":%.2f,\"ageMs\":%ld,\"updates\":%lu},"
           "\"fireflyAmbient\":{\"valid\":%s,\"fresh\":%s,\"tempF\":%.1f,\"ageMs\":%ld},"
           "\"fireflySetpoint\":{\"valid\":%s,\"tempF\":%u}}",
           dsOk ? "true" : "false", ds18b20Fresh(now) ? "true" : "false",
           static_cast<double>(dsOk ? g_ds18b20TempC : 0.0f),
           static_cast<double>(dsOk ? g_ds18b20TempF : 0.0f),
           dsAge, static_cast<unsigned long>(g_ds18b20Updates),
           g_fireflyRoomValid ? "true" : "false",
           (g_fireflyRoomValid && controlRoomFresh(now)) ? "true" : "false",
           static_cast<double>(ffAmbF),
           g_fireflyRoomValid ? static_cast<long>(now - g_fireflyRoomRxMs) : -1L,
           g_hasFireflySetpoint ? "true" : "false", static_cast<unsigned>(g_fireflySetpointF));
}

static void bleBuildDcJson(char* out, size_t n) {
  ApiDcSnapshot house{}, soc{}, bmsChg{}, charger{}, inverter{};
  portENTER_CRITICAL(&g_sharedCanMux);
  house = g_sharedCan.dcHouse; soc = g_sharedCan.dcSoc;
  bmsChg = g_sharedCan.dcBmsCharger; charger = g_sharedCan.dcCharger;
  inverter = g_sharedCan.dcInverter;
  portEXIT_CRITICAL(&g_sharedCanMux);
  const bool hOk = house.valid && house.dlc >= 8;
  const bool sOk = soc.valid && soc.dlc >= 7;
  const bool bOk = bmsChg.valid && bmsChg.dlc >= 7;
  const bool cOk = charger.valid && charger.dlc >= 7;
  const bool iOk = inverter.valid && inverter.dlc >= 5;
  double hV = 0.0, hA = 0.0;
  if (hOk) {
    const uint16_t vRaw = apiLe16(house.data + 2);
    const uint32_t iRaw = apiLe32(house.data + 4);
    hV = static_cast<double>(vRaw) * 0.05;
    hA = static_cast<double>(static_cast<int64_t>(iRaw) - 2000000000LL) * 0.001;
  }
  double sTempF = 0.0, sSoc = 0.0;
  if (sOk) {
    const uint16_t tRaw = apiLe16(soc.data + 2);
    sTempF = (static_cast<double>(tRaw) * 0.03125 - 273.0) * 9.0 / 5.0 + 32.0;
    sSoc = static_cast<double>(soc.data[4]) * 0.5;
  }
  double bV = 0.0, bA = 0.0;
  if (bOk) {
    bV = static_cast<double>(apiLe16(bmsChg.data + 1)) * 0.05;
    bA = static_cast<double>(static_cast<int32_t>(apiLe16(bmsChg.data + 3)) - 32000) * 0.05;
  }
  double cV = 0.0, cA = 0.0, cTempF = 0.0;
  if (cOk) {
    cV = static_cast<double>(apiLe16(charger.data + 3)) * 0.05;
    cA = static_cast<double>(static_cast<int32_t>(apiLe16(charger.data + 5)) - 32000) * 0.05;
    cTempF = (static_cast<double>(static_cast<int>(charger.data[7]) - 40)) * 9.0 / 5.0 + 32.0;
  }
  double iV = 0.0, iA = 0.0;
  if (iOk) {
    iV = static_cast<double>(apiLe16(inverter.data + 1)) * 0.05;
    iA = static_cast<double>(static_cast<int32_t>(apiLe16(inverter.data + 3)) - 32000) * 0.05;
  }
  snprintf(out, n,
           "{\"ok\":true,\"houseBattery\":{\"valid\":%s,\"volts\":%.2f,\"amps\":%.2f},"
           "\"soc\":{\"valid\":%s,\"percent\":%.1f,\"tempF\":%.1f},"
           "\"bmsCharger\":{\"valid\":%s,\"volts\":%.2f,\"amps\":%.1f},"
           "\"charger\":{\"valid\":%s,\"volts\":%.2f,\"amps\":%.2f,\"tempF\":%.1f},"
           "\"inverter\":{\"valid\":%s,\"volts\":%.2f,\"amps\":%.2f}}",
           hOk ? "true" : "false", hV, hA,
           sOk ? "true" : "false", sSoc, sTempF,
           bOk ? "true" : "false", bV, bA,
           cOk ? "true" : "false", cV, cA, cTempF,
           iOk ? "true" : "false", iV, iA);
}

// Apply a new BLE pair code at runtime and clear the last bonded phone, so old
// phones must pair again with the new code.
static void applyBlePairCode(uint32_t code) {
  if (!g_bleStarted) return;
  NimBLEDevice::setSecurityPasskey(code);
  const bool cleared = NimBLEDevice::deleteAllBonds();
  g_blePeerBdaValid = false;
  Serial.printf("[BLE] Pair code set to %06lu; all paired phones cleared (%s)\n",
                static_cast<unsigned long>(code), cleared ? "OK" : "failed");
}

class TrackedBleServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo) override {
    if (pServer) g_bleConnId = connInfo.getConnHandle();
    const NimBLEAddress addr = connInfo.getAddress();
    memcpy(g_blePeerBda, addr.getVal(), 6);
    g_blePeerBdaType = addr.getType();
    g_blePeerBdaValid = true;
    g_bleConnected = true;
    Serial.println("[BLE] Client connected");
  }
  void onDisconnect(NimBLEServer* pServer, NimBLEConnInfo& connInfo, int reason) override {
    (void)pServer; (void)connInfo; (void)reason;
    g_bleConnected = false;
    g_bleConnId = 0;
    Serial.println("[BLE] Client disconnected; advertising again");
  }
  uint32_t onPassKeyDisplay() override { return g_blePairCode; }
  void onConfirmPassKey(NimBLEConnInfo& connInfo, uint32_t pin) override {
    NimBLEDevice::injectConfirmPasskey(connInfo, pin == g_blePairCode);
  }
  void onAuthenticationComplete(NimBLEConnInfo& connInfo) override {
    Serial.printf("[BLE] Pairing %s\n", connInfo.isEncrypted() ? "OK" : "FAILED");
  }
};

class TrackedBleDataCallbacks : public NimBLECharacteristicCallbacks {
  void onSubscribe(NimBLECharacteristic* chr, NimBLEConnInfo& connInfo, uint16_t subValue) override {
    (void)connInfo;
    Serial.printf("[BLE] Subscribe handle=%u sub=0x%04X\n",
                  chr ? static_cast<unsigned>(chr->getHandle()) : 0u,
                  static_cast<unsigned>(subValue));
  }
};

class TrackedBleControlCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* chr, NimBLEConnInfo& connInfo) override {
    (void)connInfo;
    String cmd = chr ? String(chr->getValue().c_str()) : String();
    cmd.trim();
    String low = cmd;
    low.toLowerCase();
    if (low == "wifi off" || low == "wifi_off" || low == "off") {
      if (!g_wirelessSwitchOn) {
        snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Wireless switch is OFF");
      } else if (!g_wifiOn) {
        snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Wi-Fi is already OFF");
      } else {
        g_bleWifiReqOn = false;
        g_bleWifiReqValid = true;
        snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Turning Wi-Fi OFF (saved)");
      }
    } else if (low == "wifi on" || low == "wifi_on" || low == "on") {
      if (!g_wirelessSwitchOn) {
        snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Blocked: wireless switch is OFF");
      } else if (g_wifiOn) {
        snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Wi-Fi is already ON");
      } else {
        g_bleWifiReqOn = true;
        g_bleWifiReqValid = true;
        snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Turning Wi-Fi ON (saved)");
      }
    } else if (low == "send stats" || low == "send stats on" || low == "send_stats" ||
               low == "send_stats on" || low == "stats" || low == "stats on" ||
               low == "send stats off" || low == "send_stats off" || low == "stats off") {
      bool want = !g_sendStats;
      if (low.endsWith(" on")) want = true;
      else if (low.endsWith(" off")) want = false;
      g_sendStats = want;
      g_bleStatsReqOn = want;
      g_bleStatsReqValid = true;
      snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg),
               want ? "Send stats ON (250k RX, saved)" : "Send stats OFF (saved)");
    } else {
      snprintf(g_bleLastCtrlMsg, sizeof(g_bleLastCtrlMsg), "Unknown command. Use: wifi on | wifi off | send stats on | send stats off");
    }
    Serial.printf("[BLE] Control write '%s' -> %s\n", cmd.c_str(), g_bleLastCtrlMsg);
    if (chr) {
      char reply[220];
      snprintf(reply, sizeof(reply), "{\"ok\":true,\"wifiOn\":%s,\"sendStats\":%s,\"msg\":\"%s\"}",
               g_wifiOn ? "true" : "false", g_sendStats ? "true" : "false", g_bleLastCtrlMsg);
      chr->setValue(reply);
    }
  }
  void onRead(NimBLECharacteristic* chr, NimBLEConnInfo& connInfo) override {
    (void)connInfo;
    if (!chr) return;
    char reply[220];
    snprintf(reply, sizeof(reply), "{\"ok\":true,\"wifiOn\":%s,\"sendStats\":%s,\"msg\":\"%s\"}",
             g_wifiOn ? "true" : "false", g_sendStats ? "true" : "false", g_bleLastCtrlMsg);
    chr->setValue(reply);
  }
};

static TrackedBleServerCallbacks g_bleServerCb;
static TrackedBleControlCallbacks g_bleControlCb;
static TrackedBleDataCallbacks g_bleDataCb;

static void bleStart() {
  if (g_bleStarted || !g_wirelessSwitchOn) return;
  if (!NimBLEDevice::init(BLE_DEVICE_NAME)) {
    Serial.println("[BLE] Init failed");
    return;
  }
  // Pairing: LE Secure Connections, bonding, MITM passkey = 6-digit pair code.
  // DisplayOnly means the phone shows the code prompt and the user types the
  // pair code from /settings.
  NimBLEDevice::setSecurityAuth(true, true, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  NimBLEDevice::setSecurityPasskey(g_blePairCode);
  NimBLEDevice::setMTU(512);
  g_bleServer = NimBLEDevice::createServer();
  g_bleServer->setCallbacks(&g_bleServerCb, false);
  g_bleServer->advertiseOnDisconnect(true);
  g_bleService = g_bleServer->createService(NimBLEUUID(BLE_SERVICE_UUID));
  g_bleCharStatus = g_bleService->createCharacteristic(NimBLEUUID(BLE_CHAR_STATUS_UUID),
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  g_bleCharBattery = g_bleService->createCharacteristic(NimBLEUUID(BLE_CHAR_BATTERY_UUID),
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  g_bleCharTemp = g_bleService->createCharacteristic(NimBLEUUID(BLE_CHAR_TEMP_UUID),
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  g_bleCharDc = g_bleService->createCharacteristic(NimBLEUUID(BLE_CHAR_DC_UUID),
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  g_bleCharStatus->setCallbacks(&g_bleDataCb);
  g_bleCharBattery->setCallbacks(&g_bleDataCb);
  g_bleCharTemp->setCallbacks(&g_bleDataCb);
  g_bleCharDc->setCallbacks(&g_bleDataCb);
  // Secure control characteristic: needs a paired, encrypted link (passkey).
  // Only Wi-Fi on/off is accepted here. No CAN TX or bridge control.
  g_bleCharControl = g_bleService->createCharacteristic(NimBLEUUID(BLE_CHAR_CONTROL_UUID),
      NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::WRITE |
      NIMBLE_PROPERTY::READ_ENC | NIMBLE_PROPERTY::WRITE_ENC |
      NIMBLE_PROPERTY::READ_AUTHEN | NIMBLE_PROPERTY::WRITE_AUTHEN);
  g_bleCharControl->setCallbacks(&g_bleControlCb);
  g_bleCharControl->setValue("Ready. Write: wifi on | wifi off | send stats on | send stats off");
  char buf[640];
  bleBuildStatusJson(buf, sizeof(buf), millis());
  g_bleCharStatus->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  bleBuildBatteryJson(buf, sizeof(buf), millis());
  g_bleCharBattery->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  bleBuildTempJson(buf, sizeof(buf), millis());
  g_bleCharTemp->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  bleBuildDcJson(buf, sizeof(buf));
  g_bleCharDc->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  if (!g_bleServer->start()) {
    Serial.println("[BLE] Server start failed");
    return;
  }
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(NimBLEUUID(BLE_SERVICE_UUID));
  adv->enableScanResponse(true);
  NimBLEDevice::startAdvertising();
  g_bleStarted = true;
  g_bleLastUpdateMs = millis();
  Serial.printf("[BLE] Advertising as %s, service %s (4 read + 1 secure control, pair code %06lu)\n",
                BLE_DEVICE_NAME, BLE_SERVICE_UUID, static_cast<unsigned long>(g_blePairCode));
}

static void bleStop() {
  if (!g_bleStarted) return;
  if (g_bleServer && g_bleConnected) g_bleServer->disconnect(g_bleConnId);
  NimBLEDevice::stopAdvertising();
  NimBLEDevice::deinit(true);
  g_bleServer = nullptr;
  g_bleService = nullptr;
  g_bleCharStatus = nullptr;
  g_bleCharBattery = nullptr;
  g_bleCharTemp = nullptr;
  g_bleCharDc = nullptr;
  g_bleCharControl = nullptr;
  g_bleStarted = false;
  g_bleConnected = false;
  g_blePeerBdaValid = false;
  Serial.println("[BLE] Stopped (wireless switch OFF).");
}

static void serviceBle(uint32_t now) {
  if (!g_bleStarted) return;
  if (static_cast<uint32_t>(now - g_bleLastUpdateMs) < 1000UL) return;
  g_bleLastUpdateMs = now;
  char buf[640];
  bleBuildStatusJson(buf, sizeof(buf), now);
  g_bleCharStatus->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  bleBuildBatteryJson(buf, sizeof(buf), now);
  g_bleCharBattery->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  bleBuildTempJson(buf, sizeof(buf), now);
  g_bleCharTemp->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  bleBuildDcJson(buf, sizeof(buf));
  g_bleCharDc->setValue(reinterpret_cast<const uint8_t*>(buf), strlen(buf));
  if (g_bleConnected) {
    // Send to the connected handle explicitly. The phone must also enable
    // notifications (CCCD) for each value; the app does that after pairing.
    g_bleCharStatus->notify(g_bleConnId);
    g_bleCharBattery->notify(g_bleConnId);
    g_bleCharTemp->notify(g_bleConnId);
    g_bleCharDc->notify(g_bleConnId);
  }
}

// Keep the 250k MCP2515 receiving stats when the bridge is not LIVE.
// The Send stats button (and serial "stats on/off") saves this state in NVS.
// LIVE also turns on 250k data, but with the full bridge TX behavior.
// Stats must never touch the CAN chip during LIVE, a test, a stop sequence,
// or the force-OFF path. A failed init is retried slowly so a missing or
// faulty chip cannot stall the main loop and the bridge operation.
static const uint32_t PASSIVE_STATS_RETRY_MS = 30000UL;
static void servicePassiveStats(uint32_t now) {
  const bool bridgeBusy = g_liveMode || phase != Phase::Monitor ||
                          g_heatTestRunning || g_oemHeatTest || g_forceOffActive ||
                          g_listen500Active || g_simCoolingTest ||
                          g_mcpListening || g_mcpTestActive || g_oemFfAmbientTest;
  if (!g_sendStats) {
    if (!bridgeBusy && g_mcpConfigured) {
      mcpResetToIdle();
      Serial.println("[STATS] 250k receive OFF (bridge not LIVE).");
    }
    return;
  }
  if (bridgeBusy || g_mcpConfigured) return;
  if (g_lastPassiveStatsInitMs != 0 &&
      static_cast<uint32_t>(now - g_lastPassiveStatsInitMs) < PASSIVE_STATS_RETRY_MS) return;
  g_lastPassiveStatsInitMs = now;
  Serial.println("[STATS] Starting 250k receive (RX only, bridge not LIVE).");
  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }
  if (mcpInitAny(true)) {
    Serial.println("[STATS] 250k receive ON (RX only, not LIVE).");
  } else {
    Serial.println("[STATS] 250k init failed; will retry.");
  }
}

// ============================================================================
// setup & loop
// ============================================================================
void logAbnormalResetReason() {
  const char* name = nullptr;
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC: name = "panic"; break;
    case ESP_RST_INT_WDT: name = "interrupt watchdog"; break;
    case ESP_RST_TASK_WDT: name = "task watchdog"; break;
    case ESP_RST_WDT: name = "watchdog"; break;
    case ESP_RST_BROWNOUT: name = "brownout"; break;
    default: return;  // power-on, external, software, deep sleep are normal
  }
  logError(ERR_ESP_RESET, name);
}

void setup() {
  g_canHwMutex = xSemaphoreCreateRecursiveMutex();
  g_twaiTxQueue = xQueueCreate(32, sizeof(twai_message_t));
  g_mcpTxReqSem = xSemaphoreCreateBinary();
  g_mcpTxDoneSem = xSemaphoreCreateBinary();
  Serial.begin(115200);
  delay(1000);
  boot_ms = millis();
  Serial.println("Kilo-Bridge starting...");
  Serial.println("KILOVER v6 buffy-normal-mode-filter+real-dgn+decode");
#if defined(ARDUINO_RUNNING_CORE) && (ARDUINO_RUNNING_CORE != 0)
#error "ARDUINO_RUNNING_CORE must be 0: app loop must share core 0 with Wi-Fi, leaving core 1 for CAN only"
#endif
  Serial.printf("[CORE] app loop running on core %d\n", xPortGetCoreID());
  pinMode(notify_pin, OUTPUT);
  digitalWrite(notify_pin, LOW);

  // D35 wireless master switch: read before Wi-Fi and BLE start.
  pinMode(WIRELESS_SWITCH_PIN, INPUT);
  g_wirelessSwitchOn = readWirelessSwitchOn();
  Serial.printf("[SWITCH] D35 wireless switch: %s (D35=%d)\n",
                g_wirelessSwitchOn ? "ON" : "OFF", digitalRead(WIRELESS_SWITCH_PIN));

  loadApSettings();
  loadWifiState();
  loadLiveState();
  errorLogBegin();
  logAbnormalResetReason();

  // Bring the AP up before CAN initialization so it is available during
  // lengthy MCP2515/TWAI startup diagnostics and recovery attempts.
  // If the saved state is OFF, Wi-Fi stays off; BLE and serial turn it on.
  if (g_wifiOn) {
    WiFi.mode(WIFI_AP);
    applyApSettings();
  } else {
    WiFi.mode(WIFI_OFF);
    if (!g_wirelessSwitchOn) {
      Serial.println("[SWITCH] D35 is OFF: Wi-Fi and BLE stay off until the switch is ON.");
    } else {
      Serial.println("[WIFI] Saved state is OFF. BLE and serial still work. Send 'wifi on' to start Wi-Fi.");
    }
  }

  // Start BLE before the 250k MCP2515 enters NORMAL mode. BLE startup does
  // flash/NVS work that can briefly stall both cores; if the MCP2515 were
  // already receiving, its 2 RX buffers could overflow during that stall.
  bleStart();
  if (!g_wirelessSwitchOn) Serial.println("[BLE] Not started: D35 wireless switch is OFF.");

  // Start the CAN task before MCP2515 enters NORMAL mode so the 250k RX
  // buffers are drained from the first frame after boot.
  canCoreStart();

  // --- MCP2515: 250k Firefly bus, listen-only ---
  // Only initialize when the saved bridge state was LIVE. Otherwise stay
  // silent until the operator clicks GO LIVE.
  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  { CanHwGuard guard; SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN); }

  if (g_liveMode || g_sendStats) {
    bool mcpReady = mcpInitAny(true);
    if (!mcpReady) {
      Serial.println("MCP2515 (250k Firefly) init failed at 100k/500k/1M/10M SPI.");
      Serial.printf("MCP2515 DIAG after fail: CANSTAT@100k=0x%02X 500k=0x%02X 1M=0x%02X 10M=0x%02X\n",
                    readMcp2515Register(0x0E, 100000),
                    readMcp2515Register(0x0E, 500000),
                    readMcp2515Register(0x0E, 1000000),
                    readMcp2515Register(0x0E, 10000000));
      Serial.println("Check 5V rail, OE/level-shifter enable, SPI wiring, CS idle high, RESET not held low.");
      Serial.println("TXS0108E: start at 100kHz; if only low speed works, keep the default and shorten wires.");
      addErrorId(ERR_MCP_INIT, "MCP2515 init failed");
    } else {
      Serial.println(g_liveMode ? "MCP2515 ready on 250k Firefly bus (NORMAL, accept-all; software filter in CAN core)."
                               : "MCP2515 ready for Send stats (250k RX only; bridge not LIVE).");
    }
  }

  // --- TWAI: 500k heater bus, normal mode ---
  g_fireflyTwaiReady = initFireflyTwai();
  if (!g_fireflyTwaiReady) addErrorId(ERR_TWAI_INIT, "TWAI (500k heater) initialization failed");
  else Serial.println("TWAI ready on 500k heater bus (normal mode).");

  if (g_liveMode) startLiveRun(true);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/debug", HTTP_GET, handleDebug);
  server.on("/bridge", HTTP_GET, handleBridge);
  server.on("/test-250k", HTTP_GET, handleTest250k);
  server.on("/test-500k", HTTP_GET, handleTest500k);
  server.on("/mcp-safety", HTTP_GET, handleMcpSafety);
  server.on("/api", HTTP_GET, handleApiPage);
  server.on("/api/battery", HTTP_GET, handleApiBattery);
  server.on("/api/temperature", HTTP_GET, handleApiTemperature);
  server.on("/api/dc", HTTP_GET, handleApiDc);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/errlog", HTTP_GET, handleErrLog);
  server.on("/api/settings", HTTP_GET, handleSettings);
  server.on("/settings", HTTP_GET, handleSettingsPage);
  server.on("/settings/save", HTTP_POST, handleSettingsSave);
  server.on("/settings/reset", HTTP_POST, handleSettingsReset);
  server.on("/api/action", HTTP_POST, handleAction);
  if (g_wifiOn) {
    server.begin();
    Serial.printf("Kilo-Bridge ready at http://%s/ (SSID: %s)\n",
                  WiFi.softAPIP().toString().c_str(), g_ap_ssid);
  } else {
    Serial.println("Kilo-Bridge ready with Wi-Fi OFF (BLE + serial only)");
  }
  g_wirelessSwitchNextMs = millis() + WIRELESS_SWITCH_POLL_MS;
}

void loop() {
  // Service HTTP first, then again after bounded CAN work. This reduces
  // latency when CAN traffic is heavy and avoids starving the web server.
  if (g_liveMode || g_mcpListening || g_oemFfAmbientTest || (g_sendStats && g_mcpConfigured)) pollFireflyMcp2515(millis());
  server.handleClient();

  const uint32_t now = millis();

  // MCP2515: drain all available 250k Firefly frames. Send stats also lets the
  // 250k data flow when the bridge is not LIVE (RX only, no bridge TX).
  if (g_liveMode || g_mcpListening || g_oemFfAmbientTest || (g_sendStats && g_mcpConfigured)) pollFireflyMcp2515(now);
  serviceMcpTest(now);

  // TWAI: receive + safety + periodic + transmit.
  receiveFireflyFrames();
  // Only read MCP2515 error flags when the chip is actually in use. Otherwise
  // an uninitialized chip can return 0xFF and add false error counts.
  if (g_liveMode || g_mcpListening || g_mcpTestActive || g_oemFfAmbientTest || (g_sendStats && g_mcpConfigured)) checkErrorFlags(now);
  serviceFireflyHolds(now);
  serviceLiveIssues(now);
  serviceLiveSleep(now);
  serviceSafety(now);
  serviceDs18b20(now);
  serviceOemHeat();
  servicePeriodic(now);
  serviceForceOff(now);
  serviceLiveTx(micros());
  pumpTx(now);
  notifyService(millis());
  serviceWirelessSwitch(millis());
  if (g_bleStatsReqValid) {
    g_bleStatsReqValid = false;
    const bool on = g_bleStatsReqOn;
    saveSendStats(on);
    Serial.printf("[STATS] Send stats %s (saved from BLE).\n", on ? "ON" : "OFF");
  }
  servicePassiveStats(millis());
  serviceBle(millis());
  serviceHeapCheck(millis());

  // Drain any TWAI frames that arrived during the HTTP handler.
  receiveFireflyFrames();

  // BLE control write: request Wi-Fi change from the loop task.
  if (g_bleWifiReqValid) {
    g_bleWifiReqValid = false;
    requestWifiChange(g_bleWifiReqOn, WIFI_CHANGE_DELAY_MS);
  }
  // Apply a saved Wi-Fi on/off change after the reply was sent.
  if (g_wifiChangePending && !g_wirelessSwitchOn) g_wifiChangePending = false;
  if (g_wirelessSwitchOn && g_wifiChangePending &&
      static_cast<int32_t>(millis() - g_wifiChangeAtMs) >= 0) {
    g_wifiChangePending = false;
    setWifiRadio(g_wifiChangeTo);
  }

  // Apply a requested AP credential change only after the settings response
  // has been sent. This disconnects existing clients.
  // Skipped while Wi-Fi is off.
  if (g_wifiOn && g_apReconfigurePending &&
      static_cast<int32_t>(millis() - g_apReconfigureAtMs) >= 0) {
    g_apReconfigurePending = false;
    Serial.println("[AP] Applying saved AP settings; clients will reconnect.");
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_AP);
    applyApSettings();
  }

  // Keep serial command processing bounded as well.
  static String serialLine;
  uint8_t serialBudget = 64;
  while (Serial.available() && serialBudget--) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialLine.length() > 0) {
        processBridgeCmd(serialLine.c_str(), "serial");
        serialLine = "";
      }
    } else if (serialLine.length() < 160) {
      serialLine += c;
    }
  }

  logPeriodicStatus(millis());
  server.handleClient();
  delay(1);
}
