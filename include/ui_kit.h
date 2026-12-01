#ifndef UI_KIT_H
#define UI_KIT_H

#include <Arduino.h>
#include <LovyanGFX.hpp>
#include "touch_button.h"

// ============================================================================
// Hub UI kit: one look for every page (based on the Live doorbell page).
//
//   - black background, white rounded cards (radius 10), Orbitron card titles
//   - status pills (rounded, coloured) and small status dots
//   - coloured value tiles for sensor readings
//   - ButtonPanel: a column of buttons drawn into its own small sprite and pushed to the
//     panel ONLY when something changed (no 800x480 touch-layer push every tick)
//
// All draw helpers take contentArea coordinates (screen y = content y + 40) unless noted.
// ============================================================================

namespace ui
{
  // Palette: black and white; red is the only warning colour; green only for "Live"
  constexpr uint16_t BG = TFT_BLACK;
  constexpr uint16_t CARD = TFT_WHITE;
  constexpr uint16_t TEXT = TFT_BLACK;
  constexpr uint16_t MUTED = TFT_DARKGREY;
  constexpr uint16_t SUBTLE = TFT_WHITE; // inner boxes (outlined, so they still read as boxes)
  constexpr uint16_t BORDER = 0x9CD3;    // card border (silver)
  constexpr uint16_t LINE = TFT_BLACK;   // separators and inner box outlines
  constexpr uint16_t OK = TFT_BLACK;     // "fine" states are plain black
  constexpr uint16_t WARN = TFT_RED;
  constexpr uint16_t BAD = TFT_RED;
  constexpr uint16_t LIVE = TFT_GREEN;
  constexpr uint16_t C_TEMP = TFT_WHITE; // value tiles: white with a black outline
  constexpr uint16_t C_HUM = TFT_WHITE;
  constexpr uint16_t C_AIR = TFT_WHITE;
  constexpr uint16_t C_LIGHT = TFT_WHITE;
  constexpr uint16_t BTN = TFT_WHITE; // buttons: white with black text on the black background
  constexpr uint16_t BTN_DOWN = TFT_LIGHTGREY;
  constexpr uint16_t BTN_GO = TFT_DARKGREEN; // Live view stays green
  constexpr uint16_t BTN_GO_DOWN = TFT_OLIVE;
  constexpr uint16_t BTN_STOP = TFT_RED;
  constexpr uint16_t BTN_STOP_DOWN = TFT_MAROON;

  // Building blocks (contentArea)
  void card(int x, int y, int w, int h);                      // white card with a silver border
  void box(int x, int y, int w, int h, uint16_t fill = SUBTLE); // inner box with an outline
  void divider(int x, int y, int w);                          // separator line between sections
  void cardTitle(const char *t, int x, int y);
  void pill(int x, int y, int w, int h, uint16_t color, const char *label, uint16_t textColor = TFT_BLACK);
  void dot(int x, int y, uint16_t color, int r = 7);
  void tile(int x, int y, int w, int h, uint16_t color, const char *label, const char *value);
  void textMuted(const char *t, int x, int y, bool right = false);
  int wrapText(LGFX_Sprite &s, const char *text, int x, int y, int w, int lineH, int maxLines = 99);

  uint16_t alertLevelColor(const char *level);

  // Carbon monoxide status, same rule as the Frontend's Air quality card:
  // above 100 ppm = WARNING, above 150 ppm = DANGER, otherwise SAFE.
  const char *coStatus(float ppm);
  bool coAlarm(float ppm); // WARNING or DANGER

  // Push the content sprite (screen y 40..460, never the bottom bar) except one screen
  // rectangle, typically a ButtonPanel, so a data refresh does not paint over the buttons.
  void pushContentExcept(int x, int y, int w, int h);
  // Push the whole content sprite (screen y 40..460).
  void pushContent();

  // Time helpers (Backend timestamps are ISO-8601 UTC)
  long long isoToEpoch(const char *iso);          // 0 if unparsable
  long ageSeconds(const char *iso);               // -1 if unknown (bad timestamp or no NTP yet)
  void ageText(long ageSec, char *out, size_t n); // "just now", "5 min ago", "2 h ago", "3 days ago"
  bool isFresh(const char *iso, long maxAgeSec);

  // --------------------------------------------------------------------------
  // ButtonPanel: up to 8 buttons inside one rectangle of the SCREEN (screen coords).
  // Call update() every tick with the touch; call push() after the content sprite was pushed.
  // --------------------------------------------------------------------------
  struct PanelButton
  {
    TouchButton tb;         // screen coordinates
    const char *label;
    uint16_t color, downColor;
    bool enabled;
  };

  class ButtonPanel
  {
  public:
    ButtonPanel(int sx, int sy, int w, int h);
    int add(int sx, int sy, int w, int h, const char *label, uint16_t color = BTN, uint16_t downColor = BTN_DOWN);
    void setLabel(int id, const char *label);
    void setColors(int id, uint16_t color, uint16_t downColor);
    void setEnabled(int id, bool en);
    // Returns the id of the button that was clicked this tick, or -1.
    int update(int touchX, int touchY, bool touching);
    // Push to the panel if anything changed (or if force, e.g. after a full content push).
    void push(bool force = false);
    void invalidate() { dirty = true; }

  private:
    void redraw();
    int x, y, w, h;
    PanelButton btn[8];
    int count = 0;
    bool dirty = true;
    bool ready = false;
    LGFX_Sprite spr;
  };
} // namespace ui

#endif // UI_KIT_H
