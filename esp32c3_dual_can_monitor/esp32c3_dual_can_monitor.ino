/*
 * ESP32-C3 Dual CAN Bus Monitor
 * -----------------------------------------------------------------------------
 *  - Two MCP2515 SPI CAN modules on one shared SPI bus (separate CS + INT pins)
 *  - CAN 1 @ 250 kbps, CAN 2 @ 500 kbps (listen-only by default, so it is silent)
 *  - ESP32-C3 runs its own WiFi access point and serves a web page at
 *        http://192.168.4.1/
 *  - Page shows two columns (one per bus): ID, DLC, data bytes, count, period
 *
 * Library needed (Arduino Library Manager):  "ACAN2515" by Pierre Molinaro
 *   (https://github.com/pierremolinaro/acan2515)
 * Board: ESP32C3 Dev Module (arduino-esp32 core 3.x)
 *   Tools -> USB CDC On Boot: Enabled   (only needed if you want Serial output)
 *
 * WIRING (shared SPI, 3.3 V logic from the C3):
 *   C3 GPIO4  -> SCK  (both modules)
 *   C3 GPIO5  <- MISO (both modules)   <-- level-shift/divide if module is 5 V!
 *   C3 GPIO6  -> MOSI (both modules)
 *   C3 GPIO7  -> CS   module 1 (CAN 1, 250k)
 *   C3 GPIO10 -> CS   module 2 (CAN 2, 500k)
 *   C3 GPIO0  <- INT  module 1             <-- level-shift/divide if module is 5 V!
 *   C3 GPIO1  <- INT  module 2             <-- level-shift/divide if module is 5 V!
 *   VCC/GND   -> per your modules (most blue MCP2515/TJA1050 boards want 5 V)
 *   CANH/CANL -> the respective CAN bus
 */

#include <WiFi.h>
#include <WebServer.h>
#include <SPI.h>
#include <ACAN2515.h>

// ------------------------------ configuration --------------------------------
#define AP_SSID        "CAN-Monitor"
#define AP_PASS        "canmonitor"     // must be >= 8 characters

#define CAN_CRYSTAL_HZ 8000000UL        // most blue MCP2515 boards = 8 MHz; some = 16 MHz (16000000UL)
#define RX_QUEUE_SIZE  128              // ACAN2515 software receive queue per bus (frames)
#define LISTEN_ONLY    1                // 1 = never ACK/transmit (safe sniffing), 0 = normal mode
#define MAX_IDS        200              // max unique IDs tracked per bus

static const uint8_t PIN_SCK  = 4;
static const uint8_t PIN_MISO = 5;
static const uint8_t PIN_MOSI = 6;
static const uint8_t PIN_CS[2]  = {7, 10};
static const uint8_t PIN_INT[2] = {0, 1};

static const uint32_t  BUS_BPS[2]   = {250000UL, 500000UL};
static const uint16_t  BUS_KBPS[2]  = {250, 500};
// -----------------------------------------------------------------------------

ACAN2515 can0(PIN_CS[0], SPI, PIN_INT[0]);
ACAN2515 can1(PIN_CS[1], SPI, PIN_INT[1]);
ACAN2515* can[2] = {&can0, &can1};

struct Entry {
  uint32_t id;
  bool     ext;
  bool     rtr;
  uint8_t  dlc;
  uint8_t  data[8];
  uint32_t count;
  uint32_t lastMs;
  uint32_t periodMs;
};

struct BusState {
  Entry    e[MAX_IDS];
  uint16_t n;
  uint32_t total;
  uint32_t full;    // frames ignored because the ID table was full
  bool     ok;      // controller initialised
};

static BusState bus[2];
static SemaphoreHandle_t mtx;
static WebServer server(80);

// ------------------------------- web page ------------------------------------
static const char INDEX_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>CAN Monitor</title>
<style>
:root{--bg:#0f1419;--panel:#171e26;--line:#26303b;--fg:#d7e0ea;--dim:#7d8b99;--acc:#4cc2ff;--hot:#ffb84c;--ok:#3ddc84;--bad:#ff5c5c}
*{box-sizing:border-box}
html,body{height:100%;margin:0}
body{background:var(--bg);color:var(--fg);font:14px/1.35 system-ui,sans-serif;display:flex;flex-direction:column}
header{display:flex;gap:12px;align-items:center;padding:10px 14px;border-bottom:1px solid var(--line)}
header h1{font-size:16px;margin:0;flex:1}
button{background:var(--panel);color:var(--fg);border:1px solid var(--line);border-radius:6px;padding:6px 12px;font:inherit;cursor:pointer}
button:hover{border-color:var(--acc)}
button.on{background:var(--hot);color:#000;border-color:var(--hot)}
#conn{width:10px;height:10px;border-radius:50%;background:var(--bad)}
#conn.up{background:var(--ok)}
main{flex:1;min-height:0;display:grid;grid-template-columns:1fr 1fr;gap:10px;padding:10px}
@media(max-width:800px){main{grid-template-columns:1fr;grid-auto-rows:minmax(0,1fr)}}
section{background:var(--panel);border:1px solid var(--line);border-radius:8px;display:flex;flex-direction:column;min-height:0}
section h2{margin:0;padding:8px 12px;font-size:15px;display:flex;gap:10px;align-items:baseline;border-bottom:1px solid var(--line)}
section h2 small{color:var(--dim);font-weight:400;font-size:12px}
section h2 .warn{color:var(--bad);font-size:12px}
.wrap{overflow:auto;flex:1;min-height:0}
table{border-collapse:collapse;width:100%;font-family:ui-monospace,Menlo,Consolas,monospace;font-size:13px}
th,td{padding:3px 10px;text-align:left;white-space:nowrap}
th{position:sticky;top:0;background:#1d2630;color:var(--dim);font-weight:600;font-size:12px}
tbody tr:nth-child(even){background:#1b232c}
td:nth-child(1){color:var(--acc)}
td:nth-child(2),td:nth-child(4),td:nth-child(5){color:var(--dim);text-align:right}
th:nth-child(2),th:nth-child(4),th:nth-child(5){text-align:right}
td b{font-weight:400}
td b.c{color:#000;background:var(--hot);border-radius:2px}
tr.old{opacity:.4}
</style></head><body>
<header>
  <h1>CAN Bus Monitor</h1>
  <span id="conn" title="connection"></span>
  <button id="pause">Pause</button>
  <button id="clear">Clear</button>
</header>
<main>
  <section><h2><span id="t0">CAN 1</span><small id="s0"></small><span class="warn" id="w0"></span></h2>
    <div class="wrap"><table><thead><tr><th>ID</th><th>DLC</th><th>Data</th><th>Count</th><th>Period ms</th></tr></thead><tbody id="b0"></tbody></table></div></section>
  <section><h2><span id="t1">CAN 2</span><small id="s1"></small><span class="warn" id="w1"></span></h2>
    <div class="wrap"><table><thead><tr><th>ID</th><th>DLC</th><th>Data</th><th>Count</th><th>Period ms</th></tr></thead><tbody id="b1"></tbody></table></div></section>
</main>
<script>
let paused=false, prev=[{},{}], lastTot=[0,0], lastT=0;
const $=id=>document.getElementById(id);
const fmtId=(id,ext)=>'0x'+id.toString(16).toUpperCase().padStart(ext?8:3,'0');

function render(d){
  const now=Date.now(), dt=lastT?(now-lastT)/1000:0;
  d.b.forEach((b,i)=>{
    $('t'+i).textContent='CAN '+(i+1)+' \u2013 '+b.k+' kbps';
    if(!b.ok){
      $('s'+i).textContent='';
      $('w'+i).textContent='controller not detected';
      $('b'+i).innerHTML='';
      return;
    }
    const fps=dt>0?Math.max(0,Math.round((b.tot-lastTot[i])/dt)):0;
    lastTot[i]=b.tot;
    $('s'+i).textContent=b.tot+' frames \u00b7 '+fps+' fps \u00b7 '+b.m.length+' IDs';
    let w='';
    if(b.qs && b.pk>=b.qs) w+='\u26a0 RX queue filled (frames may be lost) ';
    if(b.full) w+='\u26a0 ID table full ('+b.full+' dropped)';
    $('w'+i).textContent=w;

    const rows=b.m.slice().sort((x,y)=>x[0]-y[0]);
    let html='';
    for(const m of rows){
      const id=m[0], fl=m[1], dlc=m[2], hex=m[3], cnt=m[4], per=m[5], age=m[6];
      const ext=fl&1, rtr=fl&2, key=fl+':'+id;
      const bytes=hex.match(/.{2}/g)||[];
      let st=prev[i][key];
      if(!st){ st={chg:[0,0,0,0,0,0,0,0],bytes:bytes}; prev[i][key]=st; }
      else { bytes.forEach((v,j)=>{ if(st.bytes[j]!==v) st.chg[j]=now; }); st.bytes=bytes; }
      const data=rtr?'<i>RTR</i>':bytes.map((v,j)=>'<b class="'+(now-st.chg[j]<1200?'c':'')+'">'+v+'</b>').join(' ');
      html+='<tr'+(age>3000?' class="old"':'')+'><td>'+fmtId(id,ext)+'</td><td>'+dlc+'</td><td>'+data+'</td><td>'+cnt+'</td><td>'+per+'</td></tr>';
    }
    $('b'+i).innerHTML=html;
  });
  lastT=now;
}

async function poll(){
  if(!paused){
    try{
      const r=await fetch('/data',{cache:'no-store'});
      render(await r.json());
      $('conn').className='up';
    }catch(e){ $('conn').className=''; }
  }
  setTimeout(poll,250);
}
$('pause').onclick=function(){ paused=!paused; this.classList.toggle('on',paused); this.textContent=paused?'Resume':'Pause'; };
$('clear').onclick=async()=>{ try{await fetch('/clear');}catch(e){} prev=[{},{}]; lastTot=[0,0]; lastT=0; };
poll();
</script></body></html>)HTML";

// --------------------------- frame storage -----------------------------------
static void storeFrame(uint8_t b, const CANMessage& f) {
  const bool ext = f.ext;
  const bool rtr = f.rtr;
  const uint32_t id = f.id;
  const uint32_t now = millis();

  xSemaphoreTake(mtx, portMAX_DELAY);
  BusState& B = bus[b];
  B.total++;

  Entry* e = nullptr;
  for (uint16_t i = 0; i < B.n; i++) {
    if (B.e[i].id == id && B.e[i].ext == ext && B.e[i].rtr == rtr) { e = &B.e[i]; break; }
  }
  if (!e) {
    if (B.n >= MAX_IDS) { B.full++; xSemaphoreGive(mtx); return; }
    e = &B.e[B.n++];
    *e = Entry{};
    e->id = id; e->ext = ext; e->rtr = rtr;
    e->periodMs = 0;
  } else {
    e->periodMs = now - e->lastMs;
  }
  e->lastMs = now;
  e->count++;
  e->dlc = f.len > 8 ? 8 : f.len;
  memset(e->data, 0, 8);
  if (!rtr) memcpy(e->data, f.data, e->dlc);
  xSemaphoreGive(mtx);
}

// ------------------------------ CAN task -------------------------------------
// ACAN2515 services the MCP2515 INT pins itself and fills a software queue per bus.
// This task just drains both queues into the per-ID tables.
static void canTask(void*) {
  CANMessage f;
  for (;;) {
    bool any;
    do {
      any = false;
      for (uint8_t b = 0; b < 2; b++) {
        if (!bus[b].ok) continue;
        if (can[b]->receive(f)) { storeFrame(b, f); any = true; }
      }
    } while (any);
    vTaskDelay(1);
  }
}

// ------------------------------ web handlers ---------------------------------
static void appendBus(String& s, uint8_t b) {
  char tmp[128];
  BusState& B = bus[b];
  const uint32_t now = millis();
  snprintf(tmp, sizeof tmp, "{\"k\":%u,\"ok\":%d,\"tot\":%lu,\"pk\":%u,\"qs\":%u,\"full\":%lu,\"m\":[",
           BUS_KBPS[b], B.ok ? 1 : 0, (unsigned long)B.total,
           B.ok ? (unsigned)can[b]->receiveBufferPeakCount() : 0u,
           B.ok ? (unsigned)can[b]->receiveBufferSize() : 0u,
           (unsigned long)B.full);
  s += tmp;
  for (uint16_t i = 0; i < B.n; i++) {
    const Entry& e = B.e[i];
    if (i) s += ',';
    snprintf(tmp, sizeof tmp, "[%lu,%d,%u,\"", (unsigned long)e.id, (e.ext ? 1 : 0) | (e.rtr ? 2 : 0), e.dlc);
    s += tmp;
    if (!e.rtr) {
      for (uint8_t j = 0; j < e.dlc; j++) { snprintf(tmp, 4, "%02X", e.data[j]); s += tmp; }
    }
    snprintf(tmp, sizeof tmp, "\",%lu,%lu,%lu]", (unsigned long)e.count, (unsigned long)e.periodMs,
             (unsigned long)(now - e.lastMs));
    s += tmp;
  }
  s += "]}";
}

static void handleData() {
  String s;
  s.reserve(30000);
  s = "{\"up\":";
  s += millis();
  s += ",\"b\":[";
  xSemaphoreTake(mtx, portMAX_DELAY);
  appendBus(s, 0);
  s += ',';
  appendBus(s, 1);
  xSemaphoreGive(mtx);
  s += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", s);
}

static void handleClear() {
  xSemaphoreTake(mtx, portMAX_DELAY);
  for (uint8_t b = 0; b < 2; b++) { bus[b].n = 0; bus[b].total = 0; bus[b].full = 0; }
  xSemaphoreGive(mtx);
  server.send(200, "text/plain", "ok");
}

// --------------------------------- setup -------------------------------------
void setup() {
  Serial.begin(115200);
  delay(300);
  mtx = xSemaphoreCreateMutex();

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI);

  for (uint8_t b = 0; b < 2; b++) {
    ACAN2515Settings settings(CAN_CRYSTAL_HZ, BUS_BPS[b]);
    settings.mRequestedMode = LISTEN_ONLY ? ACAN2515Settings::ListenOnlyMode
                                          : ACAN2515Settings::NormalMode;
    settings.mReceiveBufferSize = RX_QUEUE_SIZE;
    const uint16_t err = (b == 0) ? can0.begin(settings, [] { can0.isr(); })
                                  : can1.begin(settings, [] { can1.isr(); });
    bus[b].ok = (err == 0);
    if (err == 0) Serial.printf("CAN%u @ %u kbps: OK\n", b + 1, BUS_KBPS[b]);
    else          Serial.printf("CAN%u @ %u kbps: INIT FAILED, error 0x%04X\n", b + 1, BUS_KBPS[b], err);
  }

  xTaskCreate(canTask, "can", 4096, nullptr, 2, nullptr);

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  // WiFi.setTxPower(WIFI_POWER_8_5dBm);  // uncomment if your C3 board has a poor antenna / won't connect
  Serial.printf("AP \"%s\"  http://%s/\n", AP_SSID, WiFi.softAPIP().toString().c_str());

  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });
  server.on("/data", HTTP_GET, handleData);
  server.on("/clear", HTTP_GET, handleClear);
  server.onNotFound([]() {            // send captive-portal style probes to the page
    server.sendHeader("Location", "http://192.168.4.1/");
    server.send(302, "text/plain", "");
  });
  server.begin();
}

void loop() {
  server.handleClient();
  delay(1);
}