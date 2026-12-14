// Throwaway I2C bring-up diagnostic. Not part of the product firmware.
// Goal: tell apart the three causes of "0 devices responded":
//   A. wrong pins          -> a different pair answers
//   B. bus not pulled up   -> SDA/SCL read LOW with no device (stuck) on every pair
//   C. no ADC power        -> bus idles HIGH (pull-ups work) but nothing ACKs
#include <Arduino.h>
#include <Wire.h>

struct Pair { int sda; int scl; const char* label; };

static const Pair kPairs[] = {
    {6, 7, "profile default (SDA6/SCL7)"},
    {7, 6, "swapped (SDA7/SCL6)"},
    {4, 5, "alt A (SDA4/SCL5)"},
    {5, 4, "alt B (SDA5/SCL4)"},
    {8, 9, "alt C (SDA8/SCL9)"},
    {10, 20, "alt D (SDA10/SCL20)"},
    {20, 21, "alt E (SDA20/SCL21)"},
};

static int scan_on(int sda, int scl, uint8_t* found, int maxfound) {
  Wire.end();
  delay(20);
  Wire.begin(sda, scl, 100000);
  Wire.setTimeOut(50);
  delay(20);
  int n = 0;
  for (uint8_t a = 0x08; a <= 0x77 && n < maxfound; ++a) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) found[n++] = a;
  }
  return n;
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println();
  Serial.println("=== I2C BRING-UP DIAGNOSTIC ===");

  for (const Pair& p : kPairs) {
    // Line state before any transaction: a pulled-up idle bus reads 1/1.
    Wire.end();
    delay(10);
    pinMode(p.sda, INPUT_PULLUP);
    pinMode(p.scl, INPUT_PULLUP);
    delay(10);
    const int sda_idle = digitalRead(p.sda);
    const int scl_idle = digitalRead(p.scl);

    uint8_t found[16];
    const int n = scan_on(p.sda, p.scl, found, 16);

    Serial.printf("pair %-28s sda=%2d scl=%2d idle(SDA=%d SCL=%d) found=%d",
                  p.label, p.sda, p.scl, sda_idle, scl_idle, n);
    for (int i = 0; i < n; ++i) Serial.printf(" 0x%02X", found[i]);
    Serial.println();
  }

  Serial.println("=== interpretation ===");
  Serial.println("idle=0 on SDA6/SCL7 only  -> bus stuck low there, check pull-ups/shifter");
  Serial.println("idle=1 but found=0 everywhere -> bus OK, ADC unpowered or not wired");
  Serial.println("found=0x48/0x49 on another pair -> profile pins are wrong");
  Serial.println("=== END DIAGNOSTIC ===");
}

void loop() { delay(1000); }
