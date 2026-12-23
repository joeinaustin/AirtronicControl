// MCP2515 Loopback Test — old wiring, 500k bus
// Uses the same wiring that worked on the 500k heater bus:
//   CS=10, INT=1, SCK=4, MISO=5, MOSI=6, MCP 8 MHz, 500 kbps
// Serial commands (newline-terminated):
//   HELP, STATUS, LOOPBACK (run MCP2515 internal loopback test)
// Web:
//   GET  /            — status page with loopback button
//   POST /api/action?cmd=loopback — run loopback test, returns PASS/FAIL text

#include <Arduino.h>
#include <SPI.h>
#include <mcp2515.h>
#include <WiFi.h>
#include <WebServer.h>

#ifndef WIFI_SSID
#define WIFI_SSID "MCP_Loopback_Test"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "mcp12345"
#endif

#ifndef CAN_CS_PIN
#define CAN_CS_PIN 10
#endif
#ifndef CAN_INT_PIN
#define CAN_INT_PIN 1
#endif
#ifndef CAN_SCK_PIN
#define CAN_SCK_PIN 4
#endif
#ifndef CAN_MISO_PIN
#define CAN_MISO_PIN 5
#endif
#ifndef CAN_MOSI_PIN
#define CAN_MOSI_PIN 6
#endif
#ifndef CAN_CRYSTAL
#define CAN_CRYSTAL MCP_8MHZ
#endif

static MCP2515 can(CAN_CS_PIN, 10000000, &SPI);
static WebServer server(80);

static bool g_canReady = false;
static uint32_t g_lastLoopbackMs = 0;
static bool g_lastLoopbackOk = false;
static char g_lastLoopbackDetail[128] = "";

const char* errorName(MCP2515::ERROR e) {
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

uint8_t readMcp2515Register(uint8_t address) {
  SPI.beginTransaction(SPISettings(10000000, MSBFIRST, SPI_MODE0));
  digitalWrite(CAN_CS_PIN, LOW);
  SPI.transfer(0x03);
  SPI.transfer(address);
  uint8_t value = SPI.transfer(0x00);
  digitalWrite(CAN_CS_PIN, HIGH);
  SPI.endTransaction();
  return value;
}

bool initMcp() {
  pinMode(CAN_CS_PIN, OUTPUT);
  digitalWrite(CAN_CS_PIN, HIGH);
  pinMode(CAN_INT_PIN, INPUT_PULLUP);
  SPI.begin(CAN_SCK_PIN, CAN_MISO_PIN, CAN_MOSI_PIN, CAN_CS_PIN);

  MCP2515::ERROR r = MCP2515::ERROR_FAIL;
  for (int attempt = 1; attempt <= 10 && r != MCP2515::ERROR_OK; attempt++) {
    const char* step = "reset";
    r = can.reset();
    if (r == MCP2515::ERROR_OK) { step = "setBitrate"; r = can.setBitrate(CAN_500KBPS, CAN_CRYSTAL); }
    if (r == MCP2515::ERROR_OK) {
      step = "setNormalOneShotMode";
      MCP2515::ERROR lib = can.setNormalOneShotMode();
      uint8_t canctrl = readMcp2515Register(0x0F);
      uint8_t canstat = readMcp2515Register(0x0E);
      Serial.printf("MCP2515 attempt %d: CANCTRL=0x%02X CANSTAT=0x%02X lib=%s\n",
                    attempt, canctrl, canstat, errorName(lib));
      if ((canctrl & 0xE8) != 0x08 || (canstat & 0xE0) != 0) r = MCP2515::ERROR_FAIL;
    }
    if (r != MCP2515::ERROR_OK) {
      Serial.printf("CAN init attempt %d failed at %s: %s\n", attempt, step, errorName(r));
      delay(300);
    }
  }
  if (r != MCP2515::ERROR_OK) {
    Serial.println("CAN init failed after 10 attempts.");
    return false;
  }
  Serial.println("MCP2515 ready.");
  return true;
}

bool runLoopback() {
  if (!g_canReady) {
    snprintf(g_lastLoopbackDetail, sizeof(g_lastLoopbackDetail), "MCP not ready");
    return false;
  }

  MCP2515::ERROR mr = can.setLoopbackMode();
  if (mr != MCP2515::ERROR_OK) {
    snprintf(g_lastLoopbackDetail, sizeof(g_lastLoopbackDetail), "setLoopbackMode=%s", errorName(mr));
    return false;
  }
  delay(5);

  can_frame tx = {};
  tx.can_id = 0x123;
  tx.can_dlc = 4;
  tx.data[0] = 0xDE; tx.data[1] = 0xAD; tx.data[2] = 0xBE; tx.data[3] = 0xEF;

  MCP2515::ERROR sr = can.sendMessage(&tx);
  delay(10);

  can_frame rx = {};
  MCP2515::ERROR rr = can.readMessage(&rx);

  can.setNormalOneShotMode();

  bool ok = (sr == MCP2515::ERROR_OK) && (rr == MCP2515::ERROR_OK) &&
            (rx.can_id == tx.can_id) && (rx.can_dlc == tx.can_dlc) &&
            (rx.data[0] == tx.data[0]) && (rx.data[1] == tx.data[1]) &&
            (rx.data[2] == tx.data[2]) && (rx.data[3] == tx.data[3]);

  snprintf(g_lastLoopbackDetail, sizeof(g_lastLoopbackDetail),
           "send=%s recv=%s id=0x%03X dlc=%d data=%02X%02X%02X%02X",
           errorName(sr), errorName(rr), rx.can_id, rx.can_dlc,
           rx.data[0], rx.data[1], rx.data[2], rx.data[3]);

  g_lastLoopbackOk = ok;
  g_lastLoopbackMs = millis();
  return ok;
}

String statusJson() {
  char buf[256];
  snprintf(buf, sizeof(buf),
    "{\"canReady\":%s,\"loopbackOk\":%s,\"loopbackDetail\":\"%s\",\"lastLoopbackMs\":%lu}",
    g_canReady ? "true" : "false",
    g_lastLoopbackOk ? "true" : "false",
    g_lastLoopbackDetail,
    g_lastLoopbackMs);
  return String(buf);
}

void handleRoot() {
  String html = R"rawliteral(
<!DOCTYPE html>
<html>
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>MCP2515 Loopback Test</title>
<style>body{font-family:system-ui,sans-serif;background:#111827;color:#f3f4f6;padding:20px}button{border:0;border-radius:8px;padding:14px 24px;font-size:16px;cursor:pointer}button:active{transform:scale(0.97)}.btn{background:#4f46e5;color:#fff}.result{padding:10px;border-radius:8px;margin-top:10px;font-weight:700}.ok{background:#065f46;color:#a7f3d0}.bad{background:#7f1d1d;color:#fecaca}.none{background:#374151;color:#9ca3af}pre{background:#1f2937;padding:10px;border-radius:8px;overflow:auto}</style></head>
<body>
<h2>MCP2515 Loopback Test</h2>
<p>Old wiring: CS=10 INT=1 SCK=4 MISO=5 MOSI=6, MCP 8 MHz, 500 kbps.</p>
<button class="btn" onclick="runLoopback()">Run Loopback Test</button>
<div id="result" class="result none">No test run yet.</div>
<pre id="detail">-</pre>
<script>
async function runLoopback(){
  const res=document.getElementById('result');
  const det=document.getElementById('detail');
  res.className='result none'; res.textContent='Running...'; det.textContent='';
  try{
    const r=await fetch('/api/action?cmd=loopback',{method:'POST'});
    const t=await r.text();
    det.textContent=t;
    const ok=t.includes('PASS');
    res.className='result '+(ok?'ok':'bad');
    res.textContent=ok?'PASS':'FAIL';
  }catch(e){res.className='result bad';res.textContent='ERROR';det.textContent=String(e);}
}
async function refresh(){
  try{
    const r=await fetch('/api/status',{cache:'no-store'});
    const s=await r.json();
    document.getElementById('result').textContent=s.loopbackOk==='true'?'Last: PASS':'Last: FAIL';
    document.getElementById('result').className='result '+(s.loopbackOk==='true'?'ok':'bad');
    document.getElementById('detail').textContent=s.loopbackDetail||'-';
  }catch(e){}
}
setInterval(refresh,2000);refresh();
</script>
</body>
</html>
)rawliteral";
  server.send(200, "text/html", html);
}

void handleStatus() {
  server.send(200, "application/json", statusJson());
}

void handleAction() {
  String cmd = server.arg("cmd");
  if (cmd == "loopback") {
    bool ok = runLoopback();
    server.send(200, "text/plain", ok ? "PASS" : "FAIL");
    return;
  }
  server.send(400, "text/plain", "Unknown cmd");
}

void handleSerialCmd(const char* line) {
  String s(line);
  s.toLowerCase();
  s.trim();
  if (s == "help" || s == "h") {
    Serial.println("Commands: HELP, STATUS, LOOPBACK");
    return;
  }
  if (s == "status") {
    Serial.println(statusJson());
    return;
  }
  if (s == "loopback") {
    bool ok = runLoopback();
    Serial.printf("[LOOPBACK] %s — %s\n", ok ? "PASS" : "FAIL", g_lastLoopbackDetail);
    Serial.println(ok ? "[SERIAL] ok=1" : "[SERIAL] ok=0");
    return;
  }
  Serial.println("Unknown command. Type HELP.");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("MCP2515 Loopback Test — old wiring, 500k bus");
  Serial.println("Type HELP for commands.");

  g_canReady = initMcp();

  WiFi.mode(WIFI_AP);
  WiFi.softAP(WIFI_SSID, WIFI_PASS);
  delay(100);

  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/action", HTTP_POST, handleAction);
  server.begin();
  Serial.printf("Web server at http://%s/ (SSID: %s)\n", WiFi.softAPIP().toString().c_str(), WIFI_SSID);
}

void loop() {
  server.handleClient();

  if (Serial.available()) {
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.length() > 0) {
      handleSerialCmd(line.c_str());
    }
  }
}
