#include "call_page.h"
#include "ui_kit.h"
#include "camera_view.h"
#include "screen_definitions.h"
#include "GUI/screen_manager.h"

// ============================================================================
// Incoming doorbell call (see call_page.h). contentArea coords; screen y = content y + 40.
// ============================================================================

static const int PANEL_X = 550, PANEL_Y = 50, PANEL_W = 240, PANEL_H = 400; // screen coords
static ui::ButtonPanel panel(PANEL_X, PANEL_Y, PANEL_W, PANEL_H);
static int bAnswer = -1, bDecline = -1;
static bool panelInit = false;

static unsigned long ringAt = 0;
static int returnScreen = SCREEN_HOME;
static long shownSeconds = -1;

static void initPanel()
{
  if (panelInit)
    return;
  bAnswer = panel.add(PANEL_X, PANEL_Y + 10, PANEL_W, 180, "Answer", ui::BTN_GO, ui::BTN_GO_DOWN);
  bDecline = panel.add(PANEL_X, PANEL_Y + 205, PANEL_W, 150, "Decline", ui::BTN_STOP, ui::BTN_STOP_DOWN);
  panelInit = true;
}

void callPageRing()
{
  ringAt = millis(); // a second ring restarts the 30 s
  if (cur_Screen == SCREEN_CAMERA_VIEW || cur_Screen == SCREEN_INCOMING_CALL)
    return; // already looking at the door / already asking
  returnScreen = cur_Screen;
  skipPageTransition = true;
  cur_Screen = SCREEN_INCOMING_CALL;
}

void callPageAnswer()
{
  ringAt = 0;
  cameraViewOpenFromRing(); // live view of the doorbell's call (it is not restarted by the Hub)
}

void callPageDecline()
{
  ringAt = 0;
  skipPageTransition = true;
  cur_Screen = (returnScreen >= 0 && returnScreen < SCREEN_COUNT && returnScreen != SCREEN_INCOMING_CALL)
                   ? returnScreen
                   : SCREEN_HOME;
}

void callPageOnEnter()
{
  initPanel();
  panel.invalidate();
  shownSeconds = -1;
  if (!ringAt)
    ringAt = millis();
}

// simple bell drawn with primitives (black on white)
static void drawBell(int cx, int cy)
{
  contentArea.fillSmoothCircle(cx, cy - 6, 46, TFT_BLACK);
  contentArea.fillRect(cx - 46, cy - 6, 93, 40, TFT_BLACK);
  contentArea.fillSmoothRoundRect(cx - 62, cy + 30, 125, 14, 7, TFT_BLACK);
  contentArea.fillSmoothCircle(cx, cy + 54, 12, TFT_BLACK);
  contentArea.fillSmoothRoundRect(cx - 7, cy - 66, 14, 16, 4, TFT_BLACK);
}

void drawCallPage()
{
  initPanel();
  contentArea.fillScreen(ui::BG);
  ui::card(10, 10, 530, 400);
  ui::cardTitle("Front Door", 25, 22);
  ui::pill(390, 20, 135, 30, ui::BAD, "CALLING", TFT_WHITE);
  ui::divider(20, 60, 510);

  drawBell(275, 170);

  contentArea.setFont(&fonts::DejaVu24);
  contentArea.setTextColor(ui::TEXT);
  contentArea.drawCenterString("Someone at the front door", 275, 262);
  contentArea.setFont(&fonts::DejaVu12);
  contentArea.setTextColor(ui::MUTED);
  contentArea.drawCenterString("Answer to see and hear them. No answer = no camera.", 275, 300);
  ui::divider(20, 330, 510);
  // the countdown (y 344..) is drawn straight on the panel every second, see callPagePostPush
}

void handleCallTouch()
{
  initPanel();
  int c = panel.update(currentTouch.x, currentTouch.y, currentTouch.isPressed);
  if (c == bAnswer)
    callPageAnswer();
  else if (c == bDecline)
    callPageDecline();
}

void callPagePostPush(bool contentPushed)
{
  initPanel();
  panel.push(contentPushed);

  unsigned long elapsed = ringAt ? millis() - ringAt : CALL_RING_TIMEOUT_MS;
  if (elapsed >= CALL_RING_TIMEOUT_MS)
  {
    // nobody answered: back to where we were; the camera was never opened
    Serial.println("[Call] no answer in 30 s - dismissed");
    callPageDecline();
    return;
  }
  long left = (long)((CALL_RING_TIMEOUT_MS - elapsed + 999) / 1000);
  if (left != shownSeconds || contentPushed)
  {
    shownSeconds = left;
    char t[48];
    snprintf(t, sizeof(t), "Answer within %ld s", left);
    lcd.fillRect(30, 40 + 342, 490, 50, TFT_WHITE);
    lcd.setFont(&fonts::DejaVu24);
    lcd.setTextColor(left <= 10 ? ui::BAD : ui::TEXT, TFT_WHITE);
    lcd.drawCenterString(t, 275, 40 + 352);
  }
}

void callPagePushContent()
{
  ui::pushContentExcept(PANEL_X, PANEL_Y, PANEL_W, PANEL_H);
}
