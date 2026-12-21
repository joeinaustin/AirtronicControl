#include <Arduino.h>

uint32_t message_count = 0;

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("ESP32-C3 SuperMini serial test");
}

void loop() {
  Serial.printf("Serial OK - baud 115200 - uptime %lu ms - message %lu\n",
                static_cast<unsigned long>(millis()),
                static_cast<unsigned long>(++message_count));
  Serial.flush();
  delay(1000);
}
