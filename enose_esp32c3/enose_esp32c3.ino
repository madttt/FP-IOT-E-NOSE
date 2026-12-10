#include <Arduino.h>
#include <Wire.h>

// ============================================================
// E-NOSE 5-MQ + RELAY POMPA (ESP32-C3 SuperMini + 2x ADS1115)
// Mapping Terbaru PCB E-NOSE 6 MQ V1.0:
//   S1 -> MQ-2   (LPG / Asap)            : ADC1 (0x48) A0
//   S2 -> MQ-3   (Alkohol)               : ADC1 (0x48) A1
//   S3 -> MQ-4   (Metana / CH4)          : ADC1 (0x48) A2
//   S4 -> MQ-135 (Amonia / NH3 / TVOC)   : ADC1 (0x48) A3
//   S5 -> KOSONG (tidak terpasang)       : ADC2 (0x49) A0
//   S6 -> MQ-8   (Hidrogen / H2)         : ADC2 (0x49) A1
//
// Catatan:
//   - Kirim perintah "SCAN_ADC" lewat Serial/Dashboard untuk cek
//     tegangan seluruh 8 channel ADS1115 (verifikasi slot S1..S6).
//   - Kirim perintah "SCAN_RELAY" lewat Serial/Dashboard untuk
//     mencari pin GPIO relay pompa (dengarkan bunyi klik/pompa).
// ============================================================

// Konfigurasi Mapping Channel ADS1115 (ubah di sini jika ada perbedaan jalur PCB)
const uint8_t CH_MQ2_ADDR   = 0x48; const uint8_t CH_MQ2_PIN   = 0; // S1
const uint8_t CH_MQ3_ADDR   = 0x48; const uint8_t CH_MQ3_PIN   = 1; // S2
const uint8_t CH_MQ4_ADDR   = 0x48; const uint8_t CH_MQ4_PIN   = 2; // S3
const uint8_t CH_MQ135_ADDR = 0x48; const uint8_t CH_MQ135_PIN = 3; // S4
const uint8_t CH_MQ8_ADDR   = 0x49; const uint8_t CH_MQ8_PIN   = 1; // S6 (S5 = 0x49 A0 kosong)

// Konfigurasi Relay Pompa
int relayPin = -1;                  // Isi nomor GPIO setelah ketemu lewat SCAN_RELAY (misal: 5)
const bool RELAY_ACTIVE_LOW = false; // Ubah ke true jika pompa menyala saat LOW dan mati saat HIGH
bool relayState = false;

// ============================================================
// SENSOR DHT22 (SUHU °C & KELEMBAPAN %)
// Pastikan library "DHT sensor library" (Adafruit) &
// "Adafruit Unified Sensor" sudah terinstall di Arduino IDE.
// Sesuaikan DHT_PIN dengan pin DATA DHT22 pada PCB.
// ============================================================
#define ENABLE_DHT22 1
#define DHT_PIN      4              // Ganti sesuai pin data DHT22 pada PCB

#if ENABLE_DHT22
  #include <DHT.h>
  #define DHT_TYPE DHT22
  DHT dht(DHT_PIN, DHT_TYPE);
  const unsigned long DHT_INTERVAL_MS = 2000;
  unsigned long lastDhtRead = 0;
  float lastTempC  = -999.0f;
  float lastHumPct = -999.0f;
#endif
// ===================== AKHIR BAGIAN DHT22 ===================

int foundSDA = -1;
int foundSCL = -1;
bool hasADC1 = false;
bool hasADC2 = false;
unsigned long lastRead = 0;
const unsigned long SAMPLE_INTERVAL_MS = 1000;

uint8_t probeAddrCode(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission(true);
}

bool probeAddr(uint8_t addr) {
  return (probeAddrCode(addr) == 0);
}

bool testI2CPair(int sda, int scl, bool verbose = false) {
  Wire.end();
  delay(2);
  bool okBegin = Wire.begin(sda, scl, 100000);
  if (!okBegin) {
    if (verbose) Serial.printf("INFO,I2C [%d,%d] Wire.begin GAGAL\n", sda, scl);
    return false;
  }
  Wire.setTimeOut(100);
  delay(10);

  // Probe alamat target ADS1115 dulu (0x48 & 0x49) sebelum cek 0x09
  // agar NACK awal pada 0x09 tidak memicu bug/lockup di ESP32 core v3/v4
  uint8_t e48 = probeAddrCode(0x48);
  uint8_t e49 = probeAddrCode(0x49);
  bool a1 = (e48 == 0);
  bool a2 = (e49 == 0);

  if (a1 || a2) {
    // Pastikan bukan false-positive (pin floating/short yang ACK semua alamat)
    if (probeAddr(0x09) && probeAddr(0x10)) {
      if (verbose) Serial.printf("INFO,I2C [%d,%d] false-positive (semua alamat ACK)\n", sda, scl);
      return false;
    }
    foundSDA = sda;
    foundSCL = scl;
    hasADC1 = a1;
    hasADC2 = a2;
    return true;
  }

  if (verbose) {
    Serial.printf("INFO,I2C [%d,%d] err48=%u err49=%u\n", sda, scl, e48, e49);
  }
  return false;
}

bool findI2CBus(bool verbose = false) {
  foundSDA = -1;
  foundSCL = -1;
  hasADC1 = false;
  hasADC2 = false;

  const int commonPairs[][2] = {
    {8, 9}, {9, 8}, {6, 7}, {7, 6}, {4, 5}, {5, 4},
    {20, 21}, {21, 20}, {2, 3}, {3, 2}, {0, 1}, {1, 0}
  };
  for (auto &p : commonPairs) {
    if (testI2CPair(p[0], p[1], verbose)) return true;
  }

  const int pins[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
  for (int i = 0; i < 13; i++) {
    for (int j = 0; j < 13; j++) {
      if (i != j && testI2CPair(pins[i], pins[j], false)) return true;
    }
  }
  return false;
}

float readADS1115(uint8_t addr, uint8_t ch) {
  uint8_t cfgHigh = 0xC1 + (ch << 4); // Single-shot, AINx-GND, +/-6.144V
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

  uint8_t msb = (uint8_t)Wire.read();
  uint8_t lsb = (uint8_t)Wire.read();
  int16_t raw = (int16_t)((msb << 8) | lsb);
  return raw * 0.0001875f; // Volt
}

void writeRelayPin(int pin, bool on) {
  bool level = RELAY_ACTIVE_LOW ? !on : on;
  digitalWrite(pin, level ? HIGH : LOW);
}

void setRelay(int pin, bool on) {
  if (pin < 0 || pin == foundSDA || pin == foundSCL || pin == 18 || pin == 19) {
    Serial.println("INFO,Pin relay tidak valid atau bentrok dengan I2C/USB");
    return;
  }
  #if ENABLE_DHT22
  if (pin == DHT_PIN) {
    Serial.println("INFO,Pin relay bentrok dengan DHT_PIN");
    return;
  }
  #endif

  relayPin = pin;
  relayState = on;
  pinMode(relayPin, OUTPUT);
  writeRelayPin(relayPin, relayState);
  Serial.printf("INFO,Relay GPIO %d = %s\n", relayPin, relayState ? "ON" : "OFF");
}

void scanRelayPin() {
  Serial.println("INFO,Mulai scan pin relay (dengarkan bunyi KLIK / pompa menyala)...");
  const int pins[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
  for (int p : pins) {
    if (p == foundSDA || p == foundSCL) continue;
    #if ENABLE_DHT22
    if (p == DHT_PIN) continue;
    #endif
    Serial.printf("INFO,Tes Relay GPIO %d -> ON\n", p);
    pinMode(p, OUTPUT);
    writeRelayPin(p, true);
    delay(1000);
    writeRelayPin(p, false);
    delay(400);
    pinMode(p, INPUT); // Kembalikan ke INPUT agar pin lain tidak ikut tertahan
  }
  if (relayPin >= 0) {
    pinMode(relayPin, OUTPUT);
    writeRelayPin(relayPin, relayState);
  }
  Serial.println("INFO,Scan pin relay selesai. Catat nomor GPIO saat relay/pompa menyala.");
}

void scanAllADC() {
  if (foundSDA == -1) {
    if (!findI2CBus(true)) {
      Serial.println("INFO,I2C belum terdeteksi, tidak bisa scan ADC.");
      return;
    }
    Serial.printf("INFO,I2C OK SDA=%d SCL=%d (ADC1 0x48=%s, ADC2 0x49=%s)\n",
                  foundSDA, foundSCL, hasADC1 ? "OK" : "TIDAK", hasADC2 ? "OK" : "TIDAK");
  }
  Serial.println("INFO,=== SCAN SEMUA CHANNEL ADS1115 (Verifikasi Slot S1..S6) ===");
  Serial.printf("INFO,ADC1 (0x48) A0[S1/MQ2]=%.3fV | A1[S2/MQ3]=%.3fV | A2[S3/MQ4]=%.3fV | A3[S4/MQ135]=%.3fV\n",
                readADS1115(0x48, 0), readADS1115(0x48, 1),
                readADS1115(0x48, 2), readADS1115(0x48, 3));
  Serial.printf("INFO,ADC2 (0x49) A0[S5/Kosong]=%.3fV | A1[S6/MQ8]=%.3fV | A2=%.3fV | A3=%.3fV\n",
                readADS1115(0x49, 0), readADS1115(0x49, 1),
                readADS1115(0x49, 2), readADS1115(0x49, 3));
  Serial.println("INFO,=== SCAN ADC SELESAI ===");
}

void handleCommand(String cmd) {
  cmd.trim();
  cmd.toUpperCase();
  if (cmd.length() == 0) return;

  if (cmd == "RELAY" || cmd == "SCAN_RELAY") {
    scanRelayPin();
  } else if (cmd == "ADC" || cmd == "SCAN_ADC") {
    scanAllADC();
  } else if (cmd == "I2C" || cmd == "SCAN_I2C") {
    Serial.println("INFO,Mulai diagnostik I2C (err: 0=OK, 2=NACK, 4=Error, 5=Timeout)...");
    if (findI2CBus(true)) {
      Serial.printf("INFO,I2C OK SDA=%d SCL=%d (ADC1 0x48=%s, ADC2 0x49=%s)\n",
                    foundSDA, foundSCL, hasADC1 ? "OK" : "TIDAK", hasADC2 ? "OK" : "TIDAK");
      scanAllADC();
    } else {
      Serial.println("INFO,Diagnostik I2C selesai: 0x48 & 0x49 tetap tidak merespons.");
    }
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

  bool found = findI2CBus(false);

  if (relayPin >= 0) {
    pinMode(relayPin, OUTPUT);
    writeRelayPin(relayPin, false);
  }

  // [OPSIONAL - BELUM DIPASANG] Inisialisasi DHT22
  #if ENABLE_DHT22
    dht.begin();
    Serial.printf("INFO,DHT22 aktif di GPIO %d\n", DHT_PIN);
  #else
    Serial.println("INFO,DHT22 nonaktif (belum dipasang - ENABLE_DHT22=0)");
  #endif

  if (found) {
    Serial.printf("INFO,I2C OK SDA=%d SCL=%d (ADC1 0x48=%s, ADC2 0x49=%s)\n",
                  foundSDA, foundSCL, hasADC1 ? "OK" : "TIDAK", hasADC2 ? "OK" : "TIDAK");
    scanAllADC();
  } else {
    Serial.println("INFO,I2C tidak terdeteksi! Menjalankan log diagnostik...");
    findI2CBus(true);
  }

  #if ENABLE_DHT22
    Serial.println("HEADER,MQ2_V,MQ3_V,MQ4_V,MQ135_V,MQ8_V,RELAY,TEMP_C,HUM_PCT");
  #else
    Serial.println("HEADER,MQ2_V,MQ3_V,MQ4_V,MQ135_V,MQ8_V,RELAY");
  #endif
}

void loop() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    handleCommand(cmd);
  }

  if (foundSDA != -1 && millis() - lastRead >= SAMPLE_INTERVAL_MS) {
    lastRead = millis();

    float vMQ2   = readADS1115(CH_MQ2_ADDR,   CH_MQ2_PIN);   // S1 -> ADC1 A0
    float vMQ3   = readADS1115(CH_MQ3_ADDR,   CH_MQ3_PIN);   // S2 -> ADC1 A1
    float vMQ4   = readADS1115(CH_MQ4_ADDR,   CH_MQ4_PIN);   // S3 -> ADC1 A2
    float vMQ135 = readADS1115(CH_MQ135_ADDR, CH_MQ135_PIN); // S4 -> ADC1 A3
    float vMQ8   = readADS1115(CH_MQ8_ADDR,   CH_MQ8_PIN);   // S6 -> ADC2 A1

    #if ENABLE_DHT22
      // Baca DHT22 maksimal tiap 2 detik agar stabil; gunakan nilai cache di antara pembacaan
      if (lastDhtRead == 0 || millis() - lastDhtRead >= DHT_INTERVAL_MS) {
        lastDhtRead = millis();
        float t = dht.readTemperature();
        float h = dht.readHumidity();
        if (!isnan(t)) lastTempC = t;
        if (!isnan(h)) lastHumPct = h;
      }
      // Format 5-MQ + Relay + DHT22: DATA,MQ2,MQ3,MQ4,MQ135,MQ8,RELAY,TEMP_C,HUM_PCT
      Serial.printf("DATA,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%.1f,%.1f\n",
                    vMQ2, vMQ3, vMQ4, vMQ135, vMQ8, relayState ? 1 : 0, lastTempC, lastHumPct);
    #else
      // Format 5-MQ + Relay: DATA,MQ2,MQ3,MQ4,MQ135,MQ8,RELAY
      Serial.printf("DATA,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n",
                    vMQ2, vMQ3, vMQ4, vMQ135, vMQ8, relayState ? 1 : 0);
    #endif
  }
}
