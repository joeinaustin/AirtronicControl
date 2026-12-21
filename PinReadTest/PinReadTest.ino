/*
 * PinLevelTest - read one pin and report level changes.
 *
 * Pin: GPIO1 = MCP2515 INT via TXS0108E B5/A5.
 * 1 = HIGH, 0 = LOW.
 *
 * Use: flash this sketch, open Serial Monitor at 115200, then change wiring.
 *   - Disconnect MCP INT from B5, jumper B5 to GND, leave TXS OE at 3V3:
 *     GPIO1 should read LOW if TXS B5-A5 and the GPIO1 path work.
 *   - Optionally jumper B5 to 5V with MCP INT still disconnected:
 *     GPIO1 should read HIGH.
 *
 * Prior tests: GPIO1 idle HIGH most of the time, occasionally LOW.
 * This sketch prints every transition and a stability heartbeat.
 */

#include <Arduino.h>

constexpr uint8_t PIN = 1;
constexpr uint32_t HEARTBEAT_MS = 5000;

int lastLevel = -1;
int changeCount = 0;
uint32_t lastChangeMs = 0;
uint32_t lastBeatMs = 0;

void setup() {
  Serial.begin(115200);
  delay(300);
  pinMode(PIN, INPUT_PULLUP);
  lastLevel = digitalRead(PIN);
  lastChangeMs = millis();
  lastBeatMs = millis();
  Serial.println("PinLevelTest: GPIO1 (MCP INT / TXS B5-A5)");
  Serial.println("1 = HIGH, 0 = LOW");
  Serial.printf("START level=%d changes=0\n", lastLevel);
}

void loop() {
  int v = digitalRead(PIN);
  uint32_t now = millis();

  if (v != lastLevel) {
    changeCount++;
    Serial.printf("CHANGE t=%lu level=%d -> %d changes=%d\n",
                  now, lastLevel, v, changeCount);
    lastLevel = v;
    lastChangeMs = now;
  }

  if (now - lastBeatMs >= HEARTBEAT_MS) {
    lastBeatMs = now;
    uint32_t stable = now - lastChangeMs;
    Serial.printf("BEAT t=%lu level=%d changes=%d stable=%lums\n",
                  now, v, changeCount, stable);
  }

  delay(100);
}
