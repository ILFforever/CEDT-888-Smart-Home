#include "home_page.h"
#include "ui_kit.h"
#include "hub_data.h"
#include "pages.h"
#include "screen_definitions.h"
#include "GUI/screen_manager.h"
#include "uart_slaves.h"
#include <WiFi.h>
#include <time.h>
#include <math.h>

// ============================================================================
// Landing page (see home_page.h). contentArea coords; screen y = content y + 40.
// ============================================================================

// ---- layout ----
static const int L_X = 10, L_Y = 10, L_W = 530, L_H = 400; // left card
static const int R_X = 550, R_W = 240;                     // right column
static const int ENV_Y = 72, ENV_H = 88, ENV_W = 160;
static const int ROOM_Y = 198, ROOM_H = 82, ROOM_W = 160;
static const int ALERT_Y = 316, ALERT_H = 38;
// separator lines between the sections of the left card
static const int DIV_1 = 64, DIV_2 = 170, DIV_3 = 290;
static const int ENV_X[3] = {25, 195, 365};

// Button column (screen coordinates)
static ui::ButtonPanel panel(R_X, 190, R_W, 256);
static int bLive = -1, bLock = -1, bUnlock = -1, bRooms = -1, bAlerts = -1, bSystem = -1;
static bool panelInit = false;

// Tap targets on the left card (screen coordinates)
static TouchButton roomTap[ROOM_COUNT];
static TouchButton alertTap[2];
static bool tapsInit = false;

static unsigned long lastClockRedraw = 0;
static LockJobState shownLock = LOCKJOB_IDLE;

// ----------------------------------------------------------------------------
static void initPanel()
{
  if (panelInit)
    return;
  bLive = panel.add(R_X, 190, R_W, 60, "Live view", ui::BTN_GO, ui::BTN_GO_DOWN);
  bLock = panel.add(R_X, 258, 115, 56, "Lock");
  bUnlock = panel.add(R_X + 125, 258, 115, 56, "Unlock");
  bRooms = panel.add(R_X, 322, 115, 56, "Rooms");
  bAlerts = panel.add(R_X + 125, 322, 115, 56, "Alerts");
  bSystem = panel.add(R_X, 386, R_W, 54, "System");
  panelInit = true;
}

static void initTaps()
{
  if (tapsInit)
    return;
  for (int i = 0; i < ROOM_COUNT; i++)
    roomTap[i] = {ENV_X[i], ROOM_Y + 40, ROOM_W, ROOM_H, false, 0, 0, false, 0};
  for (int i = 0; i < 2; i++)
    alertTap[i] = {25, ALERT_Y + i * (ALERT_H + 6) + 40, 500, ALERT_H, false, 0, 0, false, 0};
  tapsInit = true;
}

static const char *greeting()
{
  struct tm t;
  if (!getLocalTime(&t, 0))
    return "Welcome home";
  if (t.tm_hour < 12)
    return "Good morning";
  if (t.tm_hour < 18)
    return "Good afternoon";
  return "Good evening";
}

// ----------------------------------------------------------------------------
void homeOnEnter()
{
  initPanel();
  initTaps();
  panel.invalidate();
  hubDataRefreshNow();
}

void drawHomeContent()
{
  initPanel();
  lastClockRedraw = millis();
  contentArea.fillScreen(ui::BG);
  char v[48];

  // ================= Left card =================
  ui::card(L_X, L_Y, L_W, L_H);
  ui::cardTitle(greeting(), 25, 20);

  struct tm t;
  if (getLocalTime(&t, 0))
  {
    strftime(v, sizeof(v), "%A %d %B", &t);
    ui::textMuted(v, 25, 48);
  }

  // Status pill: WiFi / alerts summary
  Alert al[HUB_ALERT_MAX];
  int nAlerts = hubDataGetAlerts(al, HUB_ALERT_MAX);
  int serious = 0;
  for (int i = 0; i < nAlerts; i++)
    if (strcasecmp(al[i].level, "error") == 0 || strcasecmp(al[i].level, "critical") == 0 ||
        strcasecmp(al[i].level, "warning") == 0 || strcasecmp(al[i].level, "warn") == 0)
      serious++;
  if (WiFi.status() != WL_CONNECTED)
    ui::pill(375, 18, 150, 34, TFT_DARKGREY, "OFFLINE", TFT_WHITE);
  else if (nAlerts < 0)
    ui::pill(375, 18, 150, 34, TFT_LIGHTGREY, "LOADING");
  else if (serious > 0)
  {
    snprintf(v, sizeof(v), "%d WARNING%s", serious, serious > 1 ? "S" : "");
    ui::pill(375, 18, 150, 34, ui::WARN, v, TFT_WHITE);
  }
  else
    ui::pill(375, 18, 150, 34, TFT_BLACK, "ALL GOOD", TFT_WHITE);

  ui::divider(20, DIV_1, L_W - 20);
  ui::divider(20, DIV_2, L_W - 20);
  ui::divider(20, DIV_3, L_W - 20);

  // Hub environment (Main Mesh DHT11 + PMS5003, arrives over UART)
  bool envOk = meshLocalSensors.valid && millis() - meshLocalSensors.timestamp < 60000;
  char a[16], b[16], c[16];
  if (envOk)
  {
    snprintf(a, sizeof(a), "%.1f C", meshLocalSensors.temperature);
    snprintf(b, sizeof(b), "%.0f %%", meshLocalSensors.humidity);
    snprintf(c, sizeof(c), "%d ug/m3", meshLocalSensors.pm2_5);
  }
  else
  {
    strcpy(a, "--");
    strcpy(b, "--");
    strcpy(c, "--");
  }
  ui::tile(ENV_X[0], ENV_Y, ENV_W, ENV_H, ui::C_TEMP, "Temperature", a);
  ui::tile(ENV_X[1], ENV_Y, ENV_W, ENV_H, ui::C_HUM, "Humidity", b);
  ui::tile(ENV_X[2], ENV_Y, ENV_W, ENV_H, ui::C_AIR, "PM 2.5", c);
  if (!envOk)
    ui::textMuted("Hub sensors: waiting for Main Mesh", 25, ENV_Y + ENV_H + 4);

  // Rooms strip (tap = room detail)
  ui::textMuted("Rooms", 25, ROOM_Y - 20);
  ui::textMuted("tap a room for its graph", 525, ROOM_Y - 20, true);
  for (int i = 0; i < ROOM_COUNT; i++)
  {
    int x = ENV_X[i];
    ui::box(x, ROOM_Y, ROOM_W, ROOM_H);
    SensorData s;
    bool ok = hubDataGetRoom(i, &s);
    long age = ok ? ui::ageSeconds(s.last_updated) : -1;
    bool fresh = age >= 0 && age < 900;
    ui::dot(x + ROOM_W - 14, ROOM_Y + 14, !ok ? TFT_DARKGREY : (fresh ? ui::OK : ui::WARN), 6);
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(ui::TEXT);
    contentArea.drawString(ROOMS[i].name, x + 10, ROOM_Y + 8);
    contentArea.setFont(&fonts::DejaVu24);
    if (ok)
      snprintf(v, sizeof(v), "%.1f C", s.temperature);
    else
      strcpy(v, "--");
    contentArea.drawString(v, x + 10, ROOM_Y + 30);
    char ago[24];
    if (ok)
      ui::ageText(age, ago, sizeof(ago));
    else
      strcpy(ago, "no data");
    // humidity + carbon monoxide (hidden when stale, like the Frontend), else the age
    bool coOk = ok && fresh && !isnan(s.co_ppm);
    if (coOk)
      snprintf(v, sizeof(v), "%.0f%%  |  CO %.0f ppm", s.humidity, s.co_ppm);
    else if (ok)
      snprintf(v, sizeof(v), "%.0f%%  |  %s", s.humidity, ago);
    else
      snprintf(v, sizeof(v), "%s", ago);
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(coOk && ui::coAlarm(s.co_ppm) ? ui::BAD : ui::MUTED);
    contentArea.drawString(v, x + 10, ROOM_Y + 60);
  }

  // Latest alerts (tap = Alerts page)
  ui::textMuted("Latest alerts", 25, ALERT_Y - 20);
  ui::textMuted("see all on Alerts", 525, ALERT_Y - 20, true);
  if (nAlerts <= 0)
  {
    ui::box(25, ALERT_Y, 500, ALERT_H);
    ui::textMuted(nAlerts < 0 ? "Loading..." : "No alerts - all good", 40, ALERT_Y + 12);
  }
  for (int i = 0; i < 2 && i < nAlerts; i++)
  {
    int y = ALERT_Y + i * (ALERT_H + 6);
    ui::box(25, y, 500, ALERT_H);
    contentArea.fillSmoothRoundRect(26, y + 1, 10, ALERT_H - 2, 4, ui::alertLevelColor(al[i].level));
    char msg[48];
    strlcpy(msg, al[i].message, sizeof(msg));
    if (strlen(al[i].message) >= sizeof(msg) - 1)
      strcpy(msg + sizeof(msg) - 4, "...");
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(ui::TEXT);
    contentArea.drawString(msg, 45, y + 12);
    char ago[24];
    long ageA = ui::ageSeconds(al[i].timestamp);
    if (ageA >= 0)
      ui::ageText(ageA, ago, sizeof(ago));
    else
      strlcpy(ago, al[i].timestamp, sizeof(ago));
    ui::textMuted(ago, 515, y + 12, true);
  }

  // ================= Right column: Front Door card =================
  ui::card(R_X, 10, R_W, 130);
  ui::cardTitle("Front Door", R_X + 15, 20);
  ui::divider(R_X + 10, 48, R_W - 20);
  bool dbOk = doorbellStatus.data_valid && doorbellOnline;
  ui::dot(R_X + R_W - 22, 32, !doorbellStatus.data_valid ? TFT_DARKGREY : (dbOk ? ui::OK : ui::BAD));
  contentArea.setFont(&fonts::DejaVu18);
  contentArea.setTextColor(!doorbellStatus.data_valid ? ui::MUTED : (dbOk ? ui::OK : ui::BAD));
  contentArea.drawString(!doorbellStatus.data_valid ? "No data" : (dbOk ? "Online" : "Offline"), R_X + 15, 56);
  if (doorbellStatus.data_valid)
  {
    snprintf(v, sizeof(v), "Wi-Fi %d dBm", doorbellStatus.wifi_rssi);
    ui::textMuted(v, R_X + 15, 80);
  }
  if (doorbellRingTime > 0)
  {
    unsigned long ago = (millis() - doorbellRingTime) / 1000;
    if (ago < 60)
      snprintf(v, sizeof(v), "Bell rang %lus ago", ago);
    else if (ago < 3600)
      snprintf(v, sizeof(v), "Bell rang %lu min ago", ago / 60);
    else
      snprintf(v, sizeof(v), "Bell rang %lu h ago", ago / 3600);
  }
  else
    snprintf(v, sizeof(v), "No ring since start-up");
  ui::textMuted(v, R_X + 15, 104);
}

// ----------------------------------------------------------------------------
void handleHomeTouch()
{
  initPanel();
  initTaps();
  int clicked = panel.update(currentTouch.x, currentTouch.y, currentTouch.isPressed);
  if (clicked == bLive)
    cur_Screen = SCREEN_CAMERA_VIEW;
  else if (clicked == bLock)
    hubDataRequestLock(false);
  else if (clicked == bUnlock)
    hubDataRequestLock(true);
  else if (clicked == bRooms)
    cur_Screen = SCREEN_ROOMS;
  else if (clicked == bAlerts)
    cur_Screen = SCREEN_ALERTS;
  else if (clicked == bSystem)
    cur_Screen = SCREEN_SYSTEM;
  if (clicked >= 0)
    return;

  for (int i = 0; i < ROOM_COUNT; i++)
    if (updateTouchButton(&roomTap[i], currentTouch.x, currentTouch.y, currentTouch.isPressed))
    {
      openRoomDetail(i);
      return;
    }
  for (int i = 0; i < 2; i++)
    if (updateTouchButton(&alertTap[i], currentTouch.x, currentTouch.y, currentTouch.isPressed))
    {
      openAlertsAt(i);
      return;
    }
}

// Lock / Unlock buttons show the background job's progress in their labels
static void updateLockLabels()
{
  bool unlock = false;
  unsigned long age = 0;
  LockJobState st = hubDataLockJob(&unlock, &age);
  if ((st == LOCKJOB_DONE || st == LOCKJOB_FAILED) && age > 4000)
    st = LOCKJOB_IDLE; // feedback shown for 4 s
  if (st == shownLock && st == LOCKJOB_IDLE)
    return;
  shownLock = st;

  panel.setLabel(bLock, "Lock");
  panel.setLabel(bUnlock, "Unlock");
  panel.setColors(bLock, ui::BTN, ui::BTN_DOWN);
  panel.setColors(bUnlock, ui::BTN, ui::BTN_DOWN);
  panel.setEnabled(bLock, st != LOCKJOB_BUSY);
  panel.setEnabled(bUnlock, st != LOCKJOB_BUSY);
  int id = unlock ? bUnlock : bLock;
  if (st == LOCKJOB_BUSY)
    panel.setLabel(id, unlock ? "Unlocking" : "Locking");
  else if (st == LOCKJOB_DONE)
  {
    panel.setLabel(id, unlock ? "Unlocked" : "Locked");
    panel.setColors(id, ui::BTN_GO, ui::BTN_GO_DOWN);
  }
  else if (st == LOCKJOB_FAILED)
  {
    panel.setLabel(id, "Failed");
    panel.setColors(id, ui::BTN_STOP, ui::BTN_STOP_DOWN);
  }
}

void homePostPush(bool contentPushed)
{
  initPanel();
  updateLockLabels();
  panel.push(contentPushed); // the full content push painted over the column

  // "x min ago" texts and the greeting: refresh the card once a minute
  if (millis() - lastClockRedraw > 60000)
    contentNeedsUpdate = true;
}

// Push the content sprite to the panel clipped to the data areas: the left card and the Front
// Door card. The button column below the Front Door card is not touched, so it never blinks.
// (Unchanged pixels are rewritten with the same value, which is invisible.)
void homePushContent()
{
  lcd.setClipRect(0, 40, R_X - 2, 420);           // left card (stops above the bottom bar)
  contentArea.pushSprite(0, 40);
  lcd.setClipRect(R_X - 2, 40, 800 - (R_X - 2), 150); // Front Door card, above the buttons
  contentArea.pushSprite(0, 40);
  lcd.clearClipRect();
}
