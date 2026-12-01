#include "oled_display.h"
#include <Wire.h>
#include <U8g2lib.h>

// 0.42" OLED = SSD1306 driving a 72x40 window, I2C address 0x3C.
// SDA=41 / SCL=40 found by scanning this board (2026-12-01).
static const uint8_t OLED_ADDR = 0x3C;
static const uint8_t OLED_SDA = 41;
static const uint8_t OLED_SCL = 40;

static U8G2 *oled = nullptr;
static uint32_t doorbellUntil = 0;
static String lastFrame = "";

// Returns the address (0x3C or 0x3D) that answered, or 0.
static uint8_t probe(uint8_t sda, uint8_t scl)
{
  Wire.begin(sda, scl, 100000);
  Wire.setTimeOut(5);
  for (uint8_t addr : {OLED_ADDR, (uint8_t)0x3D})
  {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0)
      return addr;
  }
  Wire.end();
  return 0;
}

static bool startOled(uint8_t sda, uint8_t scl, uint8_t addr)
{
  Serial.printf("✅ OLED found on SDA=%d SCL=%d addr=0x%02X\n", sda, scl, addr);
  // HW I2C (Wire) froze inside u8g2.begin() on this board, so release Wire
  // and let U8g2 bit-bang the pins instead. SW constructor: (rotation, clock, data, reset)
  Wire.end();
  oled = new U8G2_SSD1306_72X40_ER_F_SW_I2C(U8G2_R0, scl, sda, U8X8_PIN_NONE);
  oled->setI2CAddress(addr << 1); // U8g2 wants the 8-bit address
  oled->begin();
  oled->setContrast(255);
  return true;
}

bool oledBegin()
{
  uint8_t addr = probe(OLED_SDA, OLED_SCL);
  if (addr)
    return startOled(OLED_SDA, OLED_SCL, addr);
  Serial.println("⚠️ OLED not found - running without screen");
  return false;
}

void oledShowDoorbell(uint32_t durationMs)
{
  doorbellUntil = millis() + durationMs;
}

// "fs:///success.mp3" -> "success", "http://host/path" -> "host"
static String shortSource(const char *src)
{
  String s = src ? src : "";
  if (s.startsWith("fs://"))
  {
    s = s.substring(5);
    if (s.startsWith("/"))
      s = s.substring(1);
    if (s.endsWith(".mp3"))
      s = s.substring(0, s.length() - 4);
  }
  else if (s.indexOf("://") > 0)
  {
    s = s.substring(s.indexOf("://") + 3);
    int slash = s.indexOf('/');
    if (slash > 0)
      s = s.substring(0, slash);
  }
  return s;
}

static void drawBell(int cx, int top)
{
  oled->drawDisc(cx, top + 8, 8, U8G2_DRAW_UPPER_LEFT | U8G2_DRAW_UPPER_RIGHT);
  oled->drawBox(cx - 8, top + 8, 17, 9);
  oled->drawBox(cx - 11, top + 17, 23, 3);
  oled->drawDisc(cx, top + 22, 2);
  oled->drawBox(cx - 1, top - 2, 3, 3); // hanger
}

static void drawDoorbell()
{
  bool phase = (millis() / 400) % 2; // flip every 400 ms
  oled->clearBuffer();
  if (phase)
  {
    oled->setDrawColor(1);
    oled->drawBox(0, 0, 72, 40);
    oled->setDrawColor(0); // inverted frame
  }
  else
  {
    oled->setDrawColor(1);
  }
  drawBell(14, 8);
  oled->setFont(u8g2_font_9x15B_tf);
  oled->drawStr(30, 26, phase ? "DONG" : "DING");
  oled->setDrawColor(1);
  oled->sendBuffer();
}

static void drawStatus(const OledStatus &s, const String &src)
{
  char line[20];
  oled->clearBuffer();
  oled->setDrawColor(1);
  oled->setFont(u8g2_font_5x8_tf);

  // Row 1: Wi-Fi + LCD link
  if (s.wifiConnected)
    snprintf(line, sizeof(line), "W%ddB", s.rssi);
  else
    snprintf(line, sizeof(line), "W:off");
  oled->drawStr(0, 8, line);
  oled->drawStr(46, 8, "LCD");
  if (s.lcdLinkOk)
    oled->drawBox(64, 2, 6, 6);
  else
    oled->drawFrame(64, 2, 6, 6);

  // Row 2: play state + volume
  snprintf(line, sizeof(line), "%s", s.playing ? ">PLAY" : " STOP");
  oled->drawStr(0, 18, line);
  snprintf(line, sizeof(line), "V%02d", s.volume);
  oled->drawStr(52, 18, line);

  // Row 3: what is playing
  oled->drawStr(0, 28, s.playing ? src.substring(0, 14).c_str() : "-");

  // Row 4: last command from LCD (inverted strip)
  oled->drawBox(0, 31, 72, 9);
  oled->setDrawColor(0);
  String cmd = String("<") + (s.lastCmd ? s.lastCmd : "");
  oled->drawStr(1, 39, cmd.substring(0, 14).c_str());
  oled->setDrawColor(1);

  oled->sendBuffer();
}

void oledUpdate(const OledStatus &s)
{
  if (!oled)
    return;

  if ((int32_t)(doorbellUntil - millis()) > 0)
  {
    drawDoorbell();
    lastFrame = ""; // force status redraw afterwards
    return;
  }

  String src = shortSource(s.source);
  // Round RSSI to 5 dB so normal jitter doesn't cause constant redraws
  OledStatus shown = s;
  shown.rssi = (s.rssi / 5) * 5;
  // Only push to the screen when something visible changed (I2C costs ~10 ms)
  String frame = String(shown.wifiConnected) + (shown.wifiConnected ? shown.rssi : 0) + shown.lcdLinkOk +
                 shown.playing + shown.volume + src + (shown.lastCmd ? shown.lastCmd : "");
  if (frame == lastFrame)
    return;
  lastFrame = frame;
  drawStatus(shown, src);
}
