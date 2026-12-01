#pragma once
#include <Arduino.h>

// Snapshot of amp state passed to the OLED every refresh
struct OledStatus
{
  bool wifiConnected;
  int rssi;           // dBm, only meaningful when wifiConnected
  bool lcdLinkOk;     // true if a ping from Main LCD arrived recently
  bool playing;
  int volume;         // 0-21
  const char *source; // currentStation_url ("fs:///x.mp3" or "http...")
  const char *lastCmd;
};

// Probe known I2C pin pairs for the 0.42" SSD1306 (72x40) and start it.
// Returns false if no screen answers; all other calls become no-ops.
bool oledBegin();

// Show the flashing "DING / DONG" doorbell screen for durationMs.
void oledShowDoorbell(uint32_t durationMs);

// Redraw if something changed (call every ~250 ms).
void oledUpdate(const OledStatus &s);
