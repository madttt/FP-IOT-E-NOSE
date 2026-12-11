#include <Arduino.h>

// ============================================================
// CEK PIN + CEK RESPON DHT22 (diagnostik kabel)
// 1) Level semua GPIO dengan pull-down internal:
//    pin "out" DHT22 yang tersambung & diberi daya akan terbaca 1
//    (modul DHT22 punya resistor pull-up ke "+").
//    Baseline tanpa DHT: G2 G6 G7 G8 G9 = 1, lainnya 0.
// 2) Kirim sinyal "bangun" ke DHT22 di TEST_PIN dan ukur apakah
//    sensor membalas (menarik jalur LOW ~80 us lalu HIGH ~80 us).
// ============================================================

#define TEST_PIN 4

const int PINS[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21};
const int N = sizeof(PINS) / sizeof(PINS[0]);

// Tunggu sampai level pin != level, maksimal timeoutUs. Return durasi (us) atau -1.
long waitWhile(int pin, int level, unsigned long timeoutUs) {
  unsigned long t0 = micros();
  while (digitalRead(pin) == level) {
    if (micros() - t0 > timeoutUs) return -1;
  }
  return (long)(micros() - t0);
}

void dhtHandshake(int pin) {
  pinMode(pin, INPUT_PULLUP);
  delay(5);
  int idle = digitalRead(pin);
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  delay(2);                       // start signal >1 ms
  pinMode(pin, INPUT_PULLUP);     // lepas jalur
  noInterrupts();
  long a = waitWhile(pin, HIGH, 200);   // sensor harus tarik LOW dalam 20-40 us
  long b = (a >= 0) ? waitWhile(pin, LOW, 200) : -1;   // LOW ~80 us
  long c = (b >= 0) ? waitWhile(pin, HIGH, 200) : -1;  // HIGH ~80 us
  interrupts();
  Serial.printf("Handshake GPIO %d: idle=%d  tunggu=%ld us  LOW=%ld us  HIGH=%ld us  -> %s\n",
                pin, idle, a, b, c,
                (a >= 0 && b > 40 && c > 40) ? "SENSOR MENJAWAB" : "tidak ada jawaban");
}

void setup() {
  Serial.begin(115200);
  unsigned long t0 = millis();
  while (!Serial && millis() - t0 < 4000) delay(10);
  delay(1500);
  Serial.println("\n=== CEK PIN + DHT22 ===");
}

void loop() {
  String s = "Level (pull-down):";
  for (int i = 0; i < N; i++) {
    int p = PINS[i];
    if (p == TEST_PIN) continue;
    pinMode(p, INPUT_PULLDOWN);
  }
  pinMode(TEST_PIN, INPUT_PULLDOWN);
  delay(5);
  for (int i = 0; i < N; i++) {
    s += " G" + String(PINS[i]) + "=" + String(digitalRead(PINS[i]));
  }
  Serial.println(s);

  // Tegangan di TEST_PIN dengan pull-down internal (~45k):
  //  ~2.5-2.9 V -> lewat resistor pull-up modul (kabel di pin "out": benar)
  //  ~3.2-3.3 V -> langsung ke 3V3 (kabel kemungkinan di pin "+": salah)
  //  ~0 V       -> kabel tidak tersambung
  pinMode(TEST_PIN, INPUT_PULLDOWN);
  delay(5);
  uint32_t mvDown = analogReadMilliVolts(TEST_PIN);
  pinMode(TEST_PIN, INPUT);
  delay(5);
  uint32_t mvFloat = analogReadMilliVolts(TEST_PIN);
  Serial.printf("Tegangan GPIO %d: pull-down=%lu mV, mengambang=%lu mV -> %s\n", TEST_PIN,
                (unsigned long)mvDown, (unsigned long)mvFloat,
                mvDown < 300 ? "TIDAK TERSAMBUNG" :
                mvDown > 3100 ? "LANGSUNG KE 3V3 (kabel di pin +?)" : "lewat pull-up modul (pin out OK)");
  dhtHandshake(TEST_PIN);

  // Tes "kabel - salah pin": tarik G6 / G7 (jalur SCL/SDA di J2) ke 0 V
  // seolah-olah GND. Jika sensor baru menjawab di sini, kabel "-" DHT22
  // ternyata tertancap di pin SCL/SDA, bukan GND.
  const int alt[] = {6, 7};
  for (int i = 0; i < 2; i++) {
    pinMode(alt[i], OUTPUT);
    digitalWrite(alt[i], LOW);
    delay(1500);                    // beri waktu DHT22 menyala
    Serial.printf("  [G%d dibuat GND] ", alt[i]);
    dhtHandshake(TEST_PIN);
    pinMode(alt[i], INPUT_PULLDOWN);
  }
  Serial.println();
  delay(2500);
}
