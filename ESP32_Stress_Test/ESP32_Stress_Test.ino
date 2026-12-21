/*
 * ESP32 Storage Stress Test
 * Pushes Flash (NVS/Preferences) and LittleFS to their limits.
 * Serial-controlled: STATUS, NVS FILL, FS FILL, WIPE, REQ <n>, HELP
 * ESP32-S3 SuperMini, 4MB flash, no external PSRAM.
 */

#include <WiFi.h>
#include <Preferences.h>
#include <LittleFS.h>

Preferences prefs;
static uint32_t g_nvsWrites = 0;
static uint32_t g_fsFiles = 0;
static uint32_t g_fsBytes = 0;
static bool g_fsMounted = false;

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
  serialPrintf("MEM heap=%lu psram=%lu", (unsigned long)ESP.getFreeHeap(),
               (unsigned long)ESP.getFreePsram());
}

void printStorage() {
  serialPrintf("NVS writes=%lu", (unsigned long)g_nvsWrites);
  serialPrintf("FS files=%lu bytes=%lu", (unsigned long)g_fsFiles,
               (unsigned long)g_fsBytes);
  serialPrintf("LittleFS total=%lu used=%lu",
               (unsigned long)LittleFS.totalBytes(),
               (unsigned long)LittleFS.usedBytes());
}

void setup() {
  Serial.begin(115200);
  while (!Serial) { delay(10); }
  Serial.println("=== ESP32 Storage Stress Test ===");
  Serial.println("Commands: STATUS, NVS FILL, FS FILL, WIPE, REQ <n>, HELP");

  g_fsMounted = LittleFS.begin(false);
  if (g_fsMounted) {
    Serial.println("[FS] LittleFS mounted");
    printStorage();
  } else {
    Serial.println("[FS] LittleFS mount failed — trying format");
    if (LittleFS.format()) {
      g_fsMounted = LittleFS.begin(true);
      Serial.println(g_fsMounted ? "[FS] Formatted + mounted" : "[FS] Format failed");
    }
  }
  printMem();
}

void loop() {
  static String serialLine;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialLine.length() > 0) {
        serialLine.trim();
        serialLine.toLowerCase();

        if (serialLine == "status") {
          serialPrintf("[STATUS] nvsWrites=%lu fsFiles=%lu fsBytes=%lu",
                       (unsigned long)g_nvsWrites, (unsigned long)g_fsFiles,
                       (unsigned long)g_fsBytes);
          printMem();
          printStorage();
        } else if (serialLine == "nvs fill") {
          prefs.begin("stress", false);
          int i = 0;
          while (true) {
            char key[32];
            snprintf(key, sizeof(key), "key_%06d", i);
            String val;
            val.reserve(256);
            for (int j = 0; j < 256; j++) val += (char)('A' + (j % 26));
            if (!prefs.putString(key, val)) {
              serialPrintf("[NVS] FAILED at key %d, wrote %lu keys", i,
                           (unsigned long)g_nvsWrites);
              break;
            }
            g_nvsWrites++;
            i++;
            if (i % 100 == 0) {
              serialPrintf("[NVS] wrote %lu keys, heap=%lu",
                           (unsigned long)g_nvsWrites,
                           (unsigned long)ESP.getFreeHeap());
            }
          }
          prefs.end();
          printStorage();
        } else if (serialLine == "fs fill") {
          if (!g_fsMounted) {
            serialPrint("[FS] Not mounted");
          } else {
            int i = 0;
            while (true) {
              char path[32];
              snprintf(path, sizeof(path), "/file_%06d.bin", i);
              File f = LittleFS.open(path, "w");
              if (!f) {
                serialPrintf("[FS] FAILED to open %s after %lu files", path,
                             (unsigned long)g_fsFiles);
                break;
              }
              uint8_t buf[512];
              for (int j = 0; j < 512; j++) buf[j] = (uint8_t)(j & 0xFF);
              size_t wrote = f.write(buf, sizeof(buf));
              f.close();
              if (wrote != sizeof(buf)) {
                serialPrintf("[FS] Short write %d at file %d", wrote, i);
                break;
              }
              g_fsFiles++;
              g_fsBytes += wrote;
              i++;
              if (i % 50 == 0) {
                serialPrintf("[FS] wrote %lu files %lu bytes, heap=%lu",
                             (unsigned long)g_fsFiles, (unsigned long)g_fsBytes,
                             (unsigned long)ESP.getFreeHeap());
              }
            }
            printStorage();
          }
        } else if (serialLine == "wipe") {
          prefs.begin("stress", false);
          prefs.clear();
          prefs.end();
          g_nvsWrites = 0;
          if (g_fsMounted) {
            LittleFS.format();
            g_fsFiles = 0;
            g_fsBytes = 0;
          }
          serialPrint("[WIPE] NVS + FS wiped");
          printStorage();
        } else if (serialLine.startsWith("req ")) {
          int n = serialLine.substring(4).toInt();
          serialPrintf("[REQ] Simulating %d allocations", n);
          for (int i = 0; i < n; i++) {
            uint8_t* tmp = (uint8_t*)malloc(1024);
            if (tmp) {
              for (int j = 0; j < 1024; j++) tmp[j] = (uint8_t)(i & 0xFF);
              free(tmp);
            }
            if (i % 10 == 0) printMem();
          }
        } else if (serialLine == "help") {
          Serial.println("=== Commands ===");
          Serial.println("STATUS   - Print memory and storage stats");
          Serial.println("NVS FILL - Fill Preferences NVS until full");
          Serial.println("FS FILL  - Fill LittleFS with 512-byte files until full");
          Serial.println("WIPE     - Clear NVS and reformat LittleFS");
          Serial.println("REQ <n>  - Allocate/free 1KB n times (heap stress)");
          Serial.println("HELP     - This help");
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
