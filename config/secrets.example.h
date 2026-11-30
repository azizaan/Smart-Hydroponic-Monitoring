// HydroSmart ESP32 — Template konfigurasi kredensial & broker
// ============================================================
// SALIN FILE INI KE config/secrets.h, lalu ISI dengan nilai nyawa.
// JANGAN commit config/secrets.h ke repo version control!
//
// Langkah:
//   1. Salin ke config/secrets.h
//   2. Ganti WIFI_SSID, WIFI_PASSWORD, MQTT_BROKER_NAME, MQTT_USERNAME, MQTT_PASSWORD
//   3. Set ESP32_SECURE_MODE = 1 (produksi) atau 0 (testing, skip CA verify)
//
// Setelah disimpan, kompilasi ulang.

#ifndef CONFIG_SECRETS_H
#define CONFIG_SECRETS_H

// --- Wi-Fi ---
#define WIFI_SSID     "WifiDepan"
#define WIFI_PASSWORD "1sampai8"

// --- EMQX Broker (MQTT TLS, port 8883) ---
#define MQTT_BROKER_NAME   "k1130062.ala.asia-southeast1.emqxsl.com"
#define MQTT_BROKER_PORT   8883

// --- MQTT Authentication (kosong "" jika tanpa auth) ---
#define MQTT_USERNAME  ""
#define MQTT_PASSWORD  ""

// --- Mode koneksi:
//   ESP32_SECURE_MODE = 1  -> gunakan CA cert (produksi, aman)
//   ESP32_SECURE_MODE = 0  -> lewati verifikasi CA (testing cepat)
#define ESP32_SECURE_MODE 1

#endif // CONFIG_SECRETS_H
