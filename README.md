# Smart Hydroponics ESP32 (MQTT EMQX)

Firmware ESP32 untuk memantau tanaman selada hidroponik: membaca **pH, TDS/EC, suhu, dan kelembapan**, menampilkannya di LCD 20x4, lalu mengirim data ke **EMQX Cloud (MQTT + TLS)**. Backend Flask menerima data tersebut, memprediksi umur tanaman (growth days) dengan Random Forest, dan mengirim hasilnya kembali ke ESP32 untuk ditampilkan di LCD.

> Sistem ini hanya **memantau dan memprediksi**. Tidak ada kontrol otomatis terhadap pompa atau pemberian nutrisi.

## Arsitektur

```
Sensor (pH, TDS, DHT22)
        |
     ESP32 ---- LCD I2C 20x4
        |
        | MQTT over TLS (port 8883)
        v
   EMQX Cloud
        |
        v
  Flask backend  -->  Random Forest (growth days)  -->  Dashboard web (React)
        |
        +--> publish prediksi --> ESP32 (tampil di LCD)
```

## Fitur

- Pembacaan ADC stabil: dummy read, 30 sampel, **trimmed mean** (buang 25% terendah dan tertinggi), lalu filter **EMA** (alpha 0,15).
- pH dihitung dengan kalibrasi dua titik (buffer 4,01 dan 6,86).
- TDS/EC dari tegangan sensor dengan kompensasi suhu dan faktor kalibrasi `K` yang tersimpan di flash (`Preferences`).
- Kirim data sensor ke MQTT tiap 5 detik, hanya jika semua nilai valid.
- Terima prediksi umur tanaman dari backend lewat topik MQTT.
- Koneksi TLS dengan sertifikat CA dan sinkronisasi waktu NTP (WIB).
- Reconnect WiFi dan MQTT otomatis tanpa memblokir loop.
- Perintah kalibrasi lewat Serial Monitor.

## Perangkat Keras

| Komponen | Keterangan |
|---|---|
| ESP32 | Mikrokontroler utama |
| Sensor pH analog | Output tegangan ke ADC |
| Sensor TDS analog | Output tegangan ke ADC |
| DHT22 | Suhu dan kelembapan udara |
| LCD I2C 20x4 | Alamat `0x27` |

### Pin

| Fungsi | GPIO |
|---|---|
| Sensor pH | 34 |
| Sensor TDS | 35 |
| DHT22 | 4 |
| LCD SDA | 21 |
| LCD SCL | 22 |

## Library

Install lewat Library Manager Arduino IDE:

- `LiquidCrystal I2C`
- `DHT sensor library` (Adafruit) dan `Adafruit Unified Sensor`
- `PubSubClient`

Bawaan board ESP32: `WiFi`, `WiFiClientSecure`, `Preferences`.

Board: **ESP32** (Arduino core untuk ESP32). Baud serial: **115200**.

## Konfigurasi

Ubah bagian berikut di awal file `.ino`:

```cpp
#define WIFI_SSID      "NAMA_WIFI"
#define WIFI_PASSWORD  "PASSWORD_WIFI"

#define MQTT_HOST      "xxxx.emqxsl.com"   // EMQX: Overview -> Connection Address
#define MQTT_PORT      8883
#define MQTT_USER      "USERNAME"
#define MQTT_PASS      "PASSWORD"
#define MQTT_USE_TLS   1

#define TOPIC_SENSORS   "kelompokjosjis/sensors"
#define TOPIC_PREDIKSI  "kelompokjosjis/prediksi"
```

**Sertifikat CA:** unduh dari EMQX (Overview -> Download CA Certificate), lalu tempel isinya ke variabel `EMQX_CA_CERT`. Untuk uji coba tanpa verifikasi sertifikat, ganti `espClient.setCACert(EMQX_CA_CERT);` dengan `espClient.setInsecure();`.

> **Keamanan:** jangan commit SSID, password WiFi, dan kredensial MQTT asli ke GitHub. Simpan di file terpisah yang masuk `.gitignore` (misalnya `secrets.h`) dan sertakan `secrets.example.h` berisi nilai contoh.

## Kalibrasi

### pH (dua titik)

Isi tegangan hasil pengukuran buffer pada probe yang sudah stabil:

```cpp
float V4 = 1.876f; // tegangan di buffer pH 4,01
float V7 = 1.700f; // tegangan di buffer pH 6,86
```

Nilai di atas hanya contoh dan harus diganti dengan hasil kalibrasi probe milikmu. Tegangan terbaca di Serial Monitor pada kolom `V=`. `V9` dan `PH_B` sudah tidak dipakai di perhitungan.

Set `PH_PROBE_READY = false` jika probe belum terpasang atau terkalibrasi. LCD akan menampilkan tegangan mentah sebagai pengganti nilai pH.

### TDS/EC

Celupkan probe ke larutan standar EC yang diketahui, tunggu stabil, lalu kirim lewat Serial Monitor:

```
cal 1413
```

Faktor `K` dihitung dan disimpan permanen. Kompensasi suhu memakai suhu air konstan:

```cpp
const float SUHU_AIR_ASUMSI = 27.0f; // sesuaikan dengan suhu air tandon (°C)
```

Samakan nilai ini dengan suhu larutan saat kalibrasi.

### Perintah Serial

| Perintah | Fungsi |
|---|---|
| `status` | Cetak pembacaan sensor saat ini |
| `kreset` | Reset faktor kalibrasi `K` ke 1,0 |
| `cal <EC_uS_cm>` | Kalibrasi TDS/EC dengan larutan standar |

## Tampilan LCD

```
pH:6.85 TDS:820ppm
EC:1640 uS/cm
Suhu:30.2C
RH:84% Umur:26hr
```

Jika pH tidak valid, baris 1 menampilkan tegangan probe (`V:1.650 TDS:...`).

## Format Data MQTT

**Publish** ke `kelompokjosjis/sensors` (tiap 5 detik):

```json
{"temperature":28.30,"humidity":85.6,"tds":88,"ph":7.01}
```

**Subscribe** ke `kelompokjosjis/prediksi` (dari backend):

```json
{"predicted_growth_days": 26}
```

## Cara Menjalankan

1. Pasang perangkat sesuai tabel pin.
2. Isi konfigurasi WiFi, MQTT, dan sertifikat CA.
3. Pilih board ESP32, lalu upload ke ESP32.
4. Buka Serial Monitor (115200). Pastikan muncul `Terhubung!`, `Waktu tersinkron.`, dan `[MQTT] terhubung`.
5. Cek di EMQX (Diagnostics -> MQTT Client) bahwa topik `kelompokjosjis/sensors` menerima data.
6. Jalankan backend Flask agar prediksi umur tanaman kembali ke LCD.

## Troubleshooting

| Gejala | Kemungkinan penyebab |
|---|---|
| `Waktu gagal tersinkron` atau MQTT `rc=-2` | NTP belum sinkron, TLS menolak sertifikat. Pastikan WiFi punya internet. |
| `[MQTT] gagal, rc=5` | Username atau password MQTT salah. |
| `Sensor belum valid; skip kirim` | Salah satu nilai (pH, TDS, suhu, kelembapan) belum valid, misalnya DHT22 belum terbaca. |
| `Umur:--` di LCD | Backend belum berjalan atau belum publish ke topik prediksi. |
| Nilai pH ngawur atau melompat | Probe belum stabil, kalibrasi belum sesuai, atau probe TDS ikut tercelup di air yang sama saat mengukur pH. |
| `Gagal koneksi WiFi` | SSID atau password salah (cek spasi tersembunyi), atau sinyal lemah. |

## Keterbatasan

- Suhu yang dibaca dan dikirim adalah **suhu udara (DHT22)**, bukan suhu air. Kompensasi TDS memakai suhu air konstan, bukan hasil pengukuran.
- Probe pH dan TDS yang tercelup bersamaan dapat saling mengganggu pembacaan pH.
- Akurasi pH dan TDS bergantung pada kalibrasi dan kondisi probe.
- Model prediksi umur tanaman sangat dipengaruhi suhu, sehingga perubahan suhu ruangan langsung menggeser hasil prediksi.

## Struktur Repo (saran)

```
.
├── smart_hydroponics_emqx/
│   └── smart_hydroponics_emqx.ino
├── secrets.example.h
├── .gitignore
└── README.md
```

## Lisensi

Tambahkan lisensi sesuai kebutuhan (misalnya MIT).
