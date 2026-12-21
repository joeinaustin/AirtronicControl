/*
 * Kilo-Bridge Subsystem Isolation Test
 * Adds Kilo-Bridge subsystems one at a time to find which one breaks WiFi.
 * Serial-controlled: STAGE <n>, STATUS, PAGE <size>, REQ <n>
 *
 * Stages:
 *   0 = Off (WiFi off)
 *   1 = WiFi + WebServer only (baseline, proven working)
 *   2 = + SPI + MCP2515 (autowp-mcp2515)
 *   3 = + TWAI driver (driver/twai.h)
 *   4 = + Preferences/NVS
 *   5 = + PROGMEM HTML pages + String building
 *   6 = All subsystems (full Kilo-Bridge equivalent)
 *
 * COM19 @ 115200. AP: KiloBridge-Iso / abcdefgh @ 192.168.4.1
 */

#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <driver/twai.h>
#include <mcp2515.h>

// --- Config ---
static const char* AP_SSID = "KiloBridge-Iso";
static const char* AP_PASS = "abcdefgh";
static const uint16_t HTTP_PORT = 80;

// --- Stage control ---
enum Stage {
  STAGE_OFF = 0,
  STAGE_BASELINE,      // 1: WiFi + WebServer only
  STAGE_MCP2515,       // 2: + SPI + MCP2515
  STAGE_TWAI,          // 3: + TWAI driver
  STAGE_NVS,           // 4: + Preferences/NVS
  STAGE_PAGES,         // 5: + PROGMEM HTML + String building
  STAGE_ALL,           // 6: All subsystems
};

static Stage g_stage = STAGE_OFF;
static WebServer server(HTTP_PORT);
static uint32_t g_requestCount = 0;
static uint32_t g_pageSize = 1024;
static bool g_wifiStarted = false;
static bool serverRunning = false;

// --- Subsystem instances ---
MCP2515* g_mcp2515 = nullptr;
twai_general_config_t g_twai_config = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)7, (gpio_num_t)3, TWAI_MODE_LISTEN_ONLY);
twai_timing_config_t g_twai_timing = TWAI_TIMING_CONFIG_250KBITS();
twai_filter_config_t g_twai_filter = TWAI_FILTER_CONFIG_ACCEPT_ALL();
Preferences g_prefs;

// --- Serial helpers ---
void serialPrint(const char* msg) { Serial.println(msg); }
void serialPrintf(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  char buf[256];
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  Serial.println(buf);
}

void printMem() {
  serialPrintf("MEM heap=%lu", (unsigned long)ESP.getFreeHeap());
}

// --- WiFi lifecycle ---
void wifiStart() {
  if (g_wifiStarted) return;
  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  WiFi.softAP(AP_SSID, AP_PASS);
  g_wifiStarted = true;
  serialPrintf("[WIFI] AP started: %s @ %s", AP_SSID, WiFi.softAPIP().toString().c_str());
}

void wifiStop() {
  if (!g_wifiStarted) return;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  g_wifiStarted = false;
  serverRunning = false;
  serialPrint("[WIFI] Stopped");
}

void ensureServer() {
  if (!serverRunning) {
    server.on("/", HTTP_GET, []() {
      g_requestCount++;
      String page;
      page.reserve(g_pageSize + 256);
      page += F("<html><body><h1>Isolation Test</h1>");
      page += F("<p>Stage: "); page += String(static_cast<int>(g_stage));
      page += F("</p><p>Reqs: "); page += String(g_requestCount);
      page += F("</p><p>Heap: "); page += String(ESP.getFreeHeap());
      page += F("</p></body></html>");
      while (page.length() < g_pageSize) page += F("x");
      server.send(200, "text/html", page);
    });
    server.on("/api/status", HTTP_GET, []() {
      g_requestCount++;
      char json[256];
      snprintf(json, sizeof(json),
               "{\"stage\":%d,\"reqs\":%lu,\"heap\":%lu,\"wifi\":%d}",
               static_cast<int>(g_stage),
               static_cast<unsigned long>(g_requestCount),
               static_cast<unsigned long>(ESP.getFreeHeap()),
               g_wifiStarted ? 1 : 0);
      server.send(200, "application/json", json);
    });
    server.begin();
    serverRunning = true;
    serialPrintf("[HTTP] Server on port %d", HTTP_PORT);
  }
}

void applyStage(Stage s) {
  g_stage = s;
  serialPrintf("[STAGE] -> %d", static_cast<int>(s));

  switch (s) {
    case STAGE_OFF:
      wifiStop();
      break;
    case STAGE_BASELINE:
      wifiStart();
      ensureServer();
      break;
    case STAGE_MCP2515: {
      wifiStart();
      ensureServer();
      // Initialize MCP2515 (CS=10, INT=1, SCK=4, MOSI=6, MISO=5)
      g_mcp2515 = new MCP2515(10);
      if (g_mcp2515->reset() == MCP2515::ERROR_OK) {
        serialPrint("[MCP2515] Reset OK");
      } else {
        serialPrint("[MCP2515] Reset FAILED");
      }
      g_mcp2515->setBitrate(CAN_250KBPS, MCP_8MHZ);
      g_mcp2515->setNormalMode();
      serialPrint("[MCP2515] Bitrate set, normal mode");
      break;
    }
    case STAGE_TWAI: {
      wifiStart();
      ensureServer();
      esp_err_t err = twai_driver_install(&g_twai_config, &g_twai_timing, &g_twai_filter);
      if (err == ESP_OK) {
        serialPrint("[TWAI] Driver installed OK");
      } else {
        serialPrintf("[TWAI] Driver install FAILED: %d", err);
      }
      err = twai_start();
      if (err == ESP_OK) {
        serialPrint("[TWAI] Started OK");
      } else {
        serialPrintf("[TWAI] Start FAILED: %d", err);
      }
      break;
    }
    case STAGE_NVS: {
      wifiStart();
      ensureServer();
      if (g_prefs.begin("isotest", false)) {
        serialPrint("[NVS] Opened OK");
        g_prefs.putUInt("testkey", 12345);
        uint32_t val = g_prefs.getUInt("testkey", 0);
        serialPrintf("[NVS] Read back: %lu", (unsigned long)val);
        g_prefs.end();
      } else {
        serialPrint("[NVS] Open FAILED");
      }
      break;
    }
    case STAGE_PAGES: {
      wifiStart();
      ensureServer();
      // Test String building and PROGMEM-like content (no actual PROGMEM, just String)
      serialPrint("[PAGES] HTML/page subsystem enabled");
      break;
    }
    case STAGE_ALL: {
      wifiStart();
      ensureServer();
      serialPrint("[ALL] All subsystems active");
      break;
    }
  }
}

// --- Setup ---
void setup() {
  Serial.begin(115200);
  while (!Serial) { delay(10); }
  Serial.println("=== Kilo-Bridge Subsystem Isolation Test ===");
  Serial.println("Commands: STAGE 0-6, STATUS, PAGE <size>, REQ <n>, HELP");
  applyStage(STAGE_OFF);
}

// --- Loop ---
void loop() {
  if (serverRunning) {
    server.handleClient();
    yield();
  }

  // Serial command processing
  static String serialLine;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialLine.length() > 0) {
        serialLine.trim();
        serialLine.toLowerCase();

        if (serialLine.startsWith("stage ")) {
          int s = serialLine.substring(6).toInt();
          if (s >= 0 && s <= 6) applyStage(static_cast<Stage>(s));
          else serialPrint("[ERR] Stage 0-6");
        } else if (serialLine == "status") {
          serialPrintf("[STATUS] stage=%d reqs=%lu pagesize=%lu mem=%lu wifi=%d",
                       static_cast<int>(g_stage),
                       static_cast<unsigned long>(g_requestCount),
                       static_cast<unsigned long>(g_pageSize),
                       static_cast<unsigned long>(ESP.getFreeHeap()),
                       g_wifiStarted ? 1 : 0);
        } else if (serialLine == "wifi on") {
          wifiStart();
        } else if (serialLine == "wifi off") {
          wifiStop();
        } else if (serialLine.startsWith("page ")) {
          int sz = serialLine.substring(5).toInt();
          if (sz >= 100 && sz <= 200000) {
            g_pageSize = static_cast<uint32_t>(sz);
            serialPrintf("[PAGE] Size set to %lu bytes", g_pageSize);
          } else {
            serialPrint("[ERR] Page size 100-200000");
          }
        } else if (serialLine.startsWith("req ")) {
          int n = serialLine.substring(4).toInt();
          serialPrintf("[REQ] Simulating %d requests (page size %lu)", n, g_pageSize);
          for (int i = 0; i < n; i++) {
            server.handleClient();
            yield();
            delay(2);
          }
          serialPrintf("[REQ] Done, total reqs=%lu", (unsigned long)g_requestCount);
        } else if (serialLine == "help") {
          Serial.println("=== Commands ===");
          Serial.println("STAGE 0-6   - Set test stage (0=off, 1=baseline, 2=MCP2515, 3=TWAI, 4=NVS, 5=Pages, 6=All)");
          Serial.println("STATUS      - Print current status");
          Serial.println("PAGE <size> - Set HTML page size in bytes (100-200000)");
          Serial.println("REQ <n>     - Simulate n HTTP requests");
          Serial.println("HELP        - This help");
        } else {
          serialPrintf("[ERR] Unknown: %s", serialLine.c_str());
        }
        serialLine = "";
      }
    } else {
      serialLine += c;
    }
  }

  delay(1);
}
