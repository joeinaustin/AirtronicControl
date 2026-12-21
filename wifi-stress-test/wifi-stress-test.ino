/*
 * WiFi Stress Test — Page Size Variant
 * Serves progressively larger HTML pages to isolate crash cause.
 * Fully serial-controlled. COM19 @ 115200.
 */

#include <WiFi.h>
#include <WebServer.h>

// --- Config ---
static const char* AP_SSID = "KiloBridge-Stress";
static const char* AP_PASS = "abcdefgh";
static const uint16_t HTTP_PORT = 80;

// --- Stage control ---
enum Stage {
  STAGE_OFF = 0,
  STAGE_AP_ONLY,
  STAGE_SERVER_IDLE,
  STAGE_SERVER_HANDLE,
  STAGE_STATUS_POLL,
  STAGE_FULL,
};

static Stage g_stage = STAGE_OFF;
static WebServer server(HTTP_PORT);
static uint32_t g_lastStatusMs = 0;
static uint32_t g_requestCount = 0;
static uint32_t g_pageSize = 1024;  // default 1KB
static bool g_wifiStarted = false;
static bool serverRunning = false;

void serialPrint(const char* msg) { Serial.println(msg); }
void serialPrintf(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  char buf[256];
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  Serial.println(buf);
}

// --- Content pool for realistic large pages ---
static const char* kParagraphs[] = {
  "The EsparWebController bridges legacy 250k and 500k CAN buses to a modern web interface, exposing live telemetry, actuator commands, and diagnostic counters to any browser on the local network.",
  "Sensor readings are sampled at fixed intervals and filtered to remove transient spikes before being formatted for display, ensuring stable values even when a bus momentarily drops frames.",
  "Actuator commands are validated against safety limits and rate limits before being queued for transmission, with every rejection logged and surfaced in the diagnostics panel.",
  "The firmware supports multiple CAN controller configurations, including external transceivers with level shifting and direct-attached TWAI instances, selected at compile time or at runtime.",
  "WebSocket-style polling keeps the interface responsive while the main loop continues to service CAN reception, serial commands, and periodic housekeeping tasks.",
  "Memory is managed carefully: static buffers hold the most frequently rendered payloads, and dynamic allocations are minimized during request handling to avoid fragmentation under load.",
  "Error handling covers bus off conditions, frame overflow, checksum failures, and invalid command parameters, each with a distinct recovery strategy and a clear user-facing message.",
  "Logging can be enabled at runtime to capture detailed diagnostics without affecting normal operation, and the log buffer is flushed asynchronously to preserve real-time timing.",
  "Configuration is stored in non-volatile memory with versioning, so firmware updates preserve user settings and automatically migrate older schemas when needed.",
  "The system is designed to run continuously for long periods, with watchdog protection and graceful recovery from network, bus, or storage anomalies.",
  "Frame timing is monitored per bus, and any interval outside the expected window raises a flag that can be correlated with transceiver or wiring faults.",
  "Signal decoding uses lookup tables generated from the vehicle database, with fallback to raw values when a signal is not yet calibrated for the current variant.",
  "The user interface adapts to narrow screens while preserving the full data set, collapsing dense tables into stacked card layouts only when space is constrained.",
  "Periodic maintenance tasks run between polls, including watchdog kicks, log rotation, and cache invalidation, so long uptimes do not accumulate hidden overhead.",
  "Authentication can be layered on top of the AP interface, with session tokens issued per browser connection and refreshed automatically while the page remains active.",
  "Telemetry history is capped to a fixed ring buffer per bus, keeping memory bounded even if the client leaves the page open indefinitely.",
  "Every command echo includes a correlation identifier, making it possible to trace a single action from the UI through serial logs to the bus frames.",
  "Power consumption is estimated from board current and duty cycle, with low-power modes available when the web interface is not actively polled.",
  "Firmware updates are validated against a checksum before application, and a rollback path exists if the new image fails its first self-test.",
  "The documentation set covers wiring, pin mapping, bus rates, and known limitations so field technicians can troubleshoot without guessing."
};

static const char* kTableHeaders[] = { "Timestamp", "Bus", "ID", "DLC", "Direction", "Status", "Value" };

// --- Generate page of given size ---
String buildPage(uint32_t size) {
  String page;
  page.reserve(size + 1024);

  page += F("<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>");
  page += F("<meta name='viewport' content='width=device-width,initial-scale=1'>");
  page += F("<title>WiFi Stress Test - Large Page</title><style>");
  page += F("body{font-family:system-ui,Segoe UI,Arial,sans-serif;margin:0;background:#0f172a;color:#e2e8f0;}");
  page += F("header{background:#1e293b;padding:18px 24px;border-bottom:3px solid #6366f1;}");
  page += F("header h1{margin:0;font-size:22px;} header p{margin:4px 0 0;color:#94a3b8;font-size:13px;}");
  page += F("nav{display:flex;gap:8px;padding:12px 24px;background:#111c33;flex-wrap:wrap;}");
  page += F("nav a{color:#c7d2fe;text-decoration:none;font-size:14px;padding:6px 12px;border-radius:6px;background:#1e293b;}");
  page += F("nav a:hover{background:#312e81;}");
  page += F("main{padding:20px 24px;max-width:1200px;margin:0 auto;}");
  page += F("section{background:#1e293b;border:1px solid #334155;border-radius:10px;padding:16px 18px;margin:0 0 18px;}");
  page += F("h2{margin:0 0 10px;font-size:18px;color:#a5b4fc;} h3{margin:16px 0 8px;font-size:15px;color:#c7d2fe;}");
  page += F("p{line-height:1.55;margin:8px 0;font-size:14px;}");
  page += F("table{width:100%;border-collapse:collapse;font-size:13px;margin:10px 0;}");
  page += F("th,td{padding:7px 10px;border-bottom:1px solid #334155;text-align:left;}");
  page += F("th{background:#0f172a;color:#93c5fd;position:sticky;top:0;}");
  page += F("tr:nth-child(even){background:#1b2740;}");
  page += F(".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(220px,1fr));gap:12px;}");
  page += F(".card{background:#0f172a;border:1px solid #334155;border-radius:8px;padding:12px;}");
  page += F(".card .label{color:#94a3b8;font-size:12px;text-transform:uppercase;letter-spacing:.5px;}");
  page += F(".card .value{font-size:20px;font-weight:700;color:#fbbf24;margin-top:4px;}");
  page += F("ul{margin:8px 0 8px 18px;padding:0;} li{margin:4px 0;font-size:14px;}");
  page += F("footer{padding:18px 24px;text-align:center;color:#64748b;font-size:12px;border-top:1px solid #1e293b;margin-top:20px;}");
  page += F("</style></head><body>");

  page += F("<header><h1>WiFi Stress Test &mdash; Large Page</h1>");
  page += F("<p>Serial-controlled page size. Current target: "); page += String(size); page += F(" bytes</p></header>");

  uint32_t target = size;
  uint32_t level = 1;
  if (target >= 100000) level = 3;
  else if (target >= 30000) level = 2;

  int sections = 4 + (int)level * 3;
  int rowsPerTable = 12 + (int)level * 10;
  int parasPerSection = 2 + (int)level * 2;
  int navItems = 6 + (int)level * 4;

  page += F("<nav>");
  for (int i = 1; i <= navItems; i++) {
    page += F("<a href='#s"); page += String(i); page += F("'>Section "); page += String(i); page += F("</a>");
  }
  page += F("</nav>");

  page += F("<main>");

  page += F("<section><h2>System Status</h2><div class='grid'>");
  const char* labels[] = { "Heap Free", "Requests", "Page Size", "Stage", "Uptime", "WiFi", "HTTP", "CAN RX", "CAN TX", "MCP", "Level", "Complexity" };
  const char* values[] = { "253348", "47", "200000", "5", "00:12:34", "AP Up", "Listening", "0", "0", "MONITOR", "1", "High" };
  for (int i = 0; i < 12; i++) {
    page += F("<div class='card'><div class='label'>"); page += labels[i];
    page += F("</div><div class='value'>"); page += values[i]; page += F("</div></div>");
  }
  page += F("</div></section>");

  for (int s = 1; s <= sections; s++) {
    page += F("<section id='s"); page += String(s); page += F("'><h2>Section "); page += String(s); page += F(" <small>(level "); page += String(level); page += F(")</small></h2>");
    for (int p = 0; p < parasPerSection; p++) {
      int idx = (s * 7 + p * 3) % (sizeof(kParagraphs) / sizeof(kParagraphs[0]));
      page += F("<p>"); page += kParagraphs[idx]; page += F("</p>");
    }
    page += F("<h3>Key Points</h3><ul>");
    for (int i = 0; i < 4 + level * 2; i++) {
      page += F("<li>Item "); page += String(s * 10 + i);
      page += F(" in section "); page += String(s); page += F(" with descriptive filler text to lengthen the document naturally.</li>");
    }
    page += F("</ul>");
    page += F("<h3>Sample Data</h3><table><thead><tr>");
    for (const char* h : kTableHeaders) { page += F("<th>"); page += h; page += F("</th>"); }
    page += F("<th>Checksum</th><th>Age</th></tr></thead><tbody>");
    for (int r = 0; r < rowsPerTable; r++) {
      page += F("<tr><td>"); page += String(1700000000 + r * 3); page += F("</td><td>"); page += (r % 2 ? "250K" : "500K");
      page += F("</td><td>0x"); page += String(0x100 + r * 7, HEX); page += F("</td><td>"); page += String(r % 8);
      page += F("</td><td>"); page += (r % 3 ? "RX" : "TX"); page += F("</td><td>"); page += (r % 5 ? "OK" : "WARN");
      page += F("</td><td>0x"); page += String(0xA000 + r * 37, HEX); page += F("</td><td>0x"); page += String(r * 2654435761u, HEX);
      page += F("</td><td>"); page += String(r % 100); page += F("s</td></tr>");
    }
    page += F("</tbody></table>");

    // Nested card grid that grows with level
    page += F("<div class='grid'>");
    for (int c = 0; c < 3 + level; c++) {
      page += F("<div class='card'><div class='label'>Nested "); page += String(c); page += F("</div>");
      page += F("<div class='value'>"); page += String(s * 100 + c); page += F("</div>");
      page += F("<div style='font-size:12px;color:#94a3b8;margin-top:6px;'>Detail line "); page += String(c); page += F(" for card "); page += String(c); page += F("</div></div>");
    }
    page += F("</div></section>");
  }

  // Inline script that grows with level
  page += F("<script>");
  page += F("var stress={level:"); page += String(level);
  page += F(",sections:"); page += String(sections);
  page += F(",rows:"); page += String(rowsPerTable);
  page += F(",generated:"); page += String(millis());
  page += F("};function bump(){stress.sections++;document.getElementById('probe').textContent=stress.sections;}</script>");
  page += F("<div id='probe' style='display:none'>0</div>");

  page += F("<section><h2>Filler Content</h2>");
  page += F("<p>This section exists to inflate the response size for stress testing. It contains repeated, semantically neutral text so the server can serve arbitrarily large pages without special handling.</p>");
  const char* filler = "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur. Excepteur sint occaecat cupidatat non proident, sunt in culpa qui officia deserunt mollit anim id est laborum. ";
  while (page.length() < target) page += filler;
  page += F("</section>");

  page += F("</main><footer>WiFi Stress Test &mdash; served by ESP32 WebServer. Page size requested: ");
  page += String(size);
  page += F(" bytes. Complexity level: "); page += String(level);
  page += F("</footer></body></html>");
  return page;
}

void handleRoot() {
  g_requestCount++;
  String page = buildPage(g_pageSize);
  server.send(200, "text/html", page);
}

void handleStatus() {
  g_requestCount++;
  char json[128];
  snprintf(json, sizeof(json),
           "{\"stage\":%d,\"reqs\":%lu,\"wifi\":%d,\"pagesize\":%lu,\"mem\":%lu}",
           static_cast<int>(g_stage), static_cast<unsigned long>(g_requestCount),
           g_wifiStarted ? 1 : 0,
           static_cast<unsigned long>(g_pageSize),
           static_cast<unsigned long>(ESP.getFreeHeap()));
  server.send(200, "application/json", json);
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
    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/status", HTTP_GET, handleStatus);
    server.begin();
    serverRunning = true;
    serialPrintf("[HTTP] Server on port %d", HTTP_PORT);
  }
}

// --- Stage handlers ---
void applyStage(Stage s) {
  g_stage = s;
  serialPrintf("[STAGE] -> %d", static_cast<int>(s));

  switch (s) {
    case STAGE_OFF:
      wifiStop();
      break;
    case STAGE_AP_ONLY:
      wifiStart();
      break;
    case STAGE_SERVER_IDLE:
      wifiStart();
      ensureServer();
      break;
    case STAGE_SERVER_HANDLE:
      wifiStart();
      ensureServer();
      break;
    case STAGE_STATUS_POLL:
      wifiStart();
      ensureServer();
      break;
    case STAGE_FULL:
      wifiStart();
      ensureServer();
      break;
  }
}

// --- Setup ---
void setup() {
  Serial.begin(115200);
  while (!Serial) { delay(10); }
  Serial.println("=== WiFi Stress Test (Page Size) ===");
  Serial.println("Commands: STAGE 0-5, STATUS, WIFI ON/OFF, PAGE <size>, REQ <n>");
  applyStage(STAGE_OFF);
}

// --- Loop ---
void loop() {
  if (serverRunning) {
    server.handleClient();
    yield();
  }

  if ((g_stage == STAGE_STATUS_POLL || g_stage == STAGE_FULL) &&
      (millis() - g_lastStatusMs >= 1000)) {
    g_lastStatusMs = millis();
    serialPrintf("[STATUS] stage=%d reqs=%lu pagesize=%lu mem=%lu",
                 static_cast<int>(g_stage),
                 static_cast<unsigned long>(g_requestCount),
                 static_cast<unsigned long>(g_pageSize),
                 static_cast<unsigned long>(ESP.getFreeHeap()));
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
          if (s >= 0 && s <= 5) applyStage(static_cast<Stage>(s));
          else serialPrint("[ERR] Stage 0-5");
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
            delay(5);
          }
        } else if (serialLine.startsWith("grow ")) {
          // Progressive page-size ramp: GROW <start> <end> <step> <delay_ms>
          int parts[4] = {0,0,0,0};
          int pi = 0;
          for (int i = 5; i < serialLine.length(); i++) {
            char ch = serialLine.charAt(i);
            if (ch == ' ' || ch == ',') { if (pi < 3) pi++; }
            else if (pi < 4 && ch >= '0' && ch <= '9') { parts[pi] = parts[pi] * 10 + (ch - '0'); }
          }
          int start = parts[0], end = parts[1], step = parts[2], delayMs = parts[3];
          if (start >= 100 && end <= 200000 && step > 0 && start <= end) {
            serialPrintf("[GROW] Ramping %d -> %d step %d delay %dms", start, end, step, delayMs);
            for (uint32_t sz = start; sz <= end; sz += step) {
              g_pageSize = sz;
              server.handleClient();
              yield();
              serialPrintf("[GROW] size=%lu reqs=%lu mem=%lu", (unsigned long)sz, (unsigned long)g_requestCount, (unsigned long)ESP.getFreeHeap());
              delay(delayMs);
            }
          } else {
            serialPrint("[ERR] GROW <start> <end> <step> <delay_ms> (100-200000)");
          }
        } else if (serialLine == "help") {
          Serial.println("=== Commands ===");
          Serial.println("STAGE 0-5   - Set test stage");
          Serial.println("STATUS      - Print current status");
          Serial.println("WIFI ON/OFF - Toggle WiFi AP");
          Serial.println("PAGE <size> - Set HTML page size in bytes (100-200000)");
          Serial.println("GROW <s> <e> <st> <d> - Progressive page ramp, simulate req at each size");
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
