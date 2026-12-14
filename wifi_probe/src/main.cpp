// Wi-Fi visibility probe. Throwaway diagnostic, not product firmware.
// Question: can the ESP32-C3 even SEE "Infinix NOTE 50"?
// The AP is on 2.4 GHz channel 13. A default ESP32 country code often allows
// only channels 1-11, which would make the AP invisible and produce exactly
// the "sta is connecting, return error" symptom seen on the board.
#include <Arduino.h>
#include <WiFi.h>

static const char* kTarget = "Infinix NOTE 50";

static void scan_and_report(const char* label) {
  Serial.printf("\n--- scan (%s) ---\n", label);
  const int n = WiFi.scanNetworks();
  Serial.printf("networks found: %d\n", n);
  bool seen = false;
  for (int i = 0; i < n; ++i) {
    const String ssid = WiFi.SSID(i);
    const bool match = ssid == kTarget;
    if (match) seen = true;
    Serial.printf("  ch=%2d rssi=%4d auth=%-2d %s%s\n",
                  WiFi.channel(i), WiFi.RSSI(i), (int)WiFi.encryptionType(i),
                  ssid.c_str(), match ? "   <== TARGET" : "");
  }
  Serial.printf("TARGET %s in this scan\n", seen ? "VISIBLE" : "NOT FOUND");
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("=== WIFI VISIBILITY PROBE ===");
  WiFi.mode(WIFI_STA);
  Serial.printf("default country: %s\n",
                WiFi.getCountry() ? WiFi.getCountry() : "(unset)");

  scan_and_report("country unset (default)");

  // Indonesia allows 2.4 GHz channels 1..13, so channel 13 becomes visible.
  const bool ok = WiFi.setCountry("ID");
  Serial.printf("setCountry(ID) -> %s\n", ok ? "ok" : "FAILED");
  delay(500);

  scan_and_report("after setCountry(ID)");

  Serial.println("=== interpretation ===");
  Serial.println("TARGET VISIBLE only after setCountry -> channel 13 was the blocker");
  Serial.println("TARGET NEVER visible -> SSID mismatch, or AP out of range/band");
  Serial.println("=== END PROBE ===");
}

void loop() { delay(1000); }
