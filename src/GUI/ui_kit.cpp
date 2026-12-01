#include "ui_kit.h"
#include "GUI/screen_manager.h"
#include <time.h>
#include <math.h>

// ============================================================================
// Hub UI kit (see ui_kit.h)
// ============================================================================

namespace ui
{
  void card(int x, int y, int w, int h)
  {
    contentArea.fillSmoothRoundRect(x, y, w, h, 10, BORDER);
    contentArea.fillSmoothRoundRect(x + 3, y + 3, w - 6, h - 6, 8, CARD);
  }

  void box(int x, int y, int w, int h, uint16_t fill)
  {
    contentArea.fillSmoothRoundRect(x, y, w, h, 8, LINE);
    contentArea.fillSmoothRoundRect(x + 1, y + 1, w - 2, h - 2, 7, fill);
  }

  void divider(int x, int y, int w)
  {
    contentArea.fillRect(x, y, w, 2, LINE);
  }

  void cardTitle(const char *t, int x, int y)
  {
    contentArea.setFont(&fonts::Orbitron_Light_24);
    contentArea.setTextSize(1);
    contentArea.setTextColor(TEXT);
    contentArea.drawString(t, x, y);
  }

  void pill(int x, int y, int w, int h, uint16_t color, const char *label, uint16_t textColor)
  {
    contentArea.fillSmoothRoundRect(x, y, w, h, h / 2, color);
    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextSize(1);
    contentArea.setTextColor(textColor);
    contentArea.drawCenterString(label, x + w / 2, y + h / 2 - 9);
  }

  void dot(int x, int y, uint16_t color, int r) { contentArea.fillSmoothCircle(x, y, r, color); }

  void tile(int x, int y, int w, int h, uint16_t color, const char *label, const char *value)
  {
    contentArea.fillSmoothRoundRect(x, y, w, h, 8, TFT_BLACK); // outline
    contentArea.fillSmoothRoundRect(x + 2, y + 2, w - 4, h - 4, 7, color);
    contentArea.setTextColor(TEXT);
    contentArea.setTextSize(1);
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.drawCenterString(label, x + w / 2, y + 8);
    // biggest font that fits the tile (with a 6 px margin each side)
    const lgfx::IFont *fontsBySize[3] = {&fonts::DejaVu24, &fonts::DejaVu18, &fonts::DejaVu12};
    int first = h >= 80 ? 0 : 1;
    for (int f = first; f < 3; f++)
    {
      contentArea.setFont(fontsBySize[f]);
      if (contentArea.textWidth(value) <= w - 12 || f == 2)
        break;
    }
    contentArea.drawCenterString(value, x + w / 2, y + h / 2 + (h >= 80 ? 0 : 2));
  }

  void textMuted(const char *t, int x, int y, bool right)
  {
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextSize(1);
    contentArea.setTextColor(MUTED);
    if (right)
      contentArea.drawRightString(t, x, y);
    else
      contentArea.drawString(t, x, y);
  }

  int wrapText(LGFX_Sprite &s, const char *text, int x, int y, int w, int lineH, int maxLines)
  {
    char line[128] = "";
    char word[64];
    const char *p = text;
    int lines = 0;
    while (*p && lines < maxLines)
    {
      int wl = 0;
      while (*p == ' ')
        p++;
      while (*p && *p != ' ' && wl < (int)sizeof(word) - 1)
        word[wl++] = *p++;
      word[wl] = 0;
      if (!wl)
        break;
      char trial[192];
      snprintf(trial, sizeof(trial), "%s%s%s", line, line[0] ? " " : "", word);
      if (s.textWidth(trial) > w && line[0])
      {
        s.drawString(line, x, y);
        y += lineH;
        lines++;
        strlcpy(line, word, sizeof(line));
      }
      else
        strlcpy(line, trial, sizeof(line));
    }
    if (line[0] && lines < maxLines)
    {
      s.drawString(line, x, y);
      y += lineH;
    }
    return y;
  }

  uint16_t alertLevelColor(const char *level)
  {
    if (strcasecmp(level, "error") == 0 || strcasecmp(level, "critical") == 0)
      return BAD;
    if (strcasecmp(level, "warning") == 0 || strcasecmp(level, "warn") == 0)
      return WARN;
    if (strcasecmp(level, "success") == 0)
      return TFT_BLACK;
    return TFT_DARKGREY; // info
  }

  static void pushClipped(int x, int y, int w, int h)
  {
    if (w <= 0 || h <= 0)
      return;
    lcd.setClipRect(x, y, w, h);
    contentArea.pushSprite(0, 40);
  }

  void pushContent()
  {
    pushClipped(0, 40, 800, 420);
    lcd.clearClipRect();
  }

  void pushContentExcept(int x, int y, int w, int h)
  {
    const int top = 40, bottom = 460; // content rows on screen, bottom bar excluded
    pushClipped(0, top, 800, y - top);                       // above
    pushClipped(0, y + h, 800, bottom - (y + h));            // below
    pushClipped(0, y, x, h);                                 // left
    pushClipped(x + w, y, 800 - (x + w), h);                 // right
    lcd.clearClipRect();
  }

  const char *coStatus(float ppm)
  {
    if (ppm > 150)
      return "DANGER";
    if (ppm > 100)
      return "WARNING";
    return "SAFE";
  }

  bool coAlarm(float ppm) { return !isnan(ppm) && ppm > 100; }

  long long isoToEpoch(const char *iso)
  {
    int Y, M, D, h, m, sec;
    if (!iso || sscanf(iso, "%4d-%2d-%2dT%2d:%2d:%2d", &Y, &M, &D, &h, &m, &sec) != 6)
      return 0;
    // days from civil (Howard Hinnant)
    Y -= M <= 2;
    long era = (Y >= 0 ? Y : Y - 399) / 400;
    unsigned yoe = (unsigned)(Y - era * 400);
    unsigned doy = (153 * (M + (M > 2 ? -3 : 9)) + 2) / 5 + D - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = (long long)era * 146097 + (long long)doe - 719468;
    return days * 86400 + h * 3600 + m * 60 + sec;
  }

  long ageSeconds(const char *iso)
  {
    long long t = isoToEpoch(iso);
    time_t now = time(nullptr);
    if (!t || now < 1700000000)
      return -1;
    long a = (long)(now - t);
    return a < 0 ? 0 : a;
  }

  void ageText(long a, char *out, size_t n)
  {
    if (a < 0)
      snprintf(out, n, "time unknown");
    else if (a < 45)
      snprintf(out, n, "just now");
    else if (a < 3600)
      snprintf(out, n, "%ld min ago", (a + 30) / 60);
    else if (a < 86400)
      snprintf(out, n, "%ld h ago", a / 3600);
    else
      snprintf(out, n, "%ld days ago", a / 86400);
  }

  bool isFresh(const char *iso, long maxAgeSec)
  {
    long a = ageSeconds(iso);
    return a >= 0 && a <= maxAgeSec;
  }

  // --------------------------------------------------------------------------
  ButtonPanel::ButtonPanel(int sx, int sy, int pw, int ph) : x(sx), y(sy), w(pw), h(ph), spr(&lcd) {}

  int ButtonPanel::add(int sx, int sy, int bw, int bh, const char *label, uint16_t color, uint16_t downColor)
  {
    if (count >= 8)
      return -1;
    PanelButton &b = btn[count];
    b.tb = {sx, sy, bw, bh, false, 0, 0, false, 0};
    b.label = label;
    b.color = color;
    b.downColor = downColor;
    b.enabled = true;
    dirty = true;
    return count++;
  }

  void ButtonPanel::setLabel(int id, const char *label)
  {
    if (id >= 0 && id < count && btn[id].label != label && (!btn[id].label || strcmp(btn[id].label, label) != 0))
    {
      btn[id].label = label;
      dirty = true;
    }
  }

  void ButtonPanel::setColors(int id, uint16_t c, uint16_t d)
  {
    if (id >= 0 && id < count && (btn[id].color != c || btn[id].downColor != d))
    {
      btn[id].color = c;
      btn[id].downColor = d;
      dirty = true;
    }
  }

  void ButtonPanel::setEnabled(int id, bool en)
  {
    if (id >= 0 && id < count && btn[id].enabled != en)
    {
      btn[id].enabled = en;
      dirty = true;
    }
  }

  int ButtonPanel::update(int tx, int ty, bool touching)
  {
    int clicked = -1;
    for (int i = 0; i < count; i++)
    {
      bool was = btn[i].tb.isPressed && !btn[i].tb.isDragging;
      bool c = updateTouchButton(&btn[i].tb, tx, ty, touching);
      bool now = btn[i].tb.isPressed && !btn[i].tb.isDragging;
      if (was != now)
        dirty = true;
      if (c && btn[i].enabled && clicked < 0)
        clicked = i;
    }
    return clicked;
  }

  void ButtonPanel::redraw()
  {
    if (!ready)
    {
      spr.setColorDepth(16);
      spr.setPsram(true);
      ready = spr.createSprite(w, h);
      if (!ready)
        return;
    }
    spr.fillSprite(BG);
    spr.setFont(&fonts::DejaVu18);
    spr.setTextSize(1);
    for (int i = 0; i < count; i++)
    {
      PanelButton &b = btn[i];
      bool down = b.tb.isPressed && !b.tb.isDragging && b.enabled;
      uint16_t c = !b.enabled ? 0x4208 : (down ? b.downColor : b.color); // disabled = dim grey
      int bx = b.tb.x - x, by = b.tb.y - y;
      spr.fillSmoothRoundRect(bx, by, b.tb.width, b.tb.height, 10, c);
      // black text on light buttons, white on dark ones (green Live, red Failed, ...)
      uint16_t r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
      bool light = (r5 * 2 + g6 * 2 + b5) > 110;
      spr.setTextColor(!b.enabled ? TFT_DARKGREY : (light ? TFT_BLACK : TFT_WHITE));
      spr.drawCenterString(b.label ? b.label : "", bx + b.tb.width / 2, by + b.tb.height / 2 - 9);
    }
  }

  void ButtonPanel::push(bool force)
  {
    if (!dirty && !force)
      return;
    if (dirty || !ready)
      redraw();
    if (ready)
      spr.pushSprite(&lcd, x, y);
    dirty = false;
  }
} // namespace ui
