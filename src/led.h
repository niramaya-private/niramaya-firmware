#pragma once
#include <Arduino.h>
#include "pins.h"

// The device talks to people with one LED. Colours: blue = looking for a QR code, green = patient ready,
// red = recording, orange = something was refused or failed, white flash = working.
enum class Led { Off, Looking, Ready, Recording, Error, Busy };

inline void ledShow(Led mode) {
  static Led last = Led::Off;
  static unsigned long t0 = 0;
  if (mode != last) { last = mode; t0 = millis(); }
  unsigned long t = millis() - t0;
  uint8_t r = 0, g = 0, b = 0;
  switch (mode) {
    case Led::Looking:   b = (t / 900) % 2 ? 6 : 24; break;
    case Led::Ready:     g = 40; break;
    case Led::Recording: r = (t / 450) % 2 ? 8 : 60; break;
    case Led::Error:     r = 50; g = 18; if ((t / 150) % 2) { r = 0; g = 0; } break;
    case Led::Busy:      r = g = b = 25; break;
    case Led::Off:       break;
  }
  neopixelWrite(LED_PIN, r, g, b);
}
