# Catatan Hardware — PCB E-NOSE 6 MQ V1.0

Masalah wiring pada papan dan perbaikannya. Baca ini sebelum menyalakan papan.

## Ringkasan pin (ESP32-C3 SuperMini)

| Fungsi | Pin |
|---|---|
| DHT22 `out` | GPIO 4 |
| DHT22 `+` | J2 3V3 |
| DHT22 `-` | pin **G** ESP32 (langsung) |
| Relay pompa | GPIO 10 (aktif HIGH) |
| ADS1115 | I2C software, dicari otomatis (0x48 & 0x49) |

## 1. GND papan tidak tersambung ke GND ESP32

Dari pabrik, GND papan (J2 GND, ADS1115, sensor MQ) **tidak tersambung** ke pin G ESP32.
Akibatnya ADS1115 tidak terdeteksi dan DHT22 tidak menjawab.

**Perbaikan:** satu kabel dari pin **G** ESP32 ke pin **J2 GND**.
Jangan sampai timah menyentuh pin **5V** di sebelah G.

![Kabel GND](images/board_gnd_wire.png)

DHT22 `-` juga disolder langsung ke pin G ESP32:

![DHT22 GND](images/dht22_gnd_fix.png)

## 2. Papan butuh 5V sendiri

USB laptop hanya menyalakan modul ESP32. LED **PWR** papan mati, ADS1115 tidak terdeteksi, dan sensor MQ tetap dingin.

**Perbaikan:** masukkan 5V lewat terminal hijau **POWER 5V IN**, dari charger HP melalui papan breakout USB-C:

- VCC → sekrup **+5V**
- GND → sekrup **GND**

Kalau benar, LED **PWR** menyala dan sensor MQ terasa hangat setelah sekitar 1 menit.

![USB-C ke terminal](images/usbc_to_terminal.png)

Penting:

- Gunakan **kabel tembaga telanjang** di bawah sekrup. Ujung jumper (housing hitam) tidak terjepit, jadi tidak ada arus.
- Breakout USB-C polos tanpa resistor CC **tidak** mendapat 5V dari charger USB-C ke C. Pakai charger/kabel USB-A ke C.

![Terminal](images/power_terminal_fix.png)

Saat dipakai, USB laptop tetap dicolok ke ESP32 untuk data.

## 3. Sensor MQ

Urutan kanal ADS1115 sesuai firmware:

| Sensor | Kanal | Soket |
|---|---|---|
| MQ-2 | ADC1 (0x48) A0 | S1 |
| MQ-3 | ADC1 A1 | S2 |
| MQ-4 | ADC1 A2 | S3 |
| MQ-135 | ADC1 A3 | S4 |
| — (kosong) | ADC2 (0x49) A0 | S5 |
| MQ-8 | ADC2 A1 | S6 |

Pemanasan (warm-up):

- Sensor baru: sekitar 24 jam menyala sebelum nilainya stabil.
- Setiap sesi: minimal 15–30 menit sebelum mengambil sampel.
- Bandingkan sampel telur **dengan pompa menyala**. Relay ON sedikit menurunkan tegangan sensor.

## 4. Alat bantu

- `dht22_test/` — tes DHT22 (mode scan pin atau baca tetap di GPIO 4).
- `pin_check/` — cek level semua pin dan handshake DHT22.
- `tools/relay_finder.ps1` — menyalakan GPIO satu per satu untuk mencari pin relay.
- Dashboard: jalankan `mulai-dashboard.bat`, lalu buka http://127.0.0.1:3000 di Chrome/Edge.
