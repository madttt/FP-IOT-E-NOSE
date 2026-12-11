#include <Arduino.h>
#include "driver/gpio.h"

// ============================================================
// E-NOSE v2 — 5 SENSOR MQ + RELAY POMPA
// ESP32-C3 SuperMini + 2x ADS1115 (PCB E-NOSE 6 MQ V1.0)
// ------------------------------------------------------------
// Perbedaan utama v2:
//   - Komunikasi ke ADS1115 memakai SOFTWARE I2C (bit-bang),
//     TIDAK bergantung pada library Wire bawaan core ESP32,
//     sehingga aman dipakai di core ESP32 versi 2.x / 3.x / 4.x.
//   - Pencarian otomatis pin SDA/SCL, HANYA di pin yang punya
//     pull-up eksternal (pin relay tidak disentuh -> pompa aman).
//   - Semua pin tak terpakai diparkir INPUT + pull-down.
//   - Diagnostik lengkap (level pin + daftar alamat I2C).
//   - Coba ulang otomatis tiap 10 detik bila ADS1115 belum
//     terdeteksi (tidak perlu tekan RST setelah power 5V nyala).
//
// Mapping sensor:
//   S1 -> MQ-2   (LPG / Asap)           : ADC1 (0x48) A0
//   S2 -> MQ-3   (Alkohol)              : ADC1 (0x48) A1
//   S3 -> MQ-4   (Metana / CH4)         : ADC1 (0x48) A2
//   S4 -> MQ-135 (Amonia / NH3 / TVOC)  : ADC1 (0x48) A3
//   S5 -> KOSONG                        : ADC2 (0x49) A0
//   S6 -> MQ-8   (Hidrogen / H2)        : ADC2 (0x49) A1
//
// Perintah Serial (ketik di Serial Monitor / tombol dashboard):
//   SCAN_I2C   -> diagnostik lengkap I2C
//   SCAN_ADC   -> baca semua 8 channel ADS1115
//   SCAN_RELAY -> cari pin GPIO relay pompa
//   ON x / OFF x / RELAY_ON / RELAY_OFF -> kontrol relay
//
// Format data ke dashboard:
//   DATA,MQ2,MQ3,MQ4,MQ135,MQ8,RELAY,TEMP_C,HUM_PCT  (ADS1115 terbaca)
//   ENV,TEMP_C,HUM_PCT  (ADS1115 belum terdeteksi: hanya DHT22, tiap 2 detik)
//
// DHT22 (AM2302): out -> GPIO 4, + -> J2 3V3, - -> pin G ESP32 langsung
// (GND papan tidak tersambung ke GND ESP32 dari pabrik, lihat docs/HARDWARE_NOTES.md).
// ============================================================

// ---------------- 1. ALAMAT & CHANNEL ADS1115 ----------------
const uint8_t ADC1_ADDR = 0x48;
const uint8_t ADC2_ADDR = 0x49;

const uint8_t CH_MQ2_ADDR   = ADC1_ADDR; const uint8_t CH_MQ2_PIN   = 0; // S1
const uint8_t CH_MQ3_ADDR   = ADC1_ADDR; const uint8_t CH_MQ3_PIN   = 1; // S2
const uint8_t CH_MQ4_ADDR   = ADC1_ADDR; const uint8_t CH_MQ4_PIN   = 2; // S3
const uint8_t CH_MQ135_ADDR = ADC1_ADDR; const uint8_t CH_MQ135_PIN = 3; // S4
const uint8_t CH_MQ8_ADDR   = ADC2_ADDR; const uint8_t CH_MQ8_PIN   = 1; // S6 (S5 = ADC2 A0 kosong)

// ---------------- 2. PIN I2C ----------------
// Biarkan -1 agar dicari otomatis. Setelah ketemu (lihat log
// "I2C OK SDA=x SCL=y"), boleh diisi angkanya agar boot lebih cepat.
#define I2C_SDA_FIXED -1
#define I2C_SCL_FIXED -1

// GPIO yang tersedia di ESP32-C3 SuperMini (18/19 = USB, tidak dipakai)
const int CANDIDATE_PINS[] = {8, 9, 6, 7, 4, 5, 20, 21, 2, 3, 0, 1, 10};
const int NUM_CANDIDATE_PINS = (int)(sizeof(CANDIDATE_PINS) / sizeof(CANDIDATE_PINS[0]));

// ---------------- 3. RELAY POMPA ----------------
int relayPin = 10;                    // GPIO 10 = relay pompa (ditemukan 2026-12-10, relay klik)
const bool RELAY_ACTIVE_LOW = false;  // true jika pompa menyala saat LOW
bool relayState = false;

// ============================================================
// SENSOR DHT22 (SUHU °C & KELEMBAPAN %)
// Pastikan library "DHT sensor library" (Adafruit) &
// "Adafruit Unified Sensor" sudah terinstall di Arduino IDE.
// Sesuaikan DHT_PIN dengan pin DATA DHT22 pada PCB.
// ============================================================
#define ENABLE_DHT22 1
#define DHT_PIN      4

#if ENABLE_DHT22
  #include <DHT.h>
  #define DHT_TYPE DHT22
  DHT dht(DHT_PIN, DHT_TYPE);
  const unsigned long DHT_INTERVAL_MS = 2000;
  unsigned long lastDhtRead = 0;
  float lastTempC  = -999.0f;
  float lastHumPct = -999.0f;

  // Baca DHT22 bila sudah lewat DHT_INTERVAL_MS (maks 1 bacaan / 2 detik).
  // Return true jika baru saja dibaca.
  bool readDhtIfDue(unsigned long now) {
    if (lastDhtRead != 0 && now - lastDhtRead < DHT_INTERVAL_MS) return false;
    lastDhtRead = now;
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (!isnan(t)) lastTempC = t;
    if (!isnan(h)) lastHumPct = h;
    return true;
  }
#endif
// ===================== AKHIR BAGIAN DHT22 ===================

// ---------------- 4. TIMING & STATUS ----------------
const unsigned long SAMPLE_INTERVAL_MS = 1000;
const unsigned long RETRY_INTERVAL_MS  = 15000;
const unsigned long PARTIAL_WARN_MS    = 5000;

int foundSDA = -1;
int foundSCL = -1;
bool hasADC1 = false;
bool hasADC2 = false;
unsigned long lastRead = 0;
unsigned long lastRetry = 0;
unsigned long lastPartialWarn = 0;
unsigned long retryCount = 0;
int failStreak = 0;

// ============================================================
// SOFTWARE I2C (BIT-BANG, OPEN-DRAIN)
// ============================================================
static int swSDA = -1;
static int swSCL = -1;
static const uint32_t I2C_HALF_US = 5;   // +-80 kHz

static inline void i2cDelay() { delayMicroseconds(I2C_HALF_US); }
static inline void sdaHigh() { gpio_set_level((gpio_num_t)swSDA, 1); }
static inline void sdaLow()  { gpio_set_level((gpio_num_t)swSDA, 0); }
static inline int  sdaRead() { return gpio_get_level((gpio_num_t)swSDA); }
static inline int  sclRead() { return gpio_get_level((gpio_num_t)swSCL); }
static inline void sclLow()  { gpio_set_level((gpio_num_t)swSCL, 0); }

static void sclHigh() {
  gpio_set_level((gpio_num_t)swSCL, 1);
  unsigned long t0 = micros();
  while (sclRead() == 0 && (micros() - t0) < 200UL) { }
}

static void configOpenDrain(int pin) {
  gpio_reset_pin((gpio_num_t)pin);
  gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_pull_mode((gpio_num_t)pin, GPIO_PULLUP_ONLY);
  gpio_set_level((gpio_num_t)pin, 1);
}

// "Parkir" pin dalam kondisi aman: input + pull-down.
// PENTING: jangan dibiarkan pull-up, karena pin relay yang ikut
// ter-pull-up bisa membuat relay & pompa menyala sendiri.
static void parkPin(int pin) {
  gpio_reset_pin((gpio_num_t)pin);
  gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT);
  gpio_set_pull_mode((gpio_num_t)pin, GPIO_PULLDOWN_ONLY);
}

static void i2cAttach(int sda, int scl) {
  swSDA = sda;
  swSCL = scl;
  configOpenDrain(sda);
  configOpenDrain(scl);
  delayMicroseconds(100);
}

static void i2cDetach() {
  if (swSDA >= 0) parkPin(swSDA);
  if (swSCL >= 0) parkPin(swSCL);
  swSDA = -1;
  swSCL = -1;
}

static void i2cStart() {
  sdaHigh(); sclHigh(); i2cDelay();
  sdaLow();  i2cDelay();
  sclLow();  i2cDelay();
}

static void i2cStop() {
  sdaLow();  i2cDelay();
  sclHigh(); i2cDelay();
  sdaHigh(); i2cDelay();
}

static bool i2cWriteByte(uint8_t b) {
  for (int i = 7; i >= 0; i--) {
    if ((b >> i) & 0x01) sdaHigh(); else sdaLow();
    i2cDelay();
    sclHigh(); i2cDelay();
    sclLow();
  }
  sdaHigh(); i2cDelay();
  sclHigh(); i2cDelay();
  bool ack = (sdaRead() == 0);
  sclLow(); i2cDelay();
  return ack;
}

static uint8_t i2cReadByte(bool sendAck) {
  uint8_t b = 0;
  sdaHigh();
  for (int i = 0; i < 8; i++) {
    i2cDelay();
    sclHigh(); i2cDelay();
    b = (uint8_t)((b << 1) | (sdaRead() ? 1 : 0));
    sclLow();
  }
  if (sendAck) sdaLow(); else sdaHigh();
  i2cDelay();
  sclHigh(); i2cDelay();
  sclLow();
  sdaHigh(); i2cDelay();
  return b;
}

static void i2cRecover() {
  sdaHigh();
  for (int i = 0; i < 9; i++) {
    sclLow();  i2cDelay();
    sclHigh(); i2cDelay();
  }
  i2cStop();
}

static bool i2cProbe(uint8_t addr) {
  i2cStart();
  bool ack = i2cWriteByte((uint8_t)(addr << 1));
  i2cStop();
  return ack;
}

static bool adsWriteReg(uint8_t addr, uint8_t reg, uint16_t val) {
  i2cStart();
  bool ok = i2cWriteByte((uint8_t)(addr << 1)) &&
            i2cWriteByte(reg) &&
            i2cWriteByte((uint8_t)(val >> 8)) &&
            i2cWriteByte((uint8_t)(val & 0xFF));
  i2cStop();
  return ok;
}

static bool adsReadReg(uint8_t addr, uint8_t reg, uint16_t &out) {
  i2cStart();
  bool ok = i2cWriteByte((uint8_t)(addr << 1)) && i2cWriteByte(reg);
  i2cStop();
  if (!ok) return false;

  i2cStart();
  if (!i2cWriteByte((uint8_t)((addr << 1) | 0x01))) {
    i2cStop();
    return false;
  }
  uint8_t msb = i2cReadByte(true);
  uint8_t lsb = i2cReadByte(false);
  i2cStop();
  out = (uint16_t)(((uint16_t)msb << 8) | lsb);
  return true;
}

// ============================================================
// RELAY POMPA
// ============================================================
bool isCandidatePin(int pin) {
  for (int i = 0; i < NUM_CANDIDATE_PINS; i++) {
    if (CANDIDATE_PINS[i] == pin) return true;
  }
  return false;
}

void writeRelayPin(int pin, bool on) {
  bool level = RELAY_ACTIVE_LOW ? !on : on;
  digitalWrite(pin, level ? HIGH : LOW);
}

void applyRelayOutput() {
  if (relayPin < 0 || relayPin == foundSDA || relayPin == foundSCL) return;
  pinMode(relayPin, OUTPUT);
  writeRelayPin(relayPin, relayState);
}

void setRelay(int pin, bool on) {
  if (!isCandidatePin(pin) || pin == foundSDA || pin == foundSCL) {
    Serial.println("INFO,Pin relay tidak valid atau bentrok dengan jalur I2C");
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
  for (int i = 0; i < NUM_CANDIDATE_PINS; i++) {
    int p = CANDIDATE_PINS[i];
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
    parkPin(p);
  }
  applyRelayOutput();
  Serial.println("INFO,Scan pin relay selesai. Catat nomor GPIO saat relay/pompa menyala.");
}

// ============================================================
// DETEKSI ADS1115
// ============================================================
// Hasil: jumlah alamat yang merespons, atau -1 jika jalur tertahan LOW
static int scanCurrentBus(uint8_t *list, int maxList) {
  if (sdaRead() == 0 || sclRead() == 0) {
    i2cRecover();
    if (sdaRead() == 0 || sclRead() == 0) return -1;
  }
  int count = 0;
  for (uint8_t a = 0x08; a <= 0x77; a++) {
    if (i2cProbe(a)) {
      if (count < maxList) list[count] = a;
      count++;
    }
  }
  return count;
}

static bool tryPair(int sda, int scl, bool report) {
  if (sda == scl) return false;
  i2cAttach(sda, scl);

  uint8_t list[16];
  int n = scanCurrentBus(list, 16);

  // n > 8 berarti false-positive (jalur korsleting / semua alamat ACK)
  if (n > 0 && n <= 8) {
    bool a1 = false;
    bool a2 = false;
    char buf[160];
    int len = snprintf(buf, sizeof(buf), "INFO,Perangkat I2C di SDA=%d SCL=%d:", sda, scl);
    for (int i = 0; i < n && i < 16; i++) {
      if (list[i] == ADC1_ADDR) a1 = true;
      if (list[i] == ADC2_ADDR) a2 = true;
      if (len > 0 && len < (int)sizeof(buf) - 8) {
        len += snprintf(buf + len, sizeof(buf) - (size_t)len, " 0x%02X", (unsigned int)list[i]);
      }
    }
    if (report) Serial.println(buf);

    if (a1 || a2) {
      foundSDA = sda;
      foundSCL = scl;
      hasADC1 = a1;
      hasADC2 = a2;
      return true;   // pin tetap terpasang untuk dipakai membaca ADS1115
    }
  }

  i2cDetach();
  return false;
}

// Kumpulkan pin yang punya pull-up eksternal (jalur I2C asli selalu
// punya pull-up). Pin lain (termasuk pin relay) TIDAK akan disentuh
// saat scan I2C, sehingga relay/pompa tidak ikut menyala.
static int collectPullupPins(int *out, int maxOut) {
  int n = 0;
  for (int i = 0; i < NUM_CANDIDATE_PINS; i++) {
    int p = CANDIDATE_PINS[i];
    if (p == relayPin) continue;
    #if ENABLE_DHT22
    if (p == DHT_PIN) continue;
    #endif
    parkPin(p);
    delay(2);
    if (gpio_get_level((gpio_num_t)p) == 1 && n < maxOut) {
      out[n++] = p;
    }
  }
  return n;
}

bool findADS(bool report) {
  i2cDetach();
  foundSDA = -1;
  foundSCL = -1;
  hasADC1 = false;
  hasADC2 = false;

#if (I2C_SDA_FIXED >= 0) && (I2C_SCL_FIXED >= 0)
  bool okFixed = tryPair(I2C_SDA_FIXED, I2C_SCL_FIXED, report);
  return okFixed;
#else
  int pins[16];
  int n = collectPullupPins(pins, 16);

  if (report) {
    char buf[120];
    int len = snprintf(buf, sizeof(buf), "INFO,Pin ber-pull-up (kandidat I2C):");
    for (int i = 0; i < n; i++) {
      if (len > 0 && len < (int)sizeof(buf) - 6) {
        len += snprintf(buf + len, sizeof(buf) - (size_t)len, " G%d", pins[i]);
      }
    }
    Serial.println(buf);
  }

  if (n < 2) {
    if (report) Serial.println("INFO,Kurang dari 2 pin ber-pull-up: jalur SDA/SCL tidak terdeteksi.");
    return false;
  }

  for (int i = 0; i < n; i++) {
    for (int j = 0; j < n; j++) {
      if (i == j) continue;
      if (tryPair(pins[i], pins[j], report)) return true;
      delay(1);
    }
  }
  return false;
#endif
}

float readADS1115(uint8_t addr, uint8_t ch) {
  if (foundSDA < 0 || ch > 3) return -1.0f;

  // Single-shot, AINx vs GND, PGA +/-6.144V, 128 SPS, comparator off
  uint16_t cfg = (uint16_t)(0xC183 | ((uint16_t)ch << 12));
  if (!adsWriteReg(addr, 0x01, cfg)) return -1.0f;

  delay(9);
  uint16_t status = 0;
  unsigned long t0 = millis();
  while (true) {
    if (!adsReadReg(addr, 0x01, status)) return -1.0f;
    if (status & 0x8000) break;
    if (millis() - t0 > 50UL) return -1.0f;
    delay(1);
  }

  uint16_t raw = 0;
  if (!adsReadReg(addr, 0x00, raw)) return -1.0f;
  return (float)((int16_t)raw) * 0.0001875f;
}

void printI2COk() {
  Serial.printf("INFO,I2C OK SDA=%d SCL=%d (ADC1 0x48=%s, ADC2 0x49=%s)\n",
                foundSDA, foundSCL, hasADC1 ? "OK" : "TIDAK", hasADC2 ? "OK" : "TIDAK");
}

void scanAllADC() {
  if (foundSDA < 0) {
    if (!findADS(false)) {
      applyRelayOutput();
      Serial.println("INFO,ADS1115 belum terdeteksi. Ketik SCAN_I2C untuk diagnostik.");
      return;
    }
    applyRelayOutput();
    printI2COk();
  }
  Serial.println("INFO,=== SCAN SEMUA CHANNEL ADS1115 (Verifikasi Slot S1..S6) ===");
  float a0 = readADS1115(ADC1_ADDR, 0);
  float a1 = readADS1115(ADC1_ADDR, 1);
  float a2 = readADS1115(ADC1_ADDR, 2);
  float a3 = readADS1115(ADC1_ADDR, 3);
  Serial.printf("INFO,ADC1 (0x48) A0[S1/MQ2]=%.3fV | A1[S2/MQ3]=%.3fV | A2[S3/MQ4]=%.3fV | A3[S4/MQ135]=%.3fV\n",
                a0, a1, a2, a3);
  float b0 = readADS1115(ADC2_ADDR, 0);
  float b1 = readADS1115(ADC2_ADDR, 1);
  float b2 = readADS1115(ADC2_ADDR, 2);
  float b3 = readADS1115(ADC2_ADDR, 3);
  Serial.printf("INFO,ADC2 (0x49) A0[S5/Kosong]=%.3fV | A1[S6/MQ8]=%.3fV | A2=%.3fV | A3=%.3fV\n",
                b0, b1, b2, b3);
  Serial.println("INFO,=== SCAN ADC SELESAI (-1.000 = gagal dibaca) ===");
}

// ============================================================
// DIAGNOSTIK
// ============================================================
void printCoreVersion() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && defined(ESP_ARDUINO_VERSION_MINOR) && defined(ESP_ARDUINO_VERSION_PATCH)
  Serial.printf("INFO,Core ESP32 Arduino v%d.%d.%d\n",
                (int)ESP_ARDUINO_VERSION_MAJOR, (int)ESP_ARDUINO_VERSION_MINOR, (int)ESP_ARDUINO_VERSION_PATCH);
#else
  Serial.println("INFO,Core ESP32 Arduino versi tidak diketahui");
#endif
}

void checkLineLevels() {
  i2cDetach();
  char buf[200];
  int len = snprintf(buf, sizeof(buf), "INFO,Level pin (pull-down internal):");
  for (int i = 0; i < NUM_CANDIDATE_PINS; i++) {
    int p = CANDIDATE_PINS[i];
    gpio_reset_pin((gpio_num_t)p);
    gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT);
    gpio_set_pull_mode((gpio_num_t)p, GPIO_PULLDOWN_ONLY);
    delay(2);
    int lv = gpio_get_level((gpio_num_t)p);
    parkPin(p);
    if (len > 0 && len < (int)sizeof(buf) - 8) {
      len += snprintf(buf + len, sizeof(buf) - (size_t)len, " G%d=%d", p, lv);
    }
  }
  Serial.println(buf);
  Serial.println("INFO,Arti: 1 = ada pull-up eksternal (kandidat SDA/SCL ADS1115). G8/G9 bisa 1 karena LED & tombol BOOT.");
}

void runDiagnostics() {
  Serial.println("INFO,=== DIAGNOSTIK I2C v2 ===");
  printCoreVersion();
  checkLineLevels();
  Serial.println("INFO,Scan software I2C hanya di pin ber-pull-up (relay tidak disentuh)...");
  if (findADS(true)) {
    printI2COk();
    scanAllADC();
  } else {
    Serial.println("INFO,HASIL: ADS1115 (0x48/0x49) tidak merespons di semua kombinasi pin.");
    Serial.println("INFO,Cek: (1) ADS1115 dapat daya, (2) solderan kaki ADS1115 & header ESP32-C3, (3) jalur SDA/SCL tidak putus setelah PCB dirapikan.");
  }
  applyRelayOutput();
  Serial.println("INFO,=== DIAGNOSTIK SELESAI ===");
}

// ============================================================
// PERINTAH SERIAL
// ============================================================
void handleCommand(String cmd) {
  cmd.trim();
  cmd.toUpperCase();
  if (cmd.length() == 0) return;

  if (cmd == "RELAY" || cmd == "SCAN_RELAY") {
    scanRelayPin();
  } else if (cmd == "ADC" || cmd == "SCAN_ADC") {
    scanAllADC();
  } else if (cmd == "I2C" || cmd == "SCAN_I2C" || cmd == "DIAG") {
    runDiagnostics();
  } else if (cmd.startsWith("ON ")) {
    setRelay(cmd.substring(3).toInt(), true);
  } else if (cmd.startsWith("OFF ")) {
    setRelay(cmd.substring(4).toInt(), false);
  } else if (cmd == "RELAY_ON" && relayPin >= 0) {
    setRelay(relayPin, true);
  } else if (cmd == "RELAY_OFF" && relayPin >= 0) {
    setRelay(relayPin, false);
  }
}

// ============================================================
// SETUP & LOOP
// ============================================================
void setup() {
  // Amankan semua pin sejak awal (relay & pompa dalam kondisi mati, lewati DHT_PIN)
  for (int i = 0; i < NUM_CANDIDATE_PINS; i++) {
    #if ENABLE_DHT22
    if (CANDIDATE_PINS[i] == DHT_PIN) continue;
    #endif
    parkPin(CANDIDATE_PINS[i]);
  }

  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && (millis() - t0) < 4000UL) { delay(10); }
  delay(300);

  Serial.println("INFO,=== E-NOSE v2 (Software I2C) mulai ===");
  printCoreVersion();

  #if ENABLE_DHT22
    dht.begin();
    Serial.printf("INFO,DHT22 aktif di GPIO %d\n", DHT_PIN);
  #else
    Serial.println("INFO,DHT22 nonaktif (belum dipasang - ENABLE_DHT22=0)");
  #endif

  if (findADS(false)) {
    printI2COk();
    scanAllADC();
  } else {
    Serial.println("INFO,ADS1115 tidak terdeteksi saat boot. Menjalankan diagnostik...");
    runDiagnostics();
  }
  applyRelayOutput();

  #if ENABLE_DHT22
    Serial.println("HEADER,MQ2_V,MQ3_V,MQ4_V,MQ135_V,MQ8_V,RELAY,TEMP_C,HUM_PCT");
  #else
    Serial.println("HEADER,MQ2_V,MQ3_V,MQ4_V,MQ135_V,MQ8_V,RELAY");
  #endif

  lastRetry = millis();
}

void loop() {
  if (Serial.available()) {
    String cmd = Serial.readStringUntil('\n');
    handleCommand(cmd);
  }

  unsigned long now = millis();

  // Belum ketemu ADS1115 -> coba ulang otomatis
  if (foundSDA < 0) {
    if (now - lastRetry >= RETRY_INTERVAL_MS) {
      lastRetry = now;
      retryCount++;
      bool ok = findADS(false);
      applyRelayOutput();
      if (ok) {
        printI2COk();
        scanAllADC();
        failStreak = 0;
      } else {
        Serial.printf("INFO,ADS1115 belum terdeteksi (percobaan %lu). Ketik SCAN_I2C untuk diagnostik.\n", retryCount);
      }
    }
    #if ENABLE_DHT22
      // Sensor MQ belum bisa dibaca, tapi DHT22 tetap dikirim ke dashboard:
      //   ENV,TEMP_C,HUM_PCT
      if (readDhtIfDue(now) && lastTempC > -100.0f && lastHumPct >= 0.0f) {
        Serial.printf("ENV,%.1f,%.1f\n", lastTempC, lastHumPct);
      }
    #endif
    return;
  }

  if (now - lastRead < SAMPLE_INTERVAL_MS) return;
  lastRead = now;

  float vMQ2   = readADS1115(CH_MQ2_ADDR,   CH_MQ2_PIN);
  float vMQ3   = readADS1115(CH_MQ3_ADDR,   CH_MQ3_PIN);
  float vMQ4   = readADS1115(CH_MQ4_ADDR,   CH_MQ4_PIN);
  float vMQ135 = readADS1115(CH_MQ135_ADDR, CH_MQ135_PIN);
  float vMQ8   = readADS1115(CH_MQ8_ADDR,   CH_MQ8_PIN);

  bool f2 = (vMQ2 <= -0.9f), f3 = (vMQ3 <= -0.9f), f4 = (vMQ4 <= -0.9f);
  bool f135 = (vMQ135 <= -0.9f), f8 = (vMQ8 <= -0.9f);

  // Semua gagal -> koneksi I2C hilang, cari ulang
  if (f2 && f3 && f4 && f135 && f8) {
    failStreak++;
    if (failStreak >= 5) {
      Serial.println("INFO,Koneksi ADS1115 hilang. Mencari ulang...");
      i2cDetach();
      foundSDA = -1;
      foundSCL = -1;
      lastRetry = now - RETRY_INTERVAL_MS;
      failStreak = 0;
    }
    return;
  }
  failStreak = 0;

  // Sebagian gagal -> jangan kirim DATA agar dataset tetap bersih
  if (f2 || f3 || f4 || f135 || f8) {
    if (now - lastPartialWarn >= PARTIAL_WARN_MS) {
      lastPartialWarn = now;
      Serial.printf("INFO,Sebagian sensor gagal dibaca: MQ2=%.3f MQ3=%.3f MQ4=%.3f MQ135=%.3f MQ8=%.3f\n",
                    vMQ2, vMQ3, vMQ4, vMQ135, vMQ8);
    }
    return;
  }

  #if ENABLE_DHT22
    // Baca DHT22 maksimal tiap 2 detik agar stabil; kirim nilai terakhir tiap 1 detik
    readDhtIfDue(now);
    Serial.printf("DATA,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%.1f,%.1f\n",
                  vMQ2, vMQ3, vMQ4, vMQ135, vMQ8, relayState ? 1 : 0, lastTempC, lastHumPct);
  #else
    Serial.printf("DATA,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n",
                  vMQ2, vMQ3, vMQ4, vMQ135, vMQ8, relayState ? 1 : 0);
  #endif
}
