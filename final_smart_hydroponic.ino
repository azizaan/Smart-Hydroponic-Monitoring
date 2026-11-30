#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <Preferences.h>
#include <DHT.h>
#include <math.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <PubSubClient.h>

// =====================================================
// KONFIGURASI PIN ESP32
// =====================================================
const int PH_PIN      = 34;
const int TDS_PIN     = 35;
const int ONEWIRE_PIN = 16;
const int DHT_PIN     = 4;

#define DHT_TYPE DHT22

// LCD I2C 20x4
const int LCD_SDA = 21;
const int LCD_SCL = 22;
const uint8_t LCD_ADDRESS = 0x27;

// ============================================================================
// KONFIGURASI KALIBRASI pH
// ============================================================================
const float PH_A = 4.01f;
const float PH_N = 6.86f;
const float PH_B = 9.18f;

float V4 = 1.876f; // Tegangan rata-rata buffer 4.01
float V7 = 1.700f; // Tegangan rata-rata buffer 6.86
float V9 = 1.614f;

// FALSE selama probe masih kering/tidak terhubung.
// Ubah menjadi TRUE setelah probe terpasang, tercelup,
// dan kalibrasi sudah diverifikasi.
const bool PH_PROBE_READY = true;

// ============================================================================
// KONFIGURASI JARINGAN (WIRELESS) & FLASK BACKEND
// ============================================================================
#define WIFI_SSID      "hahay"
#define WIFI_PASSWORD  "yatimsukses"

#define SERVER_IP      "10.237.115.194"
#define SERVER_PORT    5000

// ============================================================================
// OBJEK SENSOR DAN PERANGKAT
// ============================================================================
LiquidCrystal_I2C lcd(LCD_ADDRESS, 20, 4);

OneWire oneWire(ONEWIRE_PIN);
DallasTemperature ds18b20(&oneWire);

DHT dht(DHT_PIN, DHT_TYPE);

Preferences prefs;

// =====================================================
// VARIABEL SENSOR
// =====================================================
float suhuAir = NAN;
float suhuUdara = NAN;
float kelembapan = NAN;

float teganganPH = NAN;
float nilaiPH = NAN;

float teganganTDS = NAN;
float ecRawLast = NAN;
float ec = NAN;
float tds = NAN;

float K = 1.0f;

bool dsOK = false;
bool dhtOK = false;

// Status kompensasi TDS
bool kompensasiSuhuAktual = false;

// =====================================================
// TIMER
// =====================================================
unsigned long timerDHT = 0;
unsigned long timerDS = 0;
unsigned long timerLCD = 0;
unsigned long timerSerial = 0;

const unsigned long INTERVAL_DHT = 2500;
const unsigned long INTERVAL_DS = 1000;
const unsigned long INTERVAL_LCD = 1000;
const unsigned long INTERVAL_SERIAL = 2000;


// Variabel penampung filter EMA
float teganganPHFiltered = -1.0f;
float teganganTDSFiltered = -1.0f;

// =====================================================
// PEMBACAAN TEGANGAN ADC
// Menggunakan median sederhana untuk mengurangi noise.
// =====================================================
// =====================================================
// PEMBACAAN TEGANGAN ADC DENGAN DUMMY READ & TRIMMED MEAN
// =====================================================
float readVoltage(int pin) {
  // Dummy read untuk mengosongkan sisa muatan ADC ESP32
  analogReadMilliVolts(pin);
  delayMicroseconds(200);

  const int N = 30; // Ambil 30 sampel
  int sampel[N];

  for (int i = 0; i < N; i++) {
    sampel[i] = analogReadMilliVolts(pin);
    delay(2);
  }

  // Urutkan sampel (Bubble Sort)
  for (int i = 0; i < N - 1; i++) {
    for (int j = i + 1; j < N; j++) {
      if (sampel[j] < sampel[i]) {
        int temp = sampel[i];
        sampel[i] = sampel[j];
        sampel[j] = temp;
      }
    }
  }

  // Trimmed Mean: Buang 25% nilai terendah dan 25% nilai tertinggi
  long sum = 0;
  int startIdx = N / 4;        // Indeks 7
  int endIdx   = N - (N / 4);  // Indeks 22
  int count    = 0;

  for (int i = startIdx; i < endIdx; i++) {
    sum += sampel[i];
    count++;
  }

  return (sum / (float)count) / 1000.0f;
}

// =====================================================
// PERHITUNGAN pH
// =====================================================
float hitungPH(float v) {
  if (!isfinite(v)) {
    return NAN;
  }

  // Hindari pembagian dengan nol
  if (fabsf(V4 - V7) < 0.001f ||
      fabsf(V9 - V7) < 0.001f) {
    return NAN;
  }

  float ph;

  if (v >= V7) {
    ph = PH_N +
         ((PH_A - PH_N) / (V4 - V7)) * (v - V7);
  } else {
    ph = PH_N +
         ((PH_B - PH_N) / (V9 - V7)) * (v - V7);
  }

  // Rentang ini adalah pemeriksaan kewajaran,
  // bukan bukti bahwa sensor sudah terkalibrasi.
  if (!isfinite(ph) || ph < 0.0f || ph > 14.0f) {
    return NAN;
  }

  return ph;
}

// =====================================================
// BACA DS18B20
// =====================================================
void bacaSuhuAir() {
  ds18b20.requestTemperatures();

  float t = ds18b20.getTempCByIndex(0);

  dsOK = (
    isfinite(t) &&
    t != DEVICE_DISCONNECTED_C &&
    t >= -55.0f &&
    t <= 125.0f
  );

  suhuAir = dsOK ? t : NAN;
}

// =====================================================
// BACA DHT22
// =====================================================
void bacaDHT() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  dhtOK = (
    isfinite(t) &&
    isfinite(h) &&
    t >= -40.0f &&
    t <= 80.0f &&
    h >= 0.0f &&
    h <= 100.0f
  );

  if (dhtOK) {
    suhuUdara = t;
    kelembapan = h;
  } else {
    suhuUdara = NAN;
    kelembapan = NAN;
  }
}

// =====================================================
// BACA pH
// =====================================================
// =====================================================
// BACA pH (DENGAN EMA LOW-PASS FILTER)
// =====================================================
void bacaPH() {
  float vRaw = readVoltage(PH_PIN);

  if (!isfinite(vRaw)) return;

  // Filter EMA: alpha 0.15 membuat pembacaan sangat stabil
  // (Ubah ke 0.10 jika masih bergetar, atau 0.25 jika ingin lebih responsif)
  if (teganganPHFiltered < 0.0f) {
    teganganPHFiltered = vRaw; // Inisialisasi awal
  } else {
    const float alpha = 0.15f;
    teganganPHFiltered = (alpha * vRaw) + ((1.0f - alpha) * teganganPHFiltered);
  }

  teganganPH = teganganPHFiltered;

  if (PH_PROBE_READY) {
    nilaiPH = hitungPH(teganganPH);
  } else {
    nilaiPH = NAN;
  }
}

// =====================================================
// BACA TDS DAN EC (DENGAN EMA LOW-PASS FILTER)
// =====================================================
void bacaTDS() {
  float vRaw = readVoltage(TDS_PIN);

  if (!isfinite(vRaw)) return;

  if (teganganTDSFiltered < 0.0f) {
    teganganTDSFiltered = vRaw;
  } else {
    const float alpha = 0.15f;
    teganganTDSFiltered = (alpha * vRaw) + ((1.0f - alpha) * teganganTDSFiltered);
  }

  teganganTDS = teganganTDSFiltered;

  float suhuKomp = dsOK ? suhuAir : 25.0f;
  kompensasiSuhuAktual = dsOK;

  float faktorSuhu = 1.0f + 0.02f * (suhuKomp - 25.0f);
  float vKomp = teganganTDS / faktorSuhu;

  float ecRaw;
  if (!isfinite(vKomp) || vKomp < 0.02f) {
    ecRaw = 0.0f;
  } else {
    ecRaw = 133.42f * vKomp * vKomp * vKomp
          - 255.86f * vKomp * vKomp
          + 857.39f * vKomp;
  }

  if (!isfinite(ecRaw) || ecRaw < 0.0f) {
    ecRaw = NAN;
  }

  ecRawLast = ecRaw;

  if (isfinite(ecRawLast)) {
    ec = ecRawLast * K;
    tds = ec * 0.5f;
  } else {
    ec = NAN;
    tds = NAN;
  }
}

// =====================================================
// LCD: TULIS MAKSIMUM 20 KARAKTER PER BARIS
// =====================================================
void tulisLCD(int baris, const char* teks) {
  char buffer[21];

  snprintf(buffer, sizeof(buffer), "%-20.20s", teks);

  lcd.setCursor(0, baris);
  lcd.print(buffer);
}

// =====================================================
// UPDATE LCD
// =====================================================
void updateLCD() {
  char baris[32];

  // Baris 1: pH dan TDS
  if (PH_PROBE_READY && isfinite(nilaiPH)) {
    if (isfinite(tds)) {
      snprintf(baris, sizeof(baris),
               "pH:%.2f TDS:%.0fppm",
               nilaiPH, tds);
    } else {
      snprintf(baris, sizeof(baris),
               "pH:%.2f TDS:ERR", nilaiPH);
    }
  } else {
    snprintf(baris, sizeof(baris),
             "pH:WAIT TDS:%.0fppm",
             isfinite(tds) ? tds : 0.0f);
  }

  tulisLCD(0, baris);

  // Baris 2: EC
  if (isfinite(ec)) {
    snprintf(baris, sizeof(baris),
             "EC:%.0f uS/cm", ec);
  } else {
    snprintf(baris, sizeof(baris), "EC:ERR");
  }

  tulisLCD(1, baris);

  // Baris 3: suhu air dan udara
  char air[11];
  char udara[11];

  if (dsOK) {
    snprintf(air, sizeof(air), "W:%.1fC", suhuAir);
  } else {
    snprintf(air, sizeof(air), "W:ERR");
  }

  if (dhtOK) {
    snprintf(udara, sizeof(udara), "A:%.1fC", suhuUdara);
  } else {
    snprintf(udara, sizeof(udara), "A:ERR");
  }

  snprintf(baris, sizeof(baris), "%s %s", air, udara);
  tulisLCD(2, baris);

  // Baris 4: kelembapan dan status
  if (dhtOK) {
    snprintf(baris, sizeof(baris), "RH:%.0f%%", kelembapan);
  } else {
    snprintf(baris, sizeof(baris), "RH:ERR");
  }

  tulisLCD(3, baris);
}

// =====================================================
// SERIAL MONITOR
// =====================================================
void tampilkanSerial() {
  Serial.printf(
    "Air=%s",
    dsOK ? "OK" : "ERROR"
  );

  if (dsOK) {
    Serial.printf("(%.2fC)", suhuAir);
  }

  Serial.printf(" | DHT=%s", dhtOK ? "OK" : "ERROR");

  if (dhtOK) {
    Serial.printf("(Ta=%.1fC RH=%.1f%%)",
                  suhuUdara, kelembapan);
  }

  Serial.print(" | ");

  if (PH_PROBE_READY && isfinite(nilaiPH)) {
    Serial.printf("pH=%.2f V=%.3f",
                  nilaiPH, teganganPH);
  } else {
    Serial.printf("pH=INVALID V=%.3f",
                  teganganPH);
  }

  if (isfinite(ec) && isfinite(tds)) {
    Serial.printf(
      " | TDS=%.0fppm EC=%.0fuS/cm Vtds=%.3f",
      tds, ec, teganganTDS
    );
  } else {
    Serial.print(" | TDS/EC=ERROR");
  }

  Serial.printf(
    " | Kompensasi suhu=%s | K=%.3f\n",
    kompensasiSuhuAktual ? "AKTUAL" : "ASUMSI_25C",
    K
  );
}

// =====================================================
// PERINTAH SERIAL
//
// cal <nilai EC standar dalam uS/cm>
// kreset
// status
// =====================================================
void prosesSerial() {
  if (!Serial.available()) {
    return;
  }

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();

  if (cmd == "status") {
    tampilkanSerial();
    return;
  }

  if (cmd == "kreset") {
    K = 1.0f;
    prefs.putFloat("k", K);

    Serial.println("K direset ke 1.0");
    return;
  }

  if (cmd.startsWith("cal ")) {
    float target = cmd.substring(4).toFloat();

    if (!isfinite(target) ||
        target <= 0.0f ||
        !isfinite(ecRawLast) ||
        ecRawLast <= 0.0f) {
      Serial.println(
        "Gagal kalibrasi: periksa target, probe, dan EC."
      );
      return;
    }

    // Gunakan hanya saat probe berada dalam larutan
    // standar EC dengan nilai yang diketahui.
    K = target / ecRawLast;

    if (!isfinite(K) || K <= 0.0f) {
      K = prefs.getFloat("k", 1.0f);
      Serial.println("Gagal: faktor kalibrasi tidak valid.");
      return;
    }

    prefs.putFloat("k", K);

    Serial.printf(
      "Faktor K tersimpan: %.4f\n", K
    );

    Serial.println(
      "Pastikan target sesuai nilai standar pada suhu pengukuran."
    );
    return;
  }

  Serial.println("Perintah: status, kreset, cal <EC_uS_cm>");
}

// Timer terpisah untuk pH dan TDS
unsigned long timerPH = 0;
unsigned long timerTDS = 0;

const unsigned long INTERVAL_PH  = 1000; // Baca pH tiap 1 detik
const unsigned long INTERVAL_TDS = 2000; // Baca TDS tiap 2 detik

// ============================================================================
// KIRIM DATA SENSOR KE FLASK (HTTP POST)
// ============================================================================
bool kirimDataKeFlask(float temperature, float humidity, float tdsVal, float phVal) {
  WiFiClient client;
  HTTPClient http;

  if (WiFi.status() != WL_CONNECTED) {
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    unsigned long t0 = millis();
    // PERBAIKAN: Tambahkan operator minus '-' pada millis() - t0
    while (millis() - t0 < 5000 && WiFi.status() != WL_CONNECTED) {
      delay(200);
    }
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("Wifi tidak terkoneksi; skip kirim data");
      return false;
    }
  }

  // PERBAIKAN: Gunakan operator '+' untuk penggabungan String
  String url = "http://" + String(SERVER_IP) + ":" + String(SERVER_PORT) + "/api/sensors";
  
  http.begin(client, url);
  http.addHeader("Content-Type", "application/json");

  String payload = "{\"temperature\": " + String(temperature, 2) +
                   ", \"humidity\": " + String(humidity, 1) +
                   ", \"tds\": " + String(tdsVal, 0) +
                   ", \"ph\": " + String(phVal, 2) + "}";

  int httpCode = http.POST(payload);

  bool success = false;
  if (httpCode > 0) {
    String response = http.getString();
    int idx = response.indexOf("predicted_growth_days");
    if (idx >= 0) {
      int start = response.indexOf(":", idx);
      int end = response.indexOf(",", start);
      if (end < 0) end = response.indexOf("}", start);
      Serial.print("[FLASK] ");
      Serial.print(response.substring(start + 1, end));
      Serial.println(" hari");
      success = true;
    } else {
      Serial.print("[FLASK] response: ");
      Serial.println(response);
    }
  } else {
    Serial.printf("[FLASK] request gagal, code=%d\n", httpCode);
    if (httpCode == HTTP_CODE_NOT_FOUND) {
      Serial.println("Cek kembali URL & masa aktif server Flask.");
    }
  }

  http.end();
  return success;
}

// ============================================================================
// SETUP
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.setTimeout(100);

  analogReadResolution(12);
  analogSetPinAttenuation(PH_PIN, ADC_11db);
  analogSetPinAttenuation(TDS_PIN, ADC_11db);

  pinMode(PH_PIN, INPUT);
  pinMode(TDS_PIN, INPUT);

  Wire.begin(LCD_SDA, LCD_SCL);

  lcd.init();
  lcd.backlight();

  tulisLCD(0, "Smart Hydroponics");
  tulisLCD(1, "Inisialisasi...");
  tulisLCD(2, "Periksa sensor");
  tulisLCD(3, "ESP32");

  ds18b20.begin();
  ds18b20.setResolution(10);
  ds18b20.setWaitForConversion(true);

  dht.begin();

  prefs.begin("tds", false);
  K = prefs.getFloat("k", 1.0f);

  if (!isfinite(K) || K <= 0.0f) {
    K = 1.0f;
  }

  Serial.println();
  Serial.println("=== SMART HYDROPONICS ===");
  Serial.printf("Faktor kalibrasi TDS K=%.4f\n", K);

  Serial.println("Pin pH=34, TDS=35, DS18B20=16, DHT22=4");
  Serial.println("LCD SDA=21, SCL=22");
  Serial.println("Perintah: status | kreset | cal <EC_uS_cm>");

  if (!PH_PROBE_READY) {
    Serial.println(
      "PERINGATAN: pH belum valid. Probe masih dianggap belum siap."
    );
  }

  // Koneksi WiFi
  Serial.print("Menghubungkan WiFi ");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  unsigned long t0 = millis();
  while (millis() - t0 < 8000 && WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Terhubung! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Gagal koneksi WiFi");
  }

  // Baca sensor sekali saat awal
  bacaSuhuAir();
  bacaDHT();
  bacaPH();
  bacaTDS();

  updateLCD();

  timerDS = millis();
  timerDHT = millis();
  timerLCD = millis();
  timerSerial = millis();
}

// =====================================================
// LOOP
// =====================================================
// =====================================================
// LOOP
// =====================================================
void loop() {
  prosesSerial();

  unsigned long sekarang = millis();

  if (sekarang - timerDS >= INTERVAL_DS) {
    timerDS = sekarang;
    bacaSuhuAir();
  }

  if (sekarang - timerDHT >= INTERVAL_DHT) {
    timerDHT = sekarang;
    bacaDHT();
  }

  // Pembacaan pH diselang-seling dengan TDS
  if (sekarang - timerPH >= INTERVAL_PH) {
    timerPH = sekarang;
    bacaPH();
  }

  if (sekarang - timerTDS >= INTERVAL_TDS) {
    timerTDS = sekarang;
    bacaTDS();
  }

  if (sekarang - timerLCD >= INTERVAL_LCD) {
    timerLCD = sekarang;
    updateLCD();
  }

  if (sekarang - timerSerial >= INTERVAL_SERIAL) {
    timerSerial = sekarang;
    tampilkanSerial();
  }

  // Kirim data sensor ke Flask setiap 5 detik
  static unsigned long lastSend = 0;
  if (sekarang - lastSend >= 5000) {
    lastSend = sekarang;
    if (isfinite(nilaiPH) && isfinite(tds) &&
        isfinite(suhuAir) && isfinite(kelembapan)) {
      bool ok = kirimDataKeFlask(suhuAir, kelembapan, tds, nilaiPH);
      if (!ok) {
        Serial.println("Gagal mengirim ke Flask");
      }
    } else {
      Serial.println("Sensor belum valid; skip kirim");
    }
  }

  delay(20);
}