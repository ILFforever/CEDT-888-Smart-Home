#include "pages.h"
#include "ui_kit.h"
#include "hub_data.h"
#include "screen_definitions.h"
#include "GUI/screen_manager.h"
#include "touch_button.h"
#include "uart_slaves.h"
#include <WiFi.h>
#include <math.h>
#include <time.h>

// ============================================================================
// Pages (see pages.h). contentArea coordinates: screen y = content y + 40.
// ============================================================================

static const long FRESH_SEC = 15 * 60; // a room reading older than this is shown as stale (red)

static const char *METRIC_NAME[METRIC_COUNT] = {"Temperature", "Humidity", "Carbon monoxide", "Light"};

static int detailRoom = 0; // 0..ROOM_COUNT-1, or ROOM_COUNT = Hub
static int detailMetric = METRIC_TEMPERATURE;
static int selectedAlert = 0;
static int pendingAlertSel = -1;
static unsigned long lastSystemRedraw = 0;
static unsigned long lastRoomsRedraw = 0;
static unsigned long lastAlertsRedraw = 0;

// ----------------------------------------------------------------------------
// Shared helpers
// ----------------------------------------------------------------------------
static void fmtVal(char *out, size_t n, float v, const char *fmt, bool ok)
{
  if (!ok || isnan(v))
    snprintf(out, n, "--");
  else
    snprintf(out, n, fmt, v);
}

static bool meshRecent() { return meshLocalSensors.valid && millis() - meshLocalSensors.timestamp < 60000; }

// key / value row inside a card
static void kv(int x, int y, int valueX, const char *k, const char *v, uint16_t vc = ui::TEXT)
{
  contentArea.setFont(&fonts::DejaVu12);
  contentArea.setTextSize(1);
  contentArea.setTextColor(ui::MUTED);
  contentArea.drawString(k, x, y);
  contentArea.setTextColor(vc);
  contentArea.drawString(v, valueX, y);
}

// card header: title, status pill on the right, divider under it
static void cardHeader(int x, int y, int w, const char *title, const char *pillText, bool pillBad)
{
  ui::cardTitle(title, x + 15, y + 12);
  if (pillText)
    ui::pill(x + w - 125, y + 12, 110, 28, pillBad ? ui::BAD : TFT_BLACK, pillText, TFT_WHITE);
  ui::divider(x + 10, y + 48, w - 20);
}

void drawNavBotBar()
{
  botBar.setTextColor(TFT_WHITE);
  botBar.setTextSize(2);
  botBar.drawCenterString("Home", 120, 5);
  botBar.drawCenterString("Rooms", 310, 5);
  botBar.drawCenterString("Alerts", 500, 5);
  botBar.drawCenterString("System", 690, 5);
}

void openAlertsAt(int index)
{
  pendingAlertSel = index;
  cur_Screen = SCREEN_ALERTS;
}

void openRoomDetail(int roomIndex)
{
  detailRoom = roomIndex;
  detailMetric = METRIC_TEMPERATURE;
  cur_Screen = SCREEN_ROOM_DETAIL;
}

static const char *detailDeviceId() { return detailRoom < ROOM_COUNT ? ROOMS[detailRoom].id : "hb_001"; }
static const char *detailRoomName() { return detailRoom < ROOM_COUNT ? ROOMS[detailRoom].name : "Hub"; }

static void redrawSamePage()
{
  skipPageTransition = true;
  forcePageUpdate = true;
}

void pagesOnEnter(int screen)
{
  if (screen == SCREEN_ROOMS || screen == SCREEN_ALERTS)
    hubDataRefreshNow();
  if (screen == SCREEN_ROOM_DETAIL)
    hubDataRequestHistory(detailDeviceId());
  if (screen == SCREEN_ALERTS)
  {
    selectedAlert = pendingAlertSel >= 0 ? pendingAlertSel : 0;
    pendingAlertSel = -1;
  }
  if (screen == SCREEN_DOORBELL_SNAPSHOTS)
    hubDataRequestSnapshot();
}

void pagesTick()
{
  unsigned long now = millis();
  // live values and "x min ago" texts: a redraw now and then (identical pixels do not blink)
  if (cur_Screen == SCREEN_SYSTEM && now - lastSystemRedraw > 5000)
    contentNeedsUpdate = true;
  if (cur_Screen == SCREEN_ROOMS && now - lastRoomsRedraw > 30000)
    contentNeedsUpdate = true;
  if (cur_Screen == SCREEN_ALERTS && now - lastAlertsRedraw > 60000)
    contentNeedsUpdate = true;
}

// ============================================================================
// Rooms: 2 x 2 cards (three sensor rooms + the Hub's own sensors). Tap a card for its graph.
// ============================================================================
static const int RC_W = 385, RC_H = 200;
static const int RC_X[4] = {10, 405, 10, 405};
static const int RC_Y[4] = {10, 10, 220, 220};
static TouchButton roomCards[4];
static bool roomCardsInit = false;

static void drawRoomCard(int i)
{
  int x = RC_X[i], y = RC_Y[i];
  ui::card(x, y, RC_W, RC_H);
  char a[24], b[24], c[24], d[24], line[64], ago[32];
  const int ty = y + 92, th = 80;

  if (i < ROOM_COUNT)
  {
    SensorData s;
    bool ok = hubDataGetRoom(i, &s);
    long age = ok ? ui::ageSeconds(s.last_updated) : -1;
    bool fresh = age >= 0 && age <= FRESH_SEC;
    cardHeader(x, y, RC_W, ROOMS[i].name, !ok ? "NO DATA" : (fresh ? "LIVE" : "STALE"), !ok || !fresh);

    if (ok)
    {
      ui::ageText(age, ago, sizeof(ago));
      snprintf(line, sizeof(line), "Battery %d%%   |   reading %s", s.battery_percent, ago);
    }
    else
      snprintf(line, sizeof(line), "Waiting for the sensor...");
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(ok && !fresh ? ui::BAD : ui::MUTED);
    contentArea.drawString(line, x + 15, y + 62);

    // one decimal everywhere; the unit sits in the label so the number always fits the tile
    fmtVal(a, sizeof(a), s.temperature, "%.1f", ok);
    fmtVal(b, sizeof(b), s.humidity, "%.1f", ok);
    // CO like the Frontend: a stale sensor shows no number (a dimmed "0 ppm" would read as safe)
    bool coOk = ok && fresh && !isnan(s.co_ppm);
    fmtVal(c, sizeof(c), s.co_ppm, "%.1f", coOk);
    fmtVal(d, sizeof(d), s.light_lux, "%.1f", ok);
    char coLabel[24];
    snprintf(coLabel, sizeof(coLabel), coOk ? "CO ppm %s" : "CO ppm", coOk ? ui::coStatus(s.co_ppm) : "");
    const int tw = 86, gap = 6;
    ui::tile(x + 12, ty, tw, th, ui::C_TEMP, "Temp C", a);
    ui::tile(x + 12 + (tw + gap), ty, tw, th, ui::C_HUM, "Humid %", b);
    ui::tile(x + 12 + 2 * (tw + gap), ty, tw, th, coOk && ui::coAlarm(s.co_ppm) ? ui::BAD : ui::C_AIR, coLabel, c);
    ui::tile(x + 12 + 3 * (tw + gap), ty, tw, th, ui::C_LIGHT, "Light lx", d);
  }
  else
  {
    bool ok = meshRecent();
    cardHeader(x, y, RC_W, "Hub", ok ? "LIVE" : "NO DATA", !ok);
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawString(ok ? "Main Mesh  DHT11 + PMS5003" : "Main Mesh: no data in the last minute", x + 15, y + 62);
    fmtVal(a, sizeof(a), meshLocalSensors.temperature, "%.1f", ok);
    fmtVal(b, sizeof(b), meshLocalSensors.humidity, "%.1f", ok);
    fmtVal(c, sizeof(c), (float)meshLocalSensors.pm2_5, "%.1f", ok);
    const int tw = 116, gap = 6;
    ui::tile(x + 12, ty, tw, th, ui::C_TEMP, "Temp C", a);
    ui::tile(x + 12 + (tw + gap), ty, tw, th, ui::C_HUM, "Humidity %", b);
    ui::tile(x + 12 + 2 * (tw + gap), ty, tw, th, ui::C_AIR, "PM2.5 ug/m3", c);
  }
  ui::textMuted("tap for the 24 h graph", x + RC_W - 15, y + RC_H - 22, true);
}

void drawRoomsPage()
{
  lastRoomsRedraw = millis();
  contentArea.fillScreen(ui::BG);
  for (int i = 0; i < 4; i++)
    drawRoomCard(i);
}

void handleRoomsTouch()
{
  if (!roomCardsInit)
  {
    for (int i = 0; i < 4; i++)
      roomCards[i] = {RC_X[i], RC_Y[i] + 40, RC_W, RC_H, false, 0, 0, false, 0};
    roomCardsInit = true;
  }
  for (int i = 0; i < 4; i++)
    if (updateTouchButton(&roomCards[i], currentTouch.x, currentTouch.y, currentTouch.isPressed))
    {
      openRoomDetail(i);
      return;
    }
}

// ============================================================================
// Room detail: 24 h graph (left) + metric selector tiles and buttons (right)
// ============================================================================
static const int G_X = 10, G_Y = 10, G_W = 560, G_H = 400;
static const int M_X = 580, M_W = 210, M_H = 70;
static const int M_Y[METRIC_COUNT] = {10, 88, 166, 244};
static TouchButton metricBtns[METRIC_COUNT];
static bool detailInit = false;

// buttons: screen coordinates
static ui::ButtonPanel detailPanel(M_X, 362, M_W, 88);
static int dPrev = -1, dNext = -1, dBack = -1;

static bool metricAvailable(int m)
{
  if (detailRoom < ROOM_COUNT)
    return true;
  return m != METRIC_LIGHT; // the Hub has temperature, humidity and PM2.5 (shown in the Gas slot)
}

static const char *metricLabel(int m) { return (detailRoom >= ROOM_COUNT && m == METRIC_GAS) ? "PM 2.5" : METRIC_NAME[m]; }

static void currentValue(int m, char *out, size_t n)
{
  if (detailRoom < ROOM_COUNT)
  {
    SensorData s;
    bool ok = hubDataGetRoom(detailRoom, &s);
    float v = m == METRIC_TEMPERATURE ? s.temperature : m == METRIC_HUMIDITY ? s.humidity : m == METRIC_GAS ? s.co_ppm : s.light_lux;
    const char *fmt = m == METRIC_TEMPERATURE ? "%.1f C" : m == METRIC_HUMIDITY ? "%.1f %%" : m == METRIC_GAS ? "%.1f ppm" : "%.1f lx";
    // CO is hidden when the reading is stale (same rule as the Frontend)
    bool fresh = ok && ui::isFresh(s.last_updated, FRESH_SEC);
    fmtVal(out, n, v, fmt, ok && (m != METRIC_GAS || fresh));
  }
  else
  {
    bool ok = meshRecent();
    if (m == METRIC_TEMPERATURE)
      fmtVal(out, n, meshLocalSensors.temperature, "%.1f C", ok);
    else if (m == METRIC_HUMIDITY)
      fmtVal(out, n, meshLocalSensors.humidity, "%.1f %%", ok);
    else if (m == METRIC_GAS && ok)
      snprintf(out, n, "%.1f", (float)meshLocalSensors.pm2_5);
    else
      snprintf(out, n, "--");
  }
}

static void drawGraphCard()
{
  ui::card(G_X, G_Y, G_W, G_H);
  char t[64];
  ui::cardTitle(detailRoomName(), G_X + 15, G_Y + 12);
  ui::pill(G_X + G_W - 175, G_Y + 12, 160, 28, TFT_BLACK, metricLabel(detailMetric), TFT_WHITE);
  ui::divider(G_X + 10, G_Y + 48, G_W - 20);

  const int px = G_X + 60, py = G_Y + 92, pw = G_W - 85, ph = G_H - 150;
  RoomHistory h;
  bool ok = hubDataGetHistory(&h);
  if (!ok)
  {
    ui::textMuted("Last 24 hours", G_X + 15, G_Y + 60);
    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawCenterString("Loading history...", px + pw / 2, py + ph / 2 - 9);
    return;
  }

  float lo = INFINITY, hi = -INFINITY, last = NAN;
  int valid = 0;
  for (int i = 0; i < h.count; i++)
  {
    float v = h.values[detailMetric][i];
    if (isnan(v))
      continue;
    lo = fminf(lo, v);
    hi = fmaxf(hi, v);
    last = v;
    valid++;
  }

  // summary line
  if (valid > 0)
    snprintf(t, sizeof(t), "Last 24 h   |   min %.1f   max %.1f   now %.1f", lo, hi, last);
  else
    snprintf(t, sizeof(t), "Last 24 hours");
  ui::textMuted(t, G_X + 15, G_Y + 60);

  // plot frame
  contentArea.drawRect(px, py, pw, ph, ui::LINE);
  if (valid < 2)
  {
    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawCenterString(valid ? "Only one reading so far" : "No readings in the last 24 h", px + pw / 2, py + ph / 2 - 9);
    return;
  }
  if (hi - lo < 1e-3f)
  {
    hi += 1;
    lo -= 1;
  }
  float pad = (hi - lo) * 0.12f;
  hi += pad;
  lo -= pad;

  // grid + y labels
  contentArea.setFont(&fonts::DejaVu9);
  contentArea.setTextColor(ui::MUTED);
  for (int g = 0; g <= 4; g++)
  {
    int gy = py + ph - (ph * g) / 4;
    if (g > 0 && g < 4)
      for (int x = px + 2; x < px + pw - 2; x += 6) // dotted grid line
        contentArea.drawFastHLine(x, gy, 3, TFT_LIGHTGREY);
    char lbl[16];
    snprintf(lbl, sizeof(lbl), "%.1f", lo + (hi - lo) * g / 4);
    contentArea.drawRightString(lbl, px - 6, gy - 6);
  }

  // CO graph: the Frontend's warning (100 ppm) and danger (150 ppm) lines, in red, when in range
  if (detailMetric == METRIC_GAS && detailRoom < ROOM_COUNT)
  {
    const float lines[2] = {100.0f, 150.0f};
    for (int k = 0; k < 2; k++)
      if (lines[k] > lo && lines[k] < hi)
      {
        int ly = py + ph - (int)((lines[k] - lo) / (hi - lo) * ph);
        contentArea.drawFastHLine(px + 1, ly, pw - 2, ui::BAD);
        contentArea.setTextColor(ui::BAD);
        contentArea.drawRightString(k ? "danger" : "warning", px + pw - 6, ly - 12);
      }
    contentArea.setTextColor(ui::MUTED);
  }

  // line + points
  int prevX = -1, prevY = -1;
  for (int i = 0; i < h.count; i++)
  {
    float v = h.values[detailMetric][i];
    if (isnan(v))
    {
      prevX = -1;
      continue;
    }
    int x = px + 4 + (pw - 8) * i / (h.count - 1);
    int y = py + ph - (int)((v - lo) / (hi - lo) * ph);
    if (prevX >= 0)
      contentArea.drawWideLine(prevX, prevY, x, y, 3, TFT_BLACK);
    contentArea.fillSmoothCircle(x, y, 3, TFT_BLACK);
    prevX = x;
    prevY = y;
  }

  // x labels: first, middle, last time
  int idx[3] = {0, h.count / 2, h.count - 1};
  for (int k = 0; k < 3; k++)
  {
    char lbl[8];
    uint32_t m = h.minuteOfDay[idx[k]];
    snprintf(lbl, sizeof(lbl), "%02lu:%02lu", (unsigned long)(m / 60), (unsigned long)(m % 60));
    int x = px + 4 + (pw - 8) * idx[k] / (h.count - 1);
    contentArea.drawCenterString(lbl, x, py + ph + 6);
  }
  snprintf(t, sizeof(t), "%d readings (30 min average)", h.count);
  ui::textMuted(t, G_X + G_W - 15, G_Y + G_H - 22, true);
}

void drawRoomDetailPage()
{
  contentArea.fillScreen(ui::BG);
  drawGraphCard();

  // metric tiles = selector: the selected one is black with white text
  for (int m = 0; m < METRIC_COUNT; m++)
  {
    char v[24];
    currentValue(m, v, sizeof(v));
    bool avail = metricAvailable(m);
    bool sel = (m == detailMetric);
    contentArea.fillSmoothRoundRect(M_X, M_Y[m], M_W, M_H, 10, avail ? ui::BORDER : 0x4208);
    bool alarm = false;
    if (m == METRIC_GAS && detailRoom < ROOM_COUNT)
    {
      SensorData s;
      alarm = hubDataGetRoom(detailRoom, &s) && ui::isFresh(s.last_updated, FRESH_SEC) && ui::coAlarm(s.co_ppm);
    }
    uint16_t fill = alarm ? ui::BAD : (sel ? TFT_BLACK : (avail ? TFT_WHITE : 0x4208));
    contentArea.fillSmoothRoundRect(M_X + 3, M_Y[m] + 3, M_W - 6, M_H - 6, 8, fill);
    uint16_t fg = (sel || alarm) ? TFT_WHITE : (avail ? TFT_BLACK : TFT_DARKGREY);
    contentArea.setTextColor(fg);
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.drawString(metricLabel(m), M_X + 14, M_Y[m] + 10);
    contentArea.setFont(&fonts::DejaVu24);
    contentArea.drawRightString(avail ? v : "n/a", M_X + M_W - 14, M_Y[m] + 32);
  }
}

static void initDetailPanel()
{
  if (detailInit)
    return;
  for (int m = 0; m < METRIC_COUNT; m++)
    metricBtns[m] = {M_X, M_Y[m] + 40, M_W, M_H, false, 0, 0, false, 0};
  dPrev = detailPanel.add(M_X, 362, 100, 40, "< Room");
  dNext = detailPanel.add(M_X + 110, 362, 100, 40, "Room >");
  dBack = detailPanel.add(M_X, 410, M_W, 40, "Back to Rooms");
  detailInit = true;
}

void handleRoomDetailTouch()
{
  initDetailPanel();
  int c = detailPanel.update(currentTouch.x, currentTouch.y, currentTouch.isPressed);
  if (c == dBack)
  {
    cur_Screen = SCREEN_ROOMS;
    return;
  }
  if (c == dPrev || c == dNext)
  {
    detailRoom = (detailRoom + (c == dPrev ? ROOM_COUNT : 1)) % (ROOM_COUNT + 1);
    if (!metricAvailable(detailMetric))
      detailMetric = METRIC_TEMPERATURE;
    hubDataRequestHistory(detailDeviceId());
    redrawSamePage();
    return;
  }
  for (int m = 0; m < METRIC_COUNT; m++)
    if (updateTouchButton(&metricBtns[m], currentTouch.x, currentTouch.y, currentTouch.isPressed) &&
        m != detailMetric && metricAvailable(m))
    {
      detailMetric = m;
      redrawSamePage();
    }
}

// ============================================================================
// Alerts: list (left) + detail of the selected alert (right). Tap a row to select it.
// ============================================================================
static const int AL_X = 10, AL_Y = 10, AL_W = 470, AL_H = 400;
static const int AD_X = 490, AD_W = 300;
static const int ROW_H = 50, ROW_Y0 = 64, ROWS = 6;
static TouchButton alertRows[ROWS];
static bool alertRowsInit = false;

static void levelText(const char *level, char *out, size_t n)
{
  strlcpy(out, level, n);
  for (char *p = out; *p; p++)
    *p = toupper(*p);
}

void drawAlertsPage()
{
  lastAlertsRedraw = millis();
  contentArea.fillScreen(ui::BG);
  ui::card(AL_X, AL_Y, AL_W, AL_H);
  ui::card(AD_X, AL_Y, AD_W, AL_H);

  Alert list[HUB_ALERT_MAX];
  unsigned long fetchedAgo = 0;
  int n = hubDataGetAlerts(list, HUB_ALERT_MAX, &fetchedAgo);
  int serious = 0;
  for (int i = 0; i < n; i++)
    if (ui::alertLevelColor(list[i].level) == ui::BAD)
      serious++;

  char t[48];
  if (n < 0)
    cardHeader(AL_X, AL_Y, AL_W, "Alerts", "LOADING", false);
  else if (serious)
  {
    snprintf(t, sizeof(t), "%d WARN", serious);
    cardHeader(AL_X, AL_Y, AL_W, "Alerts", t, true);
  }
  else
    cardHeader(AL_X, AL_Y, AL_W, "Alerts", "ALL GOOD", false);

  if (n <= 0)
  {
    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawCenterString(n < 0 ? "Loading alerts..." : "No alerts - all good", AL_X + AL_W / 2, AL_Y + 190);
  }
  if (selectedAlert >= (n > 0 ? (n < ROWS ? n : ROWS) : 1))
    selectedAlert = 0;

  for (int i = 0; i < ROWS && i < n; i++)
  {
    int y = AL_Y + ROW_Y0 + i * (ROW_H + 5);
    bool sel = (i == selectedAlert);
    ui::box(AL_X + 12, y, AL_W - 24, ROW_H, sel ? TFT_BLACK : TFT_WHITE);
    contentArea.fillSmoothRoundRect(AL_X + 13, y + 1, 9, ROW_H - 2, 4, ui::alertLevelColor(list[i].level));
    char msg[44];
    strlcpy(msg, list[i].message, sizeof(msg));
    if (strlen(list[i].message) >= sizeof(msg) - 1)
      strcpy(msg + sizeof(msg) - 4, "...");
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(sel ? TFT_WHITE : ui::TEXT);
    contentArea.drawString(msg, AL_X + 32, y + 8);
    long age = ui::ageSeconds(list[i].timestamp);
    char ago[24];
    if (age >= 0)
      ui::ageText(age, ago, sizeof(ago));
    else
      strlcpy(ago, list[i].timestamp, sizeof(ago));
    contentArea.setFont(&fonts::DejaVu9);
    contentArea.setTextColor(sel ? TFT_LIGHTGREY : ui::MUTED);
    contentArea.drawString(ago, AL_X + 32, y + 30);
  }
  if (n > ROWS)
  {
    snprintf(t, sizeof(t), "+%d older", n - ROWS);
    ui::textMuted(t, AL_X + AL_W - 15, AL_Y + AL_H - 20, true);
  }

  // detail card
  cardHeader(AD_X, AL_Y, AD_W, "Detail", nullptr, false);
  if (n > 0)
  {
    const Alert &a = list[selectedAlert];
    char lvl[24];
    levelText(a.level, lvl, sizeof(lvl));
    bool bad = ui::alertLevelColor(a.level) == ui::BAD;
    ui::pill(AD_X + 15, AL_Y + 62, 130, 30, bad ? ui::BAD : TFT_BLACK, lvl, TFT_WHITE);

    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextColor(ui::TEXT);
    int y = ui::wrapText(contentArea, a.message, AD_X + 15, AL_Y + 108, AD_W - 30, 24, 8);
    ui::divider(AD_X + 10, y + 8, AD_W - 20);
    long age = ui::ageSeconds(a.timestamp);
    char ago[24];
    ui::ageText(age, ago, sizeof(ago));
    kv(AD_X + 15, y + 22, AD_X + 80, "When", age >= 0 ? ago : "-");
    contentArea.setFont(&fonts::DejaVu9);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawString(a.timestamp, AD_X + 80, y + 42);
  }
  ui::divider(AD_X + 10, AL_Y + AL_H - 44, AD_W - 20);
  ui::ageText(n >= 0 ? (long)(fetchedAgo / 1000) : -1, t, sizeof(t));
  char upd[48];
  snprintf(upd, sizeof(upd), "List updated %s", n >= 0 ? t : "-");
  ui::textMuted(upd, AD_X + 15, AL_Y + AL_H - 30);
}

void handleAlertsTouch()
{
  if (!alertRowsInit)
  {
    for (int i = 0; i < ROWS; i++)
      alertRows[i] = {AL_X + 12, AL_Y + ROW_Y0 + i * (ROW_H + 5) + 40, AL_W - 24, ROW_H, false, 0, 0, false, 0};
    alertRowsInit = true;
  }
  for (int i = 0; i < ROWS; i++)
    if (updateTouchButton(&alertRows[i], currentTouch.x, currentTouch.y, currentTouch.isPressed) && i != selectedAlert)
    {
      Alert tmp[HUB_ALERT_MAX];
      if (i < hubDataGetAlerts(tmp, HUB_ALERT_MAX))
      {
        selectedAlert = i;
        redrawSamePage();
      }
    }
}

// ============================================================================
// System: real status of every board
// ============================================================================
void drawSystemPage()
{
  lastSystemRedraw = millis();
  contentArea.fillScreen(ui::BG);
  char v[64];
  const int W = 385, H = 200, VX = 130;

  // ---- Hub ----
  bool wifi = WiFi.status() == WL_CONNECTED;
  bool hb = getLastHeartbeatSuccess();
  ui::card(10, 10, W, H);
  cardHeader(10, 10, W, "Hub", wifi ? (hb ? "ONLINE" : "NO BACKEND") : "NO WIFI", !wifi || !hb);
  kv(25, 68, 25 + VX, "WiFi", wifi ? WiFi.SSID().c_str() : "not connected", wifi ? ui::TEXT : ui::BAD);
  if (wifi)
  {
    snprintf(v, sizeof(v), "%s   (%d dBm)", WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
    kv(25, 90, 25 + VX, "IP / signal", v);
  }
  unsigned long up = millis() / 1000;
  snprintf(v, sizeof(v), "%lu h %02lu min", up / 3600, (up / 60) % 60);
  kv(25, 112, 25 + VX, "Uptime", v);
  snprintf(v, sizeof(v), "%u KB   (PSRAM %u KB)", (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getFreePsram() / 1024));
  kv(25, 134, 25 + VX, "Free memory", v);
  kv(25, 156, 25 + VX, "Backend", hb ? "heartbeat OK" : "heartbeat failing", hb ? ui::TEXT : ui::BAD);

  // ---- Doorbell (Backend status document, refreshed every 60 s) ----
  bool dbValid = doorbellStatus.data_valid;
  bool db = dbValid && doorbellOnline;
  ui::card(405, 10, W, H);
  cardHeader(405, 10, W, "Doorbell", !dbValid ? "NO DATA" : (db ? "ONLINE" : "OFFLINE"), !db);
  if (dbValid)
  {
    long hbAge = -1;
    time_t nowT = time(nullptr);
    if (doorbellStatus.last_heartbeat_epoch && nowT > 1700000000)
      hbAge = (long)(nowT - doorbellStatus.last_heartbeat_epoch);
    ui::ageText(hbAge, v, sizeof(v));
    kv(420, 68, 420 + VX, "Last heartbeat", v);
    snprintf(v, sizeof(v), "%s   (%d dBm)", doorbellStatus.ip_address[0] ? doorbellStatus.ip_address : "-", doorbellStatus.wifi_rssi);
    kv(420, 90, 420 + VX, "IP / signal", v);
    unsigned long dup = doorbellStatus.uptime_ms / 1000;
    snprintf(v, sizeof(v), "%lu h %02lu min", dup / 3600, (dup / 60) % 60);
    kv(420, 112, 420 + VX, "Uptime", v);
    snprintf(v, sizeof(v), "%d KB", doorbellStatus.free_heap / 1024);
    kv(420, 134, 420 + VX, "Free memory", v);
    snprintf(v, sizeof(v), "camera %s, mic %s", doorbellStatus.camera_active ? "on" : "off", doorbellStatus.mic_active ? "on" : "off");
    kv(420, 156, 420 + VX, "Stream", v);
  }
  else
    ui::textMuted("Waiting for the doorbell status...", 420, 68);

  // ---- Main Amp (UART) ----
  bool ampAlive = last_amp_pong_time && millis() - last_amp_pong_time < 5000;
  bool ampFresh = ampPlayback.valid && millis() - ampPlayback.updated_ms < AMP_STATUS_STALE_MS;
  ui::card(10, 220, W, H);
  cardHeader(10, 220, W, "Main Amp", ampAlive ? "LINKED" : "NO REPLY", !ampAlive);
  kv(25, 278, 25 + VX, "Playback", !ampFresh ? "-" : (ampPlayback.playing ? "playing" : "stopped"));
  snprintf(v, sizeof(v), "%d / 21", ampPlayback.volume);
  kv(25, 300, 25 + VX, "Volume", ampFresh ? v : "-");
  kv(25, 322, 25 + VX, "Amp WiFi", !ampFresh ? "-" : (ampPlayback.wifi_connected ? "connected" : "off"));
  if (ampFresh && ampPlayback.playing)
  {
    char u[34];
    strlcpy(u, ampPlayback.url, sizeof(u));
    kv(25, 344, 25 + VX, "Source", u);
  }

  // ---- Main Mesh (UART) + room sensors behind it ----
  bool meshAlive = last_mesh_pong_time && millis() - last_mesh_pong_time < 5000;
  ui::card(405, 220, W, H);
  cardHeader(405, 220, W, "Main Mesh", meshAlive ? "LINKED" : "NO REPLY", !meshAlive);
  if (meshLocalSensors.valid)
  {
    ui::ageText((long)((millis() - meshLocalSensors.timestamp) / 1000), v, sizeof(v));
    kv(420, 278, 420 + VX, "Hub sensors", v);
  }
  else
    kv(420, 278, 420 + VX, "Hub sensors", "no data", ui::BAD);
  for (int i = 0; i < ROOM_COUNT; i++)
  {
    SensorData s;
    bool ok = hubDataGetRoom(i, &s);
    long age = ok ? ui::ageSeconds(s.last_updated) : -1;
    bool fresh = age >= 0 && age <= FRESH_SEC;
    char ago[32];
    if (ok)
      ui::ageText(age, ago, sizeof(ago));
    else
      strcpy(ago, "no data");
    kv(420, 300 + i * 22, 420 + VX, ROOMS[i].name, ago, fresh ? ui::TEXT : ui::BAD);
  }
}

void handleSystemTouch()
{
  // read-only page; navigation is on the pads / bottom bar
}

// ============================================================================
// Snapshot: latest doorbell picture, downloaded in the background
// ============================================================================
static const int S_X = 10, S_Y = 10, S_W = 530, S_H = 400;
static const int IMG_X = 25, IMG_Y = 64, IMG_W = 500, IMG_H = 330; // content coords
static ui::ButtonPanel snapPanel(550, 190, 240, 256);
static int sRefresh = -1, sLive = -1, sBack = -1;
static bool snapInit = false;
static LGFX_Sprite snapSpr(&lcd);
static bool snapSprReady = false;

void drawSnapshotPage()
{
  contentArea.fillScreen(ui::BG);
  ui::card(S_X, S_Y, S_W, S_H);
  unsigned long age = 0;
  SnapshotState st = hubDataSnapshotState(&age);
  cardHeader(S_X, S_Y, S_W, "Front Door", st == SNAP_LOADING ? "LOADING" : (st == SNAP_FAILED ? "FAILED" : "SNAPSHOT"),
             st == SNAP_FAILED);
  contentArea.fillRect(IMG_X, IMG_Y, IMG_W, IMG_H, TFT_BLACK); // image area (drawn after the push)
  contentArea.setFont(&fonts::DejaVu18);
  contentArea.setTextColor(TFT_LIGHTGREY);
  if (st == SNAP_LOADING || st == SNAP_NONE)
    contentArea.drawCenterString("Downloading the latest picture...", IMG_X + IMG_W / 2, IMG_Y + IMG_H / 2 - 9);
  else if (st == SNAP_FAILED)
    contentArea.drawCenterString("No picture (doorbell not streaming?)", IMG_X + IMG_W / 2, IMG_Y + IMG_H / 2 - 9);

  // info card (right, above the buttons)
  ui::card(550, 10, 240, 170);
  ui::cardTitle("Picture", 565, 22);
  ui::divider(560, 58, 220);
  char v[40];
  if (st == SNAP_READY)
  {
    ui::ageText((long)(age / 1000), v, sizeof(v));
    char line[48];
    snprintf(line, sizeof(line), "Downloaded %s", v);
    ui::textMuted(line, 565, 72);
  }
  ui::textMuted("Latest frame the doorbell", 565, 100);
  ui::textMuted("camera sent to the server.", 565, 118);
  ui::textMuted("Live view shows video.", 565, 146);
}

static void initSnapPanel()
{
  if (snapInit)
    return;
  sRefresh = snapPanel.add(550, 190, 240, 60, "Refresh");
  sLive = snapPanel.add(550, 258, 240, 60, "Live view", ui::BTN_GO, ui::BTN_GO_DOWN);
  sBack = snapPanel.add(550, 386, 240, 54, "Home");
  snapInit = true;
}

void handleSnapshotTouch()
{
  initSnapPanel();
  int c = snapPanel.update(currentTouch.x, currentTouch.y, currentTouch.isPressed);
  if (c == sRefresh)
  {
    hubDataRequestSnapshot();
    redrawSamePage();
  }
  else if (c == sLive)
    cur_Screen = SCREEN_CAMERA_VIEW;
  else if (c == sBack)
    cur_Screen = SCREEN_HOME;
}

// The doorbell's JPEG is BGR-labelled (see camera_view.cpp): decode into a 16-bit sprite,
// swap red and blue, then push it into the image area.
static void drawSnapshotImage()
{
  const uint8_t *jpg;
  size_t len;
  if (hubDataSnapshotState() != SNAP_READY || !hubDataBorrowSnapshot(&jpg, &len))
    return;
  if (!snapSprReady)
  {
    snapSpr.setColorDepth(16);
    snapSpr.setPsram(true);
    snapSprReady = snapSpr.createSprite(IMG_W, IMG_H);
  }
  if (snapSprReady)
  {
    snapSpr.fillSprite(TFT_BLACK);
    snapSpr.drawJpg(jpg, len, 0, 0, IMG_W, IMG_H, 0, 0, 0.0f, 0.0f, datum_t::middle_center);
  }
  hubDataReleaseSnapshot();
  if (!snapSprReady)
    return;
  uint16_t *px = (uint16_t *)snapSpr.getBuffer();
  const size_t n = (size_t)IMG_W * IMG_H;
  for (size_t i = 0; i < n; i++)
  {
    uint16_t v = __builtin_bswap16(px[i]);
    px[i] = __builtin_bswap16((uint16_t)(((v & 0x001F) << 11) | (v & 0x07E0) | (v >> 11)));
  }
  snapSpr.pushSprite(&lcd, IMG_X, IMG_Y + 40);
}

// ============================================================================
// Pushing (no blink): pages with buttons never paint over their own button panel
// ============================================================================
bool pagesPushContent(int screen)
{
  if (screen == SCREEN_ROOM_DETAIL)
  {
    ui::pushContentExcept(M_X, 362, M_W, 88);
    return true;
  }
  if (screen == SCREEN_DOORBELL_SNAPSHOTS)
  {
    ui::pushContentExcept(550, 190, 240, 256);
    return true;
  }
  return false;
}

void pagesPostPush(int screen, bool contentPushed)
{
  if (screen == SCREEN_ROOM_DETAIL)
  {
    initDetailPanel();
    detailPanel.push(contentPushed);
  }
  else if (screen == SCREEN_DOORBELL_SNAPSHOTS)
  {
    initSnapPanel();
    snapPanel.push(contentPushed);
    // draw the picture after a content push (it painted the black image area) or when a new
    // picture has arrived
    static unsigned long drawnTakenAt = 0;
    unsigned long age = 0;
    SnapshotState st = hubDataSnapshotState(&age);
    unsigned long takenAt = millis() - age;
    bool newPicture = takenAt > drawnTakenAt + 200 || takenAt + 200 < drawnTakenAt; // tolerate ms jitter
    if (st == SNAP_READY && (contentPushed || newPicture))
    {
      drawSnapshotImage();
      drawnTakenAt = takenAt;
    }
  }
}
