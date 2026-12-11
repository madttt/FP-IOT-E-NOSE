#include <Arduino.h>
#include <DHT.h>

// ============================================================
// TES DHT22 / AM2302 SAJA (tanpa ADS1115, tanpa MQ)
// ESP32-C3 SuperMini — PCB E-NOSE 6 MQ V1.0
// ------------------------------------------------------------
// Library: "DHT sensor library" (Adafruit) + "Adafruit Unified Sensor"
//
// Kabel modul DHT22 (3 pin: +  out  -):
//   +   -> 3V3   (JANGAN 5V: modul punya pull-up ke "+", jadi pin
//                 out ikut 5V, sedangkan GPIO ESP32-C3 maks 3.3V)
//   out -> GPIO bebas (lihat DHT_PIN di bawah)
//   -   -> GND
//
// Mode:
//   DHT_PIN = -1  -> SCAN: coba semua GPIO, laporkan pin yang menjawab.
//   DHT_PIN = n   -> baca terus dari GPIO n setiap 2 detik.
//
// Saat SCAN, lepas dulu daya pompa (12V / baterai) agar relay
// tidak ikut terpicu ketika pin relay ikut dicoba.
// ============================================================

#define DHT_PIN  4           // -1 = mode SCAN; 4 = sudah ditemukan & terverifikasi
#define DHT_TYPE DHT22

// GPIO yang aman dicoba di ESP32-C3 SuperMini (18/19 = USB, dilewati).
// GPIO 8 = LED biru & strapping, GPIO 9 = tombol BOOT: dicoba paling akhir.
const int SCAN_PINS[] = {4, 3, 5, 10, 0, 1, 2, 6, 7, 20, 21, 8, 9};
const int NUM_SCAN_PINS = sizeof(SCAN_PINS) / sizeof(SCAN_PINS[0]);

static void parkPin(int pin) {
  pinMode(pin, INPUT_PULLDOWN);   // aman untuk relay: tidak ditarik HIGH
}

// Coba baca DHT22 di satu pin; true jika data valid.
bool tryPin(int pin, float &t, float &h) {
  DHT probe(pin, DHT_TYPE);
  probe.begin();
  delay(50);
  t = probe.readTemperature(false, true);   // force = true
  h = probe.readHumidity(false);            // pakai hasil baca yang sama
  parkPin(pin);
  return !isnan(t) && !isnan(h) && h >= 0 && h <= 100;
}

void scanAllPins() {
  Serial.println("=== SCAN DHT22 di semua GPIO ===");
  int found = -1;
  for (int i = 0; i < NUM_SCAN_PINS; i++) {
    int p = SCAN_PINS[i];
    float t, h;
    bool ok = false;
    // DHT22 kadang gagal di bacaan pertama -> coba 2x
    for (int k = 0; k < 2 && !ok; k++) {
      ok = tryPin(p, t, h);
      if (!ok) delay(2100);
    }
    if (ok) {
      Serial.printf("  GPIO %2d : OK  -> %.1f C, %.1f %%RH\n", p, t, h);
      if (found < 0) found = p;
    } else {
      Serial.printf("  GPIO %2d : -\n", p);
    }
  }
  if (found >= 0) {
    Serial.printf(">>> DHT22 ditemukan di GPIO %d.\n", found);
    Serial.printf(">>> Isi #define DHT_PIN %d di enose_esp32c3_v2.ino\n", found);
  } else {
    Serial.println(">>> Tidak ada pin yang menjawab. Cek: + ke 3V3, - ke GND,");
    Serial.println("    kabel out benar-benar masuk ke pin GPIO (bukan terminal daya).");
  }
  Serial.println("Scan ulang 10 detik lagi...\n");
}

#if DHT_PIN >= 0
DHT dht(DHT_PIN, DHT_TYPE);
#endif

void setup() {
  for (int i = 0; i < NUM_SCAN_PINS; i++) parkPin(SCAN_PINS[i]);
  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 4000) delay(10);
  delay(300);
  Serial.println("\n=== TES DHT22 ===");
#if DHT_PIN >= 0
  dht.begin();
  Serial.printf("Mode baca tetap: GPIO %d\n", DHT_PIN);
#else
  Serial.println("Mode SCAN (DHT_PIN = -1)");
#endif
  delay(2000);   // DHT22 butuh ~1-2 detik setelah diberi daya
}

void loop() {
#if DHT_PIN >= 0
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    Serial.println("Gagal baca DHT22 (NaN) — cek kabel / pin.");
  } else {
    float hi = dht.computeHeatIndex(t, h, false);
    Serial.printf("Suhu: %.1f C | Kelembapan: %.1f %%RH | Heat index: %.1f C\n", t, h, hi);
  }
  delay(2000);   // DHT22 maksimal 1 bacaan per 2 detik
#else
  scanAllPins();
  delay(10000);
#endif
}
