#include <Arduino.h>
#include <SPI.h>

const uint8_t MCP_CS_PIN = 10;
const uint8_t MCP_RESET_COMMAND = 0xC0;
const uint8_t MCP_READ_COMMAND = 0x03;
const uint8_t MCP_CANSTAT_REGISTER = 0x0E;

uint8_t readCanStatus() {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(MCP_CS_PIN, LOW);
  SPI.transfer(MCP_READ_COMMAND);
  SPI.transfer(MCP_CANSTAT_REGISTER);
  const uint8_t status = SPI.transfer(0x00);
  digitalWrite(MCP_CS_PIN, HIGH);
  SPI.endTransaction();
  return status;
}

void setup() {
  pinMode(MCP_CS_PIN, OUTPUT);
  digitalWrite(MCP_CS_PIN, HIGH);
  pinMode(LED_BUILTIN, OUTPUT);
  Serial.begin(115200);
  SPI.begin();
  delay(100);

  Serial.println();
  Serial.println(F("ATtiny88 to MCP2515 SPI test"));
  Serial.println(F("SPI pins: D11=SI/MOSI, D12=SO/MISO, D13=SCK, D10=CS"));

  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(MCP_CS_PIN, LOW);
  SPI.transfer(MCP_RESET_COMMAND);
  digitalWrite(MCP_CS_PIN, HIGH);
  SPI.endTransaction();
  delay(10);
}

void showStatus(bool spiOk) {
  const uint8_t pulseCount = spiOk ? 1 : 5;
  for (uint8_t i = 0; i < pulseCount; ++i) {
    digitalWrite(LED_BUILTIN, HIGH);
    delay(120);
    digitalWrite(LED_BUILTIN, LOW);
    delay(120);
  }
  delay(spiOk ? 1600 : 800);
}

void loop() {
  const uint8_t status = readCanStatus();
  const bool spiOk = (status & 0xE0) == 0x80;
  Serial.print(F("CANSTAT=0x"));
  if (status < 0x10) Serial.print('0');
  Serial.print(status, HEX);
  Serial.println(spiOk ? F(" - SPI OK") : F(" - SPI FAIL"));
  showStatus(spiOk);
}
