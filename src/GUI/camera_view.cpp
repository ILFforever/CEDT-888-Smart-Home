#include "camera_view.h"
#include "screen_definitions.h"
#include "GUI/screen_manager.h"
#include "touch_button.h"
#include "hub_network.h"
#include "camera_stream.h"
#include "ui_kit.h"

// Defined in main.cpp: slows/stops loop tasks that block while the video is on screen
void cameraViewLoopMode(bool active);
void updateBotBar(); // screen_manager.cpp

// Defined in screen_manager.cpp
void drawLoadingIndicator(LGFX_Sprite *sprite, int cx, int cy);

static CameraStreamState streamState = CAM_IDLE;
static CameraAudioState audioState = CAM_AUDIO_OFF;
static bool audioMuted = false;
static volatile bool audioCardDirty = false;
static unsigned long connectingSince = 0;
static unsigned long lastWaitDraw = 0;
static int statFps = 0;
static int statLatencyMs = 0;

static bool camNeedsRedraw = true; // full contentArea redraw wanted (state transitions only)
static bool btnDirty = true;       // button column must be repainted on the panel
static unsigned long lastInteraction = 0;
static unsigned long lastStatsDraw = 0;
static unsigned long drawMsSum = 0, drawCount = 0, lastDrawLog = 0;
static const unsigned long INACTIVITY_MS = 120000;

static volatile CameraTrigger pendingTrigger = CAM_TRIGGER_MANUAL;
static unsigned long callEndedAt = 0; // doorbell ended its call: show it, then go Home

// Touch buttons (screen coordinates = content y + 40). They are drawn into their own small
// sprite and pushed alone, so the 800x480 touchArea is never pushed while the Camera View is up.
static TouchButton btnStartStop = {550, 280, 240, 56};
static TouchButton btnMute = {550, 346, 115, 56};
static TouchButton btnSnaps = {675, 346, 115, 56};
static TouchButton btnBack = {550, 412, 240, 38};
static const int BTN_SPR_X = 550, BTN_SPR_Y = 270, BTN_SPR_W = 250, BTN_SPR_H = 184;
static LGFX_Sprite btnSprite(&lcd);
static void drawButton(const TouchButton &b, const char *label, uint16_t color, uint16_t pressedColor);
static bool btnSpriteReady = false;
static bool lastRunning = false;

// ----------------------------------------------------------------------------
// State
// ----------------------------------------------------------------------------
void setCameraStreamState(CameraStreamState state)
{
  if (state == streamState)
    return;
  if ((state == CAM_CONNECTING || state == CAM_RECONNECTING) &&
      !(streamState == CAM_CONNECTING || streamState == CAM_RECONNECTING))
    connectingSince = millis();
  streamState = state;
  if (state != CAM_LIVE)
  {
    statFps = 0;
    statLatencyMs = 0;
  }
  camNeedsRedraw = true;
  forcePageUpdate = true;
}


void setCameraAudioState(CameraAudioState state)
{
  if (state == audioState)
    return;
  audioState = state;
  // While video is live a full redraw would blank it: repaint only the audio text on the panel.
  if (streamState == CAM_LIVE)
    audioCardDirty = true;
  else
  {
    camNeedsRedraw = true;
    forcePageUpdate = true;
  }
}

static void audioTextFor(const char **text, uint16_t *color)
{
  *text = "Off";
  *color = TFT_DARKGREY;
  if (audioMuted)
  {
    *text = "Muted";
    *color = TFT_RED;
  }
  else if (audioState == CAM_AUDIO_PLAYING)
  {
    *text = "Playing";
    *color = TFT_BLACK;
  }
  else if (audioState == CAM_AUDIO_WAITING)
  {
    *text = "Waiting...";
    *color = TFT_DARKGREY;
  }
  else if (audioState == CAM_AUDIO_ERROR)
  {
    *text = "Amp error";
    *color = TFT_RED;
  }
}

void setCameraStreamStats(int fps, int latencyMs)
{
  statFps = fps;
  statLatencyMs = latencyMs;
}

CameraStreamState getCameraStreamState() { return streamState; }
CameraAudioState getCameraAudioState() { return audioState; }
bool cameraViewAudioMuted() { return audioMuted; }

bool cameraViewNeedsFullRedraw() { return camNeedsRedraw; }

// Map the network session state onto the UI state (UI loop only)
static void syncSessionState()
{
  if (cameraSessionTakeCallEnded())
    callEndedAt = millis();
  CameraStreamState ui = CAM_IDLE;
  if (cameraSessionWanted())
  {
    switch (cameraSessionState())
    {
    case CAMSESS_LIVE:
      ui = CAM_LIVE;
      break;
    case CAMSESS_RECONNECTING:
      ui = CAM_RECONNECTING;
      break;
    case CAMSESS_OFFLINE:
      ui = CAM_OFFLINE;
      break;
    default:
      ui = CAM_CONNECTING;
      break;
    }
  }
  setCameraStreamState(ui);
  setCameraStreamStats(cameraStreamFps(), 0);
}

// The doorbell camera sends BGR-labelled image data (the web Frontend fixes it with an SVG
// red/blue swap filter, see Frontend doorbell/page.tsx). We do the same here: decode into an
// off-screen 16-bit sprite, exchange the R and B channels, then push it to the panel.
#define CAM_SWAP_RB 1

static LGFX_Sprite frameSpr(&lcd);
static bool frameSprReady = false;

static void drawFrameToPanel(const uint8_t *jpg, size_t len)
{
  // Content sits 40 px below the top bar. LovyanGFX takes the TOP-LEFT of the box and the datum
  // centres the image inside the maxW x maxH box (not around x,y).
  const int bx = CAM_VIDEO_X;
  const int by = CAM_VIDEO_Y + 40;

#if CAM_SWAP_RB
  if (!frameSprReady)
  {
    frameSpr.setColorDepth(16);
    frameSpr.setPsram(true);
    frameSprReady = frameSpr.createSprite(CAM_VIDEO_W, CAM_VIDEO_H);
    if (frameSprReady)
      frameSpr.fillSprite(TFT_BLACK);
  }
  if (frameSprReady)
  {
    frameSpr.drawJpg(jpg, len, 0, 0, CAM_VIDEO_W, CAM_VIDEO_H, 0, 0, 0.0f, 0.0f, datum_t::middle_center);
    // Sprite memory holds RGB565 byte-swapped (high byte first): swap bytes, exchange R/B, swap back.
    uint16_t *px = (uint16_t *)frameSpr.getBuffer();
    const size_t n = (size_t)CAM_VIDEO_W * CAM_VIDEO_H;
    for (size_t i = 0; i < n; i++)
    {
      uint16_t v = __builtin_bswap16(px[i]);
      uint16_t out = (uint16_t)(((v & 0x001F) << 11) | (v & 0x07E0) | (v >> 11));
      px[i] = __builtin_bswap16(out);
    }
    frameSpr.pushSprite(&lcd, bx, by);
    return;
  }
#endif
  lcd.drawJpg(jpg, len, bx, by, CAM_VIDEO_W, CAM_VIDEO_H, 0, 0, 0.0f, 0.0f, datum_t::middle_center);
}

// ----------------------------------------------------------------------------
// Actions
// ----------------------------------------------------------------------------
void cameraViewToggleStream()
{
  lastInteraction = millis();
  if (cameraSessionWanted())
    cameraSessionStop();
  else
    cameraSessionStart(CAM_TRIGGER_MANUAL);
  syncSessionState();
  updateBotBar(); // Start/Stop label
  btnDirty = true;
}

void cameraViewToggleMute()
{
  lastInteraction = millis();
  audioMuted = !audioMuted;
  camNeedsRedraw = true;
  forcePageUpdate = true;
  btnDirty = true;
}

void cameraViewOpenFromRing()
{
  if (cur_Screen == SCREEN_CAMERA_VIEW)
    return; // already open: the running session just continues
  pendingTrigger = CAM_TRIGGER_RING;
  skipPageTransition = true;
  cur_Screen = SCREEN_CAMERA_VIEW;
}

void cameraViewOnEnter()
{
  callEndedAt = 0;
  CameraTrigger t = pendingTrigger;
  pendingTrigger = CAM_TRIGGER_MANUAL; // consumed
  lastInteraction = millis();
  camNeedsRedraw = true;
  btnDirty = true;
  forcePageUpdate = true;
  cameraViewLoopMode(true);
  cameraSessionStart(t); // auto-start (idempotent if a session is already running)
  syncSessionState();
}

void cameraViewOnLeave()
{
  cameraSessionStop(); // non-blocking; the session task sends camera_stop
  setCameraStreamState(CAM_IDLE);
  setCameraAudioState(CAM_AUDIO_OFF);
  cameraViewLoopMode(false);
}

// Called at the start of every updateContent() tick while the Camera View is up
void cameraViewSync() { syncSessionState(); }

// Called at the end of updateContent() after the sprite pushes (panel is up to date)
void cameraViewPostPush(bool contentWasPushed)
{
  unsigned long now = millis();
  if (contentWasPushed)
    btnDirty = true; // the content push overwrote the button column

  // The doorbell ended its call: say so in the video area for 2.5 s, then go back Home
  if (callEndedAt)
  {
    static unsigned long drawn = 0;
    if (drawn != callEndedAt)
    {
      drawn = callEndedAt;
      lcd.fillRect(CAM_VIDEO_X, CAM_VIDEO_Y + 40, CAM_VIDEO_W, CAM_VIDEO_H, TFT_BLACK);
      lcd.setFont(&fonts::DejaVu24);
      lcd.setTextColor(TFT_WHITE, TFT_BLACK);
      lcd.drawCenterString("Call ended", CAM_VIDEO_X + CAM_VIDEO_W / 2, CAM_VIDEO_Y + 40 + CAM_VIDEO_H / 2 - 12);
    }
    if (now - callEndedAt > 2500)
    {
      callEndedAt = 0;
      cur_Screen = SCREEN_HOME;
    }
    return;
  }

  // Inactivity timeout: leave through the normal screen-change hook (stops the session)
  if (now - lastInteraction > INACTIVITY_MS)
  {
    cur_Screen = SCREEN_HOME;
    return;
  }

  // Newest frame, drawn on the UI loop only
  const uint8_t *jpg = nullptr;
  size_t len = 0;
  if (streamState == CAM_LIVE && cameraStreamTakeFrame(&jpg, &len))
  {
    unsigned long t0 = millis();
    drawFrameToPanel(jpg, len);
    unsigned long dt = millis() - t0;
    cameraStreamReleaseFrame();
    drawMsSum += dt;
    drawCount++;
    if (now - lastDrawLog > 5000 && drawCount)
    {
      Serial.printf("[CamView] drawJpg avg %lu ms over %lu frames, %d fps\n", drawMsSum / drawCount, drawCount, statFps);
      drawMsSum = drawCount = 0;
      lastDrawLog = now;
    }
  }

  // Waiting for the doorbell can take 2-15 s: show a live seconds counter so the screen never
  // looks frozen (drawn straight on the panel, no sprite push).
  if ((streamState == CAM_CONNECTING || streamState == CAM_RECONNECTING) && now - lastWaitDraw > 500)
  {
    lastWaitDraw = now;
    char msg[48];
    snprintf(msg, sizeof(msg), "Waking the doorbell camera... %lus", (now - connectingSince) / 1000);
    lcd.fillRect(60, 326, 430, 24, TFT_BLACK);
    lcd.setFont(&fonts::DejaVu12);
    lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    lcd.drawCenterString(msg, 275, 332);
  }

  // Audio state changed while live: repaint just the audio text
  if (audioCardDirty)
  {
    audioCardDirty = false;
    const char *t;
    uint16_t c;
    audioTextFor(&t, &c);
    lcd.fillRect(632, 40 + 168, 150, 26, TFT_WHITE);
    lcd.setFont(&fonts::DejaVu18);
    lcd.setTextColor(c, TFT_WHITE);
    lcd.drawString(t, 635, 40 + 172);
  }

  // Status text (fps) refreshed straight on the panel once a second: no sprite push
  if (streamState == CAM_LIVE && now - lastStatsDraw > 1000)
  {
    lastStatsDraw = now;
    char stats[32];
    snprintf(stats, sizeof(stats), "%d fps", statFps);
    lcd.fillRect(300, 404, 232, 30, TFT_WHITE);
    lcd.setFont(&fonts::DejaVu18);
    lcd.setTextColor(ui::MUTED, TFT_WHITE);
    lcd.drawRightString(stats, 522, 412);
  }

  // Button column: only repaint when something changed
  if (btnSpriteReady)
  {
    bool running = cameraSessionWanted();
    if (running != lastRunning)
    {
      lastRunning = running;
      btnDirty = true;
    }
    if (btnDirty)
    {
      btnDirty = false;
      btnSprite.fillSprite(TFT_BLACK);
      if (running)
        drawButton(btnStartStop, "Stop", ui::BTN_STOP, ui::BTN_STOP_DOWN);
      else
        drawButton(btnStartStop, "Start", ui::BTN_GO, ui::BTN_GO_DOWN);
      drawButton(btnMute, audioMuted ? "Unmute" : "Mute", ui::BTN, ui::BTN_DOWN);
      drawButton(btnSnaps, "Snaps", ui::BTN, ui::BTN_DOWN);
      drawButton(btnBack, "Back", ui::BTN, ui::BTN_DOWN);
      btnSprite.pushSprite(&lcd, BTN_SPR_X, BTN_SPR_Y);
    }
  }
}

// ----------------------------------------------------------------------------
// Drawing helpers
// ----------------------------------------------------------------------------
// status pill: green = live (the only green, like Home's Live view), black = working on it,
// red = a problem, light grey = idle
static uint16_t stateColor()
{
  switch (streamState)
  {
  case CAM_LIVE:
    return ui::BTN_GO;
  case CAM_CONNECTING:
    return TFT_BLACK;
  case CAM_RECONNECTING:
  case CAM_OFFLINE:
    return ui::BAD;
  default:
    return TFT_LIGHTGREY;
  }
}

static const char *stateLabel()
{
  switch (streamState)
  {
  case CAM_LIVE:
    return "LIVE";
  case CAM_CONNECTING:
    return "CONNECTING";
  case CAM_RECONNECTING:
    return "RECONNECTING";
  case CAM_OFFLINE:
    return "OFFLINE";
  default:
    return "READY";
  }
}

static void drawCameraIcon(int cx, int cy, uint16_t color)
{
  contentArea.fillSmoothRoundRect(cx - 28, cy - 16, 56, 38, 6, color);
  contentArea.fillRect(cx - 12, cy - 22, 24, 8, color);
  contentArea.fillSmoothCircle(cx, cy + 3, 12, TFT_BLACK);
  contentArea.fillSmoothCircle(cx, cy + 3, 7, color);
}

static void drawSpeakerIcon(int cx, int cy, uint16_t color, bool muted)
{
  contentArea.fillRect(cx - 14, cy - 6, 8, 12, color);
  contentArea.fillTriangle(cx - 6, cy - 6, cx + 6, cy - 16, cx + 6, cy + 16, color);
  contentArea.fillTriangle(cx - 6, cy - 6, cx - 6, cy + 6, cx + 6, cy + 16, color);
  if (muted)
  {
    contentArea.drawLine(cx + 12, cy - 10, cx + 26, cy + 10, TFT_RED);
    contentArea.drawLine(cx + 13, cy - 10, cx + 27, cy + 10, TFT_RED);
    contentArea.drawLine(cx + 26, cy - 10, cx + 12, cy + 10, TFT_RED);
    contentArea.drawLine(cx + 27, cy - 10, cx + 13, cy + 10, TFT_RED);
  }
  else
  {
    contentArea.drawArc(cx + 6, cy, 12, 14, 320, 360, color);
    contentArea.drawArc(cx + 6, cy, 12, 14, 0, 40, color);
    contentArea.drawArc(cx + 6, cy, 20, 22, 320, 360, color);
    contentArea.drawArc(cx + 6, cy, 20, 22, 0, 40, color);
  }
}

// ----------------------------------------------------------------------------
// Content (contentArea)
// ----------------------------------------------------------------------------
void drawCameraViewContent()
{
  camNeedsRedraw = false;
  contentArea.fillScreen(ui::BG);

  // ---- Video card (left): bordered card, black viewport, status strip under it ----
  ui::card(10, 10, 530, 400);
  contentArea.fillSmoothRoundRect(18, 18, 514, 336, 6, TFT_BLACK);

  const int vcx = 275; // viewport centre
  const int vcy = 186;
  contentArea.setTextSize(1);
  contentArea.setFont(&fonts::DejaVu18);

  switch (streamState)
  {
  case CAM_IDLE:
    drawCameraIcon(vcx, vcy - 24, TFT_DARKGREY);
    contentArea.setTextColor(TFT_LIGHTGREY);
    contentArea.drawCenterString("Tap Start to view the front door", vcx, vcy + 30);
    break;
  case CAM_CONNECTING:
    drawCameraIcon(vcx, vcy - 24, TFT_DARKGREY);
    contentArea.setTextColor(TFT_WHITE);
    contentArea.drawCenterString("Connecting to the doorbell", vcx, vcy + 30);
    break;
  case CAM_RECONNECTING:
    drawCameraIcon(vcx, vcy - 24, TFT_DARKGREY);
    contentArea.setTextColor(ui::BAD);
    contentArea.drawCenterString("Stream lost - reconnecting", vcx, vcy + 30);
    break;
  case CAM_OFFLINE:
    drawCameraIcon(vcx, vcy - 24, TFT_DARKGREY);
    contentArea.setTextColor(ui::BAD);
    contentArea.drawCenterString("Doorbell offline", vcx, vcy + 30);
    contentArea.setFont(&fonts::DejaVu12);
    contentArea.setTextColor(TFT_LIGHTGREY);
    contentArea.drawCenterString("Retrying - tap Stop to cancel", vcx, vcy + 58);
    break;
  case CAM_LIVE:
    break; // frames are drawn straight to the panel
  }

  ui::divider(20, 358, 510);
  uint16_t sc = stateColor();
  bool darkPill = (sc != TFT_LIGHTGREY);
  ui::pill(24, 366, 212, 34, sc, stateLabel(), darkPill ? TFT_WHITE : TFT_BLACK);
  if (streamState == CAM_LIVE)
  {
    char stats[32];
    snprintf(stats, sizeof(stats), "%d fps", statFps);
    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawRightString(stats, 522, 372);
  }
  else
  {
    contentArea.setFont(&fonts::DejaVu18);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawRightString("Front Door", 522, 372);
  }

  // ---- Doorbell card (top right) ----
  ui::card(550, 10, 240, 94);
  ui::cardTitle("Doorbell", 565, 20);
  ui::divider(560, 50, 220);
  contentArea.setFont(&fonts::DejaVu18);
  if (doorbellStatus.data_valid)
  {
    uint16_t dc = doorbellOnline ? TFT_BLACK : ui::BAD;
    ui::dot(572, 68, dc);
    contentArea.setTextColor(dc);
    contentArea.drawString(doorbellOnline ? "Online" : "Offline", 588, 59);
    char rssi[32];
    snprintf(rssi, sizeof(rssi), "Wi-Fi %d dBm", doorbellStatus.wifi_rssi);
    ui::textMuted(rssi, 565, 82);
  }
  else
  {
    ui::dot(572, 68, TFT_DARKGREY);
    contentArea.setTextColor(ui::MUTED);
    contentArea.drawString("No data", 588, 59);
  }

  // ---- Audio card (middle right, above the buttons) ----
  ui::card(550, 114, 240, 114);
  ui::cardTitle("Audio", 565, 124);
  ui::divider(560, 156, 220);
  bool audioActive = audioState == CAM_AUDIO_PLAYING && !audioMuted;
  drawSpeakerIcon(585, 192, audioActive ? TFT_BLACK : TFT_DARKGREY, audioMuted);
  const char *audioText;
  uint16_t audioColor;
  audioTextFor(&audioText, &audioColor);
  contentArea.setFont(&fonts::DejaVu18);
  contentArea.setTextColor(audioColor);
  contentArea.drawString(audioText, 635, 172);
  ui::textMuted("via Main Amp", 635, 198);
}

// ----------------------------------------------------------------------------
// Bottom bar (mirrors capacitive pads 3 / 2 / 1 / 0 left to right)
// ----------------------------------------------------------------------------
void drawCameraViewBotBar()
{
  botBar.setTextColor(TFT_WHITE);
  botBar.setTextSize(2);
  botBar.drawCenterString("Back", 120, 5);
  botBar.drawCenterString(cameraSessionWanted() ? "Stop" : "Start", 310, 5);
  botBar.drawCenterString(audioMuted ? "Unmute" : "Mute", 500, 5);
  botBar.drawCenterString("Snaps", 690, 5);
}

// ----------------------------------------------------------------------------
// Touch overlay: drawn into a small sprite and pushed on change only
// ----------------------------------------------------------------------------
static void drawButton(const TouchButton &b, const char *label, uint16_t color, uint16_t pressedColor)
{
  bool down = b.isPressed && !b.isDragging;
  int x = b.x - BTN_SPR_X, y = b.y - BTN_SPR_Y;
  uint16_t c = down ? pressedColor : color;
  btnSprite.fillSmoothRoundRect(x, y, b.width, b.height, 10, c);
  // black text on light buttons, white on dark ones (same rule as ui::ButtonPanel)
  uint16_t r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
  btnSprite.setTextColor((r5 * 2 + g6 * 2 + b5) > 110 ? TFT_BLACK : TFT_WHITE);
  btnSprite.setTextSize(1);
  btnSprite.setFont(&fonts::DejaVu18);
  btnSprite.drawCenterString(label, x + b.width / 2, y + b.height / 2 - 9);
}

void handleCameraViewTouch()
{
  if (!btnSpriteReady)
  {
    btnSprite.setColorDepth(16);
    btnSpriteReady = btnSprite.createSprite(BTN_SPR_W, BTN_SPR_H);
    btnDirty = true;
  }

  bool wasDown[4] = {btnStartStop.isPressed, btnMute.isPressed, btnSnaps.isPressed, btnBack.isPressed};
  bool startStopClicked = updateTouchButton(&btnStartStop, currentTouch.x, currentTouch.y, currentTouch.isPressed);
  bool muteClicked = updateTouchButton(&btnMute, currentTouch.x, currentTouch.y, currentTouch.isPressed);
  bool snapsClicked = updateTouchButton(&btnSnaps, currentTouch.x, currentTouch.y, currentTouch.isPressed);
  bool backClicked = updateTouchButton(&btnBack, currentTouch.x, currentTouch.y, currentTouch.isPressed);
  bool nowDown[4] = {btnStartStop.isPressed, btnMute.isPressed, btnSnaps.isPressed, btnBack.isPressed};

  if (currentTouch.isPressed)
    lastInteraction = millis();

  bool changed = btnDirty;
  for (int i = 0; i < 4; i++)
    if (wasDown[i] != nowDown[i])
      changed = true;

  // Only mark dirty here; the buttons are drawn in cameraViewPostPush AFTER the click was
  // handled, so Start/Stop and Mute always show the new state (they used to show the old one).
  if (changed)
    btnDirty = true;

  if (startStopClicked)
    cameraViewToggleStream();
  if (muteClicked)
    cameraViewToggleMute();
  if (snapsClicked)
    cur_Screen = SCREEN_DOORBELL_SNAPSHOTS;
  if (backClicked)
    cur_Screen = SCREEN_HOME;
}
