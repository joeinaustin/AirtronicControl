// Simple serial test - prints every 2 seconds
void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("SERIAL TEST START");
}

void loop() {
  Serial.println("hello from esp32c3");
  delay(2000);
}
