/*
 * MCP2515 TXS0108E Pin Control Test — ESP32-S2
 * 
 * Tests the ESP32-S2 GPIO pins that connect to the MCP2515 via TXS0108E
 * level shifter, with the MCP2515 disconnected but wires still attached.
 * 
 * Wiring (per WIRING_ESP32C3_TWAI_MCP2515.md):
 *   GPIO 4 -> TXS0108E A1 -> B1 -> MCP2515 SCK
 *   GPIO 6 -> TXS0108E A2 -> B2 -> MCP2515 SI (MOSI)
 *   GPIO 5 -> TXS0108E A3 -> B3 -> MCP2515 SO (MISO)
 *   GPIO 10-> TXS0108E A4 -> B4 -> MCP2515 CS
 *   GPIO 1 -> TXS0108E A5 -> B5 -> MCP2515 INT
 * 
 * Serial commands:
 *   ON   / ALL ON   -> set all 5 pins HIGH
 *   OFF  / ALL OFF  -> set all 5 pins LOW
 *   1H   / 4H / 5H / 6H / 10H -> set individual pin HIGH
 *   1L   / 4L / 5L / 6L / 10L -> set individual pin LOW
 *   S    / STATUS   -> print current pin states
 *   H    / HELP     -> print command list
 */

const uint8_t pins[] = {4, 6, 5, 10, 1};
const uint8_t numPins = sizeof(pins) / sizeof(pins[0]);
const char* pinNames[] = {"GPIO4(SCK)", "GPIO6(MOSI)", "GPIO5(MISO)", "GPIO10(CS)", "GPIO1(INT)"};

uint8_t pinStates[numPins] = {LOW, LOW, LOW, LOW, LOW};

void setup() {
  Serial.begin(115200);
  while (!Serial) {
    ; // wait for serial port to connect (needed for native USB on ESP32-S2)
  }

  for (uint8_t i = 0; i < numPins; i++) {
    pinMode(pins[i], OUTPUT);
    digitalWrite(pins[i], LOW);
    pinStates[i] = LOW;
  }

  Serial.println();
  Serial.println("=== MCP2515 TXS0108E Pin Control Test — ESP32-S2 ===");
  Serial.println("MCP2515 disconnected; wires still attached to level shifter.");
  Serial.println("Pins under test:");
  for (uint8_t i = 0; i < numPins; i++) {
    Serial.print("  ");
    Serial.print(pins[i]);
    Serial.print(" -> ");
    Serial.println(pinNames[i]);
  }
  Serial.println("Commands: ON / OFF / 1H / 4H / 5H / 6H / 10H / 1L / 4L / 5L / 6L / 10L / S / H");
  Serial.println("Ready.");
}

void loop() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    cmd.trim();
    cmd.toUpperCase();

    if (cmd == "ON" || cmd == "ALL ON") {
      setAll(HIGH);
      Serial.println("ALL PINS HIGH");
    } else if (cmd == "OFF" || cmd == "ALL OFF") {
      setAll(LOW);
      Serial.println("ALL PINS LOW");
    } else if (cmd == "S" || cmd == "STATUS") {
      printStatus();
    } else if (cmd == "H" || cmd == "HELP" || cmd == "?") {
      printHelp();
    } else if (cmd.length() >= 2) {
      // Individual pin command: e.g. "4H", "10L", "1H"
      uint8_t pinIndex = -1;
      if (cmd.startsWith("4")) pinIndex = 0;
      else if (cmd.startsWith("6")) pinIndex = 1;
      else if (cmd.startsWith("5")) pinIndex = 2;
      else if (cmd.startsWith("10")) pinIndex = 3;
      else if (cmd.startsWith("1")) pinIndex = 4;

      if (pinIndex != -1) {
        // Remove the pin number prefix to get the state char
        String stateStr = cmd.substring(String(pins[pinIndex]).length());
        stateStr.trim();

        if (stateStr == "H") {
          digitalWrite(pins[pinIndex], HIGH);
          pinStates[pinIndex] = HIGH;
          Serial.print(pinNames[pinIndex]);
          Serial.println(" -> HIGH");
        } else if (stateStr == "L") {
          digitalWrite(pins[pinIndex], LOW);
          pinStates[pinIndex] = LOW;
          Serial.print(pinNames[pinIndex]);
          Serial.println(" -> LOW");
        } else {
          Serial.print("Unknown command: ");
          Serial.println(cmd);
        }
      } else {
        Serial.print("Unknown command: ");
        Serial.println(cmd);
      }
    } else {
      Serial.print("Unknown command: ");
      Serial.println(cmd);
    }
  }
}

void setAll(uint8_t state) {
  for (uint8_t i = 0; i < numPins; i++) {
    digitalWrite(pins[i], state);
    pinStates[i] = state;
  }
}

void printStatus() {
  Serial.println("Current pin states:");
  for (uint8_t i = 0; i < numPins; i++) {
    Serial.print("  ");
    Serial.print(pins[i]);
    Serial.print(" (");
    Serial.print(pinNames[i]);
    Serial.print("): ");
    Serial.println(pinStates[i] == HIGH ? "HIGH" : "LOW");
  }
}

void printHelp() {
  Serial.println();
  Serial.println("Commands:");
  Serial.println("  ON / ALL ON   -> Set all pins HIGH");
  Serial.println("  OFF / ALL OFF -> Set all pins LOW");
  Serial.println("  1H / 4H / 5H / 6H / 10H -> Set individual pin HIGH");
  Serial.println("  1L / 4L / 5L / 6L / 10L -> Set individual pin LOW");
  Serial.println("  S / STATUS    -> Print current pin states");
  Serial.println("  H / HELP      -> Print this help");
  Serial.println();
}
