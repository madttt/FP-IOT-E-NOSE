#include <Wire.h>

// ============================================================
// E-NOSE 4-MQ + RELAY (ESP32-C3 SuperMini + 2x ADS1115)
// Mapping PCB E-NOSE 6 MQ V1.0:
//   ADC1 (0x48) A2 -> S3: MQ-2 (LPG / Asap)
//   ADC1 (0x48) A3 -> S4: MQ-3 (Alkohol)
//   ADC2 (0x49) A0 -> S5: MQ-8 (Hidrogen / H2)
//   ADC2 (0x49) A1 -> S6: MQ-4 (Metana / CH4)
// ============================================================

int foundSDA = -1;
int foundSCL = -1;
int relayPin = -1;          // Ubah ke nomor GPIO relay jika sudah diketahui (misal: 5)
bool relayState = false;
unsigned long lastRead = 0;
const unsigned long SAMPLE_INTERVAL_MS = 1000;

bool probeAddr(uint8_t addr) {
  Wire.beginTransmission(addr);
  return (Wire.endTransmission() == 0);
}

bool testI2CPair(int sda, int scl) {
  Wire.end();
  Wire.begin(sda, scl);
  Wire.setTimeOut(20);
  delay(5);
  if (probeAddr(0x09)) return false;
  if (probeAddr(0x48) || probeAddr(0x49)) {
    foundSDA = sda;
    foundSCL = scl;
    return true;
  }
  return false;
}

float readADS1115(uint8_t addr, uint8_t ch) {
  uint8_t cfgHigh = 0xC1 + (ch << 4); // Single-shot, AINx-GND, ±6.144V
  uint8_t cfgLow  = 0x83;             // 128 SPS, comparator off

  Wire.beginTransmission(addr);
  Wire.write(0x01);
  Wire.write(cfgHigh);
  Wire.write(cfgLow);
  if (Wire.endTransmission() != 0) return -1.0f;

  delay(15);

  Wire.beginTransmission(addr);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) return -1.0f;

  Wire.requestFrom(addr, (uint8_t)2);
  if (Wire.available() < 2) return -1.0f;

  int16_t raw = (int16_t)((Wire.read() << 8) | Wire.read());
  return raw * 0.0001875f; // Volt
}

void setRelay(int pin, bool on) {
  if (pin < 0 || pin == foundSDA || pin == foundSCL || pin == 18 || pin == 19) {
    Serial.println("INFO,Pin relay tidak valid atau bentrok dengan I2C/USB");
    return;
  }
  relayPin = pin;
  relayState = on;
  pinMode(relayPin, OUTPUT);
  digitalWrite(relayPin, relayState ? HIGH : LOW);
  Serial.printf("INFO,Relay GPIO %d = %s\n", relayPin, relayState ? "ON" : "OFF");
}

void scanRelayPin() {
  Serial.println("INFO,Mulai scan pin relay (dengarkan bunyi CEKLEK)...");
  const int pins[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
  for (int p : pins) {
    if (p == foundSDA || p == foundSCL) continue;
    Serial.printf("INFO,Tes Relay GPIO %d -> ON\n", p);
    pinMode(p, OUTPUT);
    digitalWrite(p, HIGH);
    delay(800);
    digitalWrite(p, LOW);
    delay(400);
  }
  Serial.println("INFO,Scan pin relay selesai.");
}

void handleCommand(String cmd) {
  cmd.trim();
  cmd.toUpperCase();
  if (cmd.length() == 0) return;

  if (cmd == "RELAY" || cmd == "SCAN_RELAY") {
    scanRelayPin();
  } else if (cmd.startsWith("ON ")) {
    int pin = cmd.substring(3).toInt();
    setRelay(pin, true);
  } else if (cmd.startsWith("OFF ")) {
    int pin = cmd.substring(4).toInt();
    setRelay(pin, false);
  } else if (cmd == "RELAY_ON" && relayPin >= 0) {
    setRelay(relayPin, true);
  } else if (cmd == "RELAY_OFF" && relayPin >= 0) {
    setRelay(relayPin, false);
  }
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  const int commonPairs[][2] = {
    {8, 9}, {9, 8}, {6, 7}, {7, 6}, {4, 5}, {5, 4},
    {20, 21}, {21, 20}, {2, 3}, {3, 2}, {0, 1}, {1, 0}
  };
  bool found = false;
  for (auto &p : commonPairs) {
    if (testI2CPair(p[0], p[1])) { found = true; break; }
  }
  if (!found) {
    const int pins[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
    for (int i = 0; i < 13 && !found; i++) {
      for (int j = 0; j < 13 && !found; j++) {
        if (i != j && testI2CPair(pins[i], pins[j])) found = true;
      }
    }
  }

  if (relayPin >= 0) {
    pinMode(relayPin, OUTPUT);
    digitalWrite(relayPin, LOW);
  }

  if (found) {
    Serial.printf("INFO,I2C OK SDA=%d SCL=%d\n", foundSDA, foundSCL);
  } else {
    Serial.println("INFO,I2C tidak terdeteksi! Cek power 5V.");
  }
  Serial.println("HEADER,MQ2_V,MQ3_V,MQ8_V,MQ4_V,RELAY");
}

void loop() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    handleCommand(cmd);
  }

  if (foundSDA != -1 && millis() - lastRead >= SAMPLE_INTERVAL_MS) {
    lastRead = millis();

    float vMQ2 = readADS1115(0x48, 2); // ADC1 A2 -> S3 (MQ-2)
    float vMQ3 = readADS1115(0x48, 3); // ADC1 A3 -> S4 (MQ-3)
    float vMQ8 = readADS1115(0x49, 0); // ADC2 A0 -> S5 (MQ-8)
    float vMQ4 = readADS1115(0x49, 1); // ADC2 A1 -> S6 (MQ-4)

    // Format ringkas untuk dashboard: DATA,MQ2,MQ3,MQ8,MQ4,RELAY
    Serial.printf("DATA,%.3f,%.3f,%.3f,%.3f,%d\n",
                  vMQ2, vMQ3, vMQ8, vMQ4, relayState ? 1 : 0);
  }
}
