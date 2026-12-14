//  WorldClock
//  ESP32-C3 SuperMini + OLED I2C SH1106 (128x64) + keypad matriks 3x4
//
//  Sumber waktu : NTP via WiFi (fallback: header Date HTTP)
//  Kontrol      : hanya tombol E dan G
//                 E / G  -> toggle halaman (loop):
//                           [1] Realtime lokal (WIB)
//                           [2] Dunia: London + Riyadh
//                           [3] Dunia: Washington + Madrid
//
//  Pin dan pemetaan tombol mengikuti pins.h.

#include <Wire.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include "esp_wifi.h"
#include <time.h>
#include <sys/time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SH110X.h>

#include "pins.h"

// ==================== KONFIGURASI ====================
const char* WIFI_SSID = "Infinix NOTE 50";
const char* WIFI_PASS = "janganlodeh";

#define TZ_LOCAL    "WIB-7"
#define LABEL_LOCAL "JAKARTA"

// Server NTP. Yang ke-3 berupa IP (Cloudflare) supaya tetap jalan
// walaupun DNS hotspot bermasalah.
#define NTP_1 "pool.ntp.org"
#define NTP_2 "time.google.com"
#define NTP_3 "162.159.200.1"

#define BTN_REPEAT_MS   250
#define EPOCH_VALID     1600000000UL   // setelah 2020-09-13
#define WIFI_RETRY_MS   15000UL        // jeda sebelum WiFi.begin() diulang

// ESP32-C3 SuperMini terkenal gagal konek kalau TX power penuh
// (antena/PCB-nya). Menurunkan TX power biasanya langsung memperbaiki.
// Kalau tetap gagal, coba WIFI_POWER_5dBm atau WIFI_POWER_11dBm.
#define WIFI_TX_POWER   WIFI_POWER_8_5dBm
// =====================================================

Adafruit_SH1106G display(OLED_WIDTH, OLED_HEIGHT, &Wire);

struct City {
  const char* name;
  const char* abbr;
  const char* tz;
};

const City CITIES[] = {
  {"LONDON",     "GMT", "GMT0"  },
  {"RIYADH",     "AST", "AST-3" },
  {"WASHINGTON", "EST", "EST5"  },
  {"MADRID",     "CET", "CET-1" },
};
const uint8_t CITY_COUNT  = sizeof(CITIES) / sizeof(CITIES[0]);
const uint8_t WORLD_PAGES = CITY_COUNT / 2;
const uint8_t PAGE_COUNT  = 1 + WORLD_PAGES;

uint8_t page = 0;

// State tombol
bool     ePrev = false, gPrev = false;
uint32_t eTime = 0,     gTime = 0;

// WiFi + time state
bool     wifiStarted      = false;
uint32_t wifiAttemptStart = 0;
bool     sntpStarted      = false;
uint32_t sntpStart        = 0;
uint32_t lastTimeTry      = 0;
uint8_t  timeTryCount     = 0;
bool     dnsFixed         = false;
volatile uint8_t lastDiscReason = 0;

// ----------------------------------------------------
// Keypad

bool readKey(char target) {
  for (uint8_t r = 0; r < KEYPAD_ROWS; ++r) {
    for (uint8_t i = 0; i < KEYPAD_ROWS; ++i) digitalWrite(rowPins[i], HIGH);
    digitalWrite(rowPins[r], LOW);
    delayMicroseconds(20);
    for (uint8_t c = 0; c < KEYPAD_COLS; ++c) {
      if (digitalRead(colPins[c]) == LOW && keypadKeys[r][c] == target) {
        for (uint8_t i = 0; i < KEYPAD_ROWS; ++i) digitalWrite(rowPins[i], HIGH);
        return true;
      }
    }
  }
  for (uint8_t r = 0; r < KEYPAD_ROWS; ++r) digitalWrite(rowPins[r], HIGH);
  return false;
}

// ----------------------------------------------------
// Waktu

bool timeIsValid() {
  return (uint32_t)time(nullptr) > EPOCH_VALID;
}

bool getTimeIn(const char* tz, int& hh, int& mm, int& ss) {
  time_t now = time(nullptr);
  if ((uint32_t)now <= EPOCH_VALID) return false;
  setenv("TZ", tz, 1);
  tzset();
  struct tm t;
  localtime_r(&now, &t);
  hh = t.tm_hour;
  mm = t.tm_min;
  ss = t.tm_sec;
  return true;
}

void formatHM(int hh, int mm, char* out) {
  sprintf(out, "%02d:%02d", hh, mm);
}

// ----------------------------------------------------
// WiFi

const char* reasonText(uint8_t r) {
  switch (r) {
    case 2:   return "auth expire";
    case 8:   return "assoc leave";
    case 15:  return "4way timeout (pass/WPA3?)";
    case 201: return "SSID tidak ditemukan";
    case 202: return "auth gagal (password?)";
    case 203: return "assoc gagal";
    case 204: return "handshake timeout";
    case 205: return "connection fail";
    default:  return "-";
  }
}

void onWiFiEvent(arduino_event_id_t event, arduino_event_info_t info) {
  if (event == ARDUINO_EVENT_WIFI_STA_DISCONNECTED) {
    lastDiscReason = info.wifi_sta_disconnected.reason;
    Serial.printf("[WiFi] putus, reason=%u (%s)\n",
                  lastDiscReason, reasonText(lastDiscReason));
  } else if (event == ARDUINO_EVENT_WIFI_STA_GOT_IP) {
    Serial.printf("[WiFi] dapat IP: %s  RSSI=%d\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI());
  }
}

// Setup radio (dipanggil tiap sebelum WiFi.begin supaya setting tidak hilang).
void wifiPrepare() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.setMinSecurity(WIFI_AUTH_WPA_PSK);        // jangan menolak AP WPA/WPA2 lama
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);     // cari semua channel
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  esp_err_t r = esp_wifi_set_country_code("ID", true);   // channel 1-13
  Serial.printf("set_country_code(ID) = %d\n", r);
  WiFi.setTxPower(WIFI_TX_POWER);
}

void wifiStart() {
  wifiPrepare();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  WiFi.setTxPower(WIFI_TX_POWER);                // beberapa board butuh setelah begin
  wifiStarted      = true;
  wifiAttemptStart = millis();
  Serial.printf("WiFi.begin('%s') -> status=%d\n", WIFI_SSID, WiFi.status());
}

// Scan sekali di awal: tampilkan apakah hotspot terlihat ESP32 dan di channel berapa.
bool wifiScanDiag() {
  Serial.println("Scan WiFi...");
  int n = WiFi.scanNetworks();
  bool found = false;
  for (int i = 0; i < n; ++i) {
    bool hit = (WiFi.SSID(i) == WIFI_SSID);
    Serial.printf("  %s%-24s ch=%2d rssi=%d auth=%d\n", hit ? "*" : " ",
                  WiFi.SSID(i).c_str(), WiFi.channel(i), WiFi.RSSI(i),
                  (int)WiFi.encryptionType(i));
    if (hit) found = true;
  }
  WiFi.scanDelete();
  if (!found) Serial.println("  !! Hotspot TIDAK terlihat oleh ESP32 (cek 2.4GHz / ON / jarak)");
  return found;
}

// Non-blocking. Tidak mematikan radio saat retry (itu penyebab setting hilang).
void wifiEnsure() {
  if (WiFi.status() == WL_CONNECTED) {
    wifiStarted = true;
    return;
  }
  if (!wifiStarted) { wifiStart(); return; }

  if (millis() - wifiAttemptStart < WIFI_RETRY_MS) return;

  Serial.printf("WiFi retry (status=%d, reason=%u %s)\n",
                WiFi.status(), lastDiscReason, reasonText(lastDiscReason));
  WiFi.disconnect(false, false);   // radio tetap hidup
  delay(100);
  wifiStart();
}

// Kalau DNS bawaan hotspot gagal, pakai DNS publik.
void dnsEnsure() {
  if (dnsFixed || WiFi.status() != WL_CONNECTED) return;
  IPAddress ip;
  if (WiFi.hostByName("pool.ntp.org", ip) == 1) {
    dnsFixed = true;
    return;
  }
  Serial.println("DNS hotspot gagal -> pakai 8.8.8.8 / 1.1.1.1");
  WiFi.config(WiFi.localIP(), WiFi.gatewayIP(), WiFi.subnetMask(),
              IPAddress(8, 8, 8, 8), IPAddress(1, 1, 1, 1));
  dnsFixed = true;
}

// Fallback: waktu dari header HTTP "Date".
bool httpTimeSync() {
  WiFiClient client;
  if (!client.connect("www.google.com", 80, 4000)) {
    Serial.println("HTTP: connect gagal");
    return false;
  }

  client.print("HEAD / HTTP/1.1\r\n"
               "Host: www.google.com\r\n"
               "User-Agent: esp32\r\n"
               "Connection: close\r\n\r\n");

  String dateLine;
  uint32_t start = millis();
  while (millis() - start < 5000UL) {
    if (client.available()) {
      String line = client.readStringUntil('\n');
      if (line.startsWith("Date:")) { dateLine = line; break; }
    } else if (!client.connected()) {
      break;
    } else {
      delay(1);
    }
  }
  client.stop();
  if (dateLine.length() < 10) { Serial.println("HTTP: tidak ada header Date"); return false; }

  // "Date: Mon, 13 Oct 2026 11:47:00 GMT"
  struct tm tmv;
  memset(&tmv, 0, sizeof(tmv));
  if (strptime(dateLine.c_str() + 6, "%a, %d %b %Y %H:%M:%S", &tmv) == nullptr) {
    Serial.println("HTTP: parse Date gagal");
    return false;
  }
  setenv("TZ", "UTC0", 1);
  tzset();
  time_t t = mktime(&tmv);
  setenv("TZ", TZ_LOCAL, 1);     // kembalikan zona lokal
  tzset();
  if ((uint32_t)t <= EPOCH_VALID) return false;

  struct timeval now;
  now.tv_sec  = t;
  now.tv_usec = 0;
  settimeofday(&now, nullptr);
  Serial.printf("Waktu dari HTTP: %lu\n", (unsigned long)t);
  return true;
}

// HANYA bekerja saat WiFi connected.
void timeEnsure() {
  if (WiFi.status() != WL_CONNECTED) return;

  dnsEnsure();

  // NTP cukup di-start SEKALI; SNTP di ESP32 resync sendiri tiap jam.
  // (Kode lama memanggil configTzTime berulang -> SNTP ke-reset terus.)
  if (!sntpStarted) {
    configTzTime(TZ_LOCAL, NTP_1, NTP_2, NTP_3);
    sntpStarted = true;
    sntpStart   = millis();
    Serial.println("SNTP started");
    return;
  }

  if (timeIsValid()) return;

  // Beri SNTP 8 detik dulu, lalu fallback HTTP tiap 8 detik.
  if (millis() - sntpStart < 8000UL) return;
  if (lastTimeTry != 0 && millis() - lastTimeTry < 8000UL) return;
  lastTimeTry = millis();

  if (!httpTimeSync()) {
    // Tiap 4x gagal, restart SNTP sekali.
    if ((++timeTryCount % 4) == 0) {
      configTzTime(TZ_LOCAL, NTP_1, NTP_2, NTP_3);
      Serial.println("SNTP restart");
    }
  }
}

// ----------------------------------------------------
// Tampilan

void drawStatus(const char* msg) {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(2);
  display.setCursor(10, 12);
  display.print("WORLD");
  display.setCursor(10, 32);
  display.print("CLOCK");
  display.setTextSize(1);
  display.setCursor(10, 54);
  display.print(msg);
  display.display();
}

void drawLocalPage() {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  int hh = 0, mm = 0, ss = 0;
  bool ok = getTimeIn(TZ_LOCAL, hh, mm, ss);

  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(LABEL_LOCAL);
  const char* status = ok ? "SYNC OK"
                 : (WiFi.status() == WL_CONNECTED ? "SYNC.." : "NO WIFI");
  display.setCursor(OLED_WIDTH - strlen(status) * 6, 0);
  display.print(status);
  display.drawFastHLine(0, 10, OLED_WIDTH, SH110X_WHITE);

  int16_t x1, y1;
  uint16_t w, h;

  char buf[8];
  if (ok) formatHM(hh, mm, buf); else strcpy(buf, "--:--");
  display.setTextSize(4);
  display.getTextBounds(buf, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((OLED_WIDTH - w) / 2, 16);
  display.print(buf);

  char sec[4];
  if (ok) sprintf(sec, ":%02d", ss); else strcpy(sec, ":--");
  display.setTextSize(2);
  display.getTextBounds(sec, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((OLED_WIDTH - w) / 2, 48);
  display.print(sec);

  display.display();
}

void drawWorldPage(uint8_t worldIndex) {
  display.clearDisplay();
  display.setTextColor(SH110X_WHITE);

  const uint8_t rowH = OLED_HEIGHT / 2;

  int16_t x1, y1;
  uint16_t w, h;

  for (uint8_t slot = 0; slot < 2; ++slot) {
    uint8_t idx = worldIndex * 2 + slot;
    if (idx >= CITY_COUNT) continue;

    const uint8_t rowY = slot * rowH;

    int hh = 0, mm = 0, ss = 0;
    bool ok = getTimeIn(CITIES[idx].tz, hh, mm, ss);

    display.setTextSize(1);
    display.setCursor(3, rowY + 1);
    display.print(CITIES[idx].name);
    char label[16];
    sprintf(label, "(%s)", CITIES[idx].abbr);
    display.setCursor(3, rowY + 11);
    display.print(label);

    char hm[8];
    if (ok) formatHM(hh, mm, hm); else strcpy(hm, "--:--");
    display.setTextSize(3);
    display.getTextBounds(hm, 0, 0, &x1, &y1, &w, &h);
    display.setCursor(OLED_WIDTH - w - 3, rowY + 5);
    display.print(hm);

    if (slot == 0) display.drawFastHLine(0, rowH - 1, OLED_WIDTH, SH110X_WHITE);
  }

  display.display();
}

void drawPage() {
  if (page == 0) drawLocalPage();
  else           drawWorldPage(page - 1);
}

void nextPage() {
  page = (page + 1) % PAGE_COUNT;
  drawPage();
}

// ----------------------------------------------------

void setupKeypad() {
  for (uint8_t r = 0; r < KEYPAD_ROWS; ++r) {
    pinMode(rowPins[r], OUTPUT);
    digitalWrite(rowPins[r], HIGH);
  }
  for (uint8_t c = 0; c < KEYPAD_COLS; ++c) {
    pinMode(colPins[c], INPUT_PULLUP);
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  setupKeypad();

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(400000);
  if (!display.begin(OLED_ADDR, true)) {
    Serial.println("OLED gagal");
    while (true) delay(100);
  }

  WiFi.onEvent(onWiFiEvent);
  wifiPrepare();

  drawStatus("Scan WiFi...");
  bool seen = wifiScanDiag();
  if (!seen) {
    drawStatus("Hotspot tdk ada");
    delay(1500);
  }

  drawStatus("Hubung WiFi...");
  uint32_t t0 = millis();
  int lastStatus = -99;

  // Tunggu koneksi + sinkron waktu pertama, maksimal ~40 detik.
  while (millis() - t0 < 40000UL) {
    wifiEnsure();

    int st = WiFi.status();
    if (st != lastStatus) {
      Serial.printf("WiFi status=%d\n", st);
      lastStatus = st;
    }

    if (st == WL_CONNECTED) {
      timeEnsure();
      if (timeIsValid()) break;
      drawStatus("Sinkron waktu...");
    } else {
      drawStatus("Hubung WiFi...");
    }
    delay(200);
  }

  Serial.printf("Selesai setup: wifi=%d waktu_valid=%d\n",
                WiFi.status(), timeIsValid());
  drawPage();
}

void loop() {
  wifiEnsure();
  timeEnsure();

  bool eNow = readKey(KEY_LEFT);    // 'E'
  bool gNow = readKey(KEY_RIGHT);   // 'G'

  uint32_t ms = millis();

  if (eNow && !ePrev) { nextPage(); eTime = ms; }
  if (gNow && !gPrev) { nextPage(); gTime = ms; }
  if (eNow && ePrev && ms - eTime > BTN_REPEAT_MS) { nextPage(); eTime = ms; }
  if (gNow && gPrev && ms - gTime > BTN_REPEAT_MS) { nextPage(); gTime = ms; }

  ePrev = eNow;
  gPrev = gNow;

  drawPage();
  delay(30);
}
