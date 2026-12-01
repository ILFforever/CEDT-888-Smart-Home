#include "screen_manager.h"
#include "screen_definitions.h"
#include "Touch/touch_handler.h"
#include "hub_network.h"
#include "uart_slaves.h"
#include "camera_view.h"
#include "pages.h"
#include "home_page.h"
#include "call_page.h"
#include "hub_data.h"
#include <WiFi.h>
#include <Touch.h>

#define RING_NOTIFICATION_DURATION 3000 // Show notification for 3 seconds
void drawTemperatureIcon(int cx, int cy);
void drawHumidityIcon(int cx, int cy);
void drawLightIcon(int cx, int cy);
void drawGasIcon(int cx, int cy);
void drawRoomIcon(int cx, int cy);
void drawGearIcon(int cx, int cy);
void drawNotifyCard(int x, int y, int w, int h, uint32_t iconColor, const char *title, const char *detail, const char *timeStr);

// Helper function to format timestamp for display
void formatTimestamp(const char *isoTimestamp, char *output, size_t maxLen)
{
  // Parse ISO timestamp (e.g., "2025-11-25T06:24:35.386Z")
  // For simplicity, just extract time HH:MM:SS
  if (strlen(isoTimestamp) >= 19)
  {
    // Extract time portion (position 11-18 for HH:MM:SS)
    snprintf(output, maxLen, "%.8s", isoTimestamp + 11);
  }
  else
  {
    strncpy(output, "N/A", maxLen - 1);
    output[maxLen - 1] = '\0';
  }
}

// Helper function to draw loading indicator
void drawLoadingIndicator(LGFX_Sprite *sprite, int cx, int cy)
{
  // Draw animated dots
  static int dotCount = 0;
  static unsigned long lastDotUpdate = 0;

  if (millis() - lastDotUpdate > 500)
  {
    dotCount = (dotCount + 1) % 4;
    lastDotUpdate = millis();
  }

  sprite->setFont(&fonts::Font0);
  sprite->setTextColor(TFT_DARKGRAY);

  char loadingText[20] = "Loading";
  for (int i = 0; i < dotCount; i++)
  {
    strcat(loadingText, ".");
  }

  sprite->drawCenterString(loadingText, cx, cy);
}

void updateTopBar()
{
  static uint32_t secondCounter = 0;

  // Clear top bar
  topBar.fillScreen(TFT_WHITE);
  topBar.setTextColor(TFT_BLACK, TFT_WHITE);
  topBar.setTextSize(2);

  // Display time and date on top left
  struct tm timeinfo;
  if (getLocalTime(&timeinfo))
  {
    char timeStr[20];
    char dateStr[20];
    strftime(timeStr, sizeof(timeStr), "%H:%M:%S", &timeinfo);
    strftime(dateStr, sizeof(dateStr), "%d/%m/%Y", &timeinfo);

    topBar.setTextSize(2);
    topBar.drawString(timeStr, 10, 5);
    topBar.setTextSize(1);
    topBar.drawString(dateStr, 10, 25);
    topBar.setTextSize(2); // Reset to default size
  }

  // Display doorbell status - show brief status in top bar
  if (doorbellStatus.data_valid)
  {
    if (doorbellOnline)
    {
      topBar.fillCircle(770, 20, 10, TFT_GREEN); // Green = Online (was LIGHTGRAY)
    }
    else
    {
      topBar.fillCircle(770, 20, 10, TFT_YELLOW); // Yellow = Offline
    }
  }
  else
  {
    topBar.fillCircle(770, 20, 10, TFT_DARKGREY); // Dark Gray = No data/Unknown
  }

  // WiFi indicator: Calculate strength based on RSSI
  int wifiStrength = 0;
  if (WiFi.status() == WL_CONNECTED)
  {
    int32_t rssi = WiFi.RSSI();
    // RSSI to bars conversion:
    // > -50 dBm = Excellent (3 bars)
    // -50 to -60 dBm = Good (3 bars)
    // -60 to -70 dBm = Fair (2 bars)
    // -70 to -80 dBm = Weak (1 bar)
    // < -80 dBm = Very weak (0 bars)
    if (rssi > -60)
    {
      wifiStrength = 3;
    }
    else if (rssi > -70)
    {
      wifiStrength = 2;
    }
    else if (rssi > -80)
    {
      wifiStrength = 1;
    }
    else
    {
      wifiStrength = 0;
    }
  }
  drawWifiSymbol(740, 25, wifiStrength);
  topBar.drawCenterString(getScreenName(cur_Screen), 400, 10);

  // Mark that top bar needs update
  topBarNeedsUpdate = true;
}

// Remember to -40 from height to account for top bar
void updateContent()
{
  // Camera View: the video is drawn straight to the panel, so a full contentArea push
  // (blanks the video, ~88 ms) happens only on state transitions, never while LIVE.
  pagesTick();
  bool screenChanged = (Last_Screen != cur_Screen);
  bool onCamera = (cur_Screen == SCREEN_CAMERA_VIEW && Last_Screen == SCREEN_CAMERA_VIEW);
  if (onCamera)
    cameraViewSync();
  bool camStable = onCamera && !cameraViewNeedsFullRedraw();
  if (camStable)
  {
    contentNeedsUpdate = false;
    forcePageUpdate = false;
  }
  bool contentPushed = false;

  if (!camStable && ((Last_Screen != cur_Screen) || contentNeedsUpdate || forcePageUpdate))
  {
    if (Last_Screen != cur_Screen)
    {
      resetAlertsLoadedFlag();
    }
    updateBotBar();

    // Play page transition animation on screen change (not on content updates)
    if (Last_Screen != cur_Screen && !skipPageTransition)
    {
      playPageTransition(getScreenName(cur_Screen));
    }
    if (Last_Screen != cur_Screen)
      botBarNeedsUpdate = true; // new page: always put the bar back, even if its labels are unchanged

    if (Last_Screen != cur_Screen)
    {
      if (Last_Screen == SCREEN_CAMERA_VIEW)
        cameraViewOnLeave();
      if (cur_Screen == SCREEN_CAMERA_VIEW)
        cameraViewOnEnter();
      if (cur_Screen == SCREEN_HOME)
        homeOnEnter();
      if (cur_Screen == SCREEN_INCOMING_CALL)
        callPageOnEnter();
      pagesOnEnter(cur_Screen);
    }

    Last_Screen = cur_Screen;
    contentNeedsUpdate = true;
    forcePageUpdate = false;
    skipPageTransition = false; // Reset flag after use

    if (cur_Screen == SCREEN_HOME) // Landing page (home_page.cpp)
    {
      drawHomeContent();
    }
    else if (cur_Screen == SCREEN_ROOMS)
    {
      drawRoomsPage();
    }
    else if (cur_Screen == SCREEN_ROOM_DETAIL)
    {
      drawRoomDetailPage();
    }
    else if (cur_Screen == SCREEN_ALERTS)
    {
      drawAlertsPage();
    }
    else if (cur_Screen == SCREEN_SYSTEM)
    {
      drawSystemPage();
    }
    else if (cur_Screen == SCREEN_CAMERA_VIEW)
    {
      drawCameraViewContent();
    }
    else if (cur_Screen == SCREEN_DOORBELL_SNAPSHOTS)
    {
      drawSnapshotPage();
    }
    else if (cur_Screen == SCREEN_INCOMING_CALL)
    {
      drawCallPage();
    }
  }

  static bool prevDoorbellRinging = false;
  bool currentDoorbellRinging = doorbellJustRang && (millis() - doorbellRingTime < RING_NOTIFICATION_DURATION) &&
                                cur_Screen != SCREEN_CAMERA_VIEW && cur_Screen != SCREEN_INCOMING_CALL; // those are the ring notification

  // Handle doorbell ring notification (time-sensitive, update immediately)
  if (currentDoorbellRinging != prevDoorbellRinging)
  {
    if (currentDoorbellRinging)
    {
      // Draw large notification
      contentArea.setFont(&fonts::Font0);
      contentArea.fillRect(100, 200, 600, 100, TFT_RED);
      contentArea.setTextColor(TFT_WHITE, TFT_RED);
      contentArea.setTextSize(5);
      contentArea.drawString("DOORBELL RINGING!", 150, 220);

      contentArea.setTextSize(3);
      contentArea.setTextColor(TFT_YELLOW, TFT_RED);
      contentArea.drawString("Someone is at the door", 200, 270);
    }
    else
    {
      // Clear notification area
      contentArea.clear();
      doorbellJustRang = false; // Reset flag
    }
    prevDoorbellRinging = currentDoorbellRinging;
    forcePageUpdate = true;
    botBarNeedsUpdate = true;
  }

  // Finally draw touch inputs on top for that screen
  handleTouchInput();

  // Push top bar if updated (small: 800x40 = 64KB, ~8ms transfer)
  if (topBarNeedsUpdate)
  {
    topBar.pushSprite(0, 0);
    topBarNeedsUpdate = false;
  }

  // Push content if updated (larger: 800x440 = 704KB, ~88ms transfer)
  if (contentNeedsUpdate)
  {
    if (!screenChanged && cur_Screen == SCREEN_HOME)
    {
      // Data refresh on Home: push only the parts that hold data, never the button column,
      // so the buttons do not blink (painted over, then re-pushed) on every update.
      homePushContent();
    }
    else if (!screenChanged && cur_Screen == SCREEN_INCOMING_CALL)
    {
      callPagePushContent();
    }
    else if (!screenChanged && pagesPushContent(cur_Screen))
    {
      // same idea for the other pages that have buttons
    }
    else
    {
      // The content sprite is 440 px high (y 40..480) but the bottom bar owns y 460..480:
      // clip so a content push never paints over (and blinks) the bottom bar.
      lcd.setClipRect(0, 40, 800, 420);
      contentArea.pushSprite(0, 40);
      lcd.clearClipRect();
      contentPushed = true;
    }
    contentNeedsUpdate = false;
  }

  // Push top bar if updated (small: 800x40 = 64KB, ~8ms transfer)
  if (botBarNeedsUpdate)
  {
    botBar.pushSprite(0, 460);
    botBarNeedsUpdate = false;
  }
  if (touchAreaNeedsUpdate)
  {
    touchArea.pushSprite(0, 0, TFT_GREEN); // x, y, transparentColor (green)
    touchAreaNeedsUpdate = false;
  }

  if (cur_Screen == SCREEN_CAMERA_VIEW && Last_Screen == SCREEN_CAMERA_VIEW)
    cameraViewPostPush(contentPushed);
  else if (cur_Screen == SCREEN_HOME && Last_Screen == SCREEN_HOME)
    homePostPush(contentPushed);
  else if (cur_Screen == SCREEN_INCOMING_CALL && Last_Screen == SCREEN_INCOMING_CALL)
    callPagePostPush(contentPushed);
  else if (Last_Screen == cur_Screen)
    pagesPostPush(cur_Screen, contentPushed);
}

// FNV-1a of the bottom bar sprite, to skip pushes that would not change anything
static uint32_t botBarHash()
{
  const uint8_t *p = (const uint8_t *)botBar.getBuffer();
  size_t n = (size_t)botBar.width() * botBar.height() * botBar.getColorDepth() / 8;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++)
    h = (h ^ p[i]) * 16777619u;
  return h;
}

void updateBotBar()
{
  botBar.clear();

  if (cur_Screen == SCREEN_HOME || cur_Screen == SCREEN_ROOMS || cur_Screen == SCREEN_ROOM_DETAIL ||
      cur_Screen == SCREEN_ALERTS || cur_Screen == SCREEN_SYSTEM)
  {
    drawNavBotBar(); // Home | Rooms | Alerts | System  (pads 3 / 2 / 1 / 0)
  }
  else if (cur_Screen == SCREEN_CAMERA_VIEW)
  {
    drawCameraViewBotBar();
  }
  else if (cur_Screen == SCREEN_INCOMING_CALL)
  {
    botBar.setTextColor(TFT_WHITE);
    botBar.setTextSize(2);
    botBar.drawCenterString("Decline", 120, 5);
    botBar.drawCenterString("Answer", 310, 5);
  }
  else if (cur_Screen == SCREEN_DOORBELL_SNAPSHOTS)
  {
    botBar.setTextColor(TFT_WHITE);
    botBar.setTextSize(2);
    botBar.drawCenterString("Back", 120, 5);
    botBar.drawCenterString("-", 310, 5);
    botBar.drawCenterString("-", 500, 5);
    botBar.drawCenterString("-", 690, 5);
  }

  static uint32_t lastHash = 0;
  uint32_t h = botBarHash();
  if (h != lastHash)
  {
    lastHash = h;
    botBarNeedsUpdate = true;
  }
}

// update touch lowlevel
void updateTouchllv()
{
  // Only read if interrupt fired
  if (!touchDataReady)
    return;
  touchDataReady = false;

  GSLX680_read_data();

  // Update currentTouch struct
  if (ts_event.fingers > 0)
  {
    currentTouch.x = ts_event.x1 & 0x0FFF;
    currentTouch.y = ts_event.y1 & 0x0FFF;
    currentTouch.isPressed = true;
    currentTouch.timestamp = millis();
  }
  else
  {
    currentTouch.isPressed = false;
  }

  // (touch dots removed: they were drawn straight on the panel over the UI)
  if (ts_event.fingers >= 1)
    Serial.printf("[Touch] X: %d, Y: %d\n", ts_event.x1 & 0x0FFF, ts_event.y1 & 0x0FFF);
}

// Draw WiFi symbol with signal strength indicator
void drawWifiSymbol(int x, int y, int strength)
{
  // strength: 0=very weak/off, 1=weak, 2=medium, 3=strong
  uint16_t color = (strength > 0) ? TFT_GREEN : TFT_RED;

  // Draw dot at center
  topBar.fillCircle(x, y, 2, color);

  // Draw arcs based on strength using drawArc(x, y, r0, r1, angle0, angle1, color)
  if (strength >= 1)
  {
    topBar.drawArc(x, y, 5, 6, 225, 315, color); // Smallest arc
  }
  if (strength >= 2)
  {
    topBar.drawArc(x, y, 9, 10, 225, 315, color); // Middle arc
  }
  if (strength >= 3)
  {
    topBar.drawArc(x, y, 13, 14, 225, 315, color); // Largest arc
  }
}

// Draw a progress bar (0-100%)
// Parameters:
//   sprite: pointer to sprite to draw on (e.g., &contentArea or &topBar)
//   x, y: top-left position
//   width, height: size of the bar
//   value: current value (0-100)
//   fillColor: color of the filled portion
//   bgColor: color of the empty portion
//   borderColor: color of the border
//   borderThickness: thickness of the border in pixels (default: 2)
void drawProgressBar(LGFX_Sprite *sprite, int x, int y, int width, int height, int value, uint16_t fillColor, uint16_t bgColor, uint16_t borderColor, int borderThickness)
{
  // Clamp value to 0-100
  if (value < 0)
    value = 0;
  if (value > 100)
    value = 100;

  // Clamp border thickness to reasonable values
  if (borderThickness < 0)
    borderThickness = 0;
  int maxThickness = min(width, height) / 2;
  if (borderThickness > maxThickness)
    borderThickness = maxThickness;

  // Draw border (multiple rectangles for thickness)
  for (int i = 0; i < borderThickness; i++)
  {
    sprite->drawRect(x + i, y + i, width - (i * 2), height - (i * 2), borderColor);
  }

  // Calculate inner dimensions (subtract border thickness on both sides)
  int innerX = x + borderThickness;
  int innerY = y + borderThickness;
  int innerWidth = width - (borderThickness * 2);
  int innerHeight = height - (borderThickness * 2);

  // Calculate fill width
  int fillWidth = (innerWidth * value) / 100;

  // Draw background (empty portion)
  sprite->fillRect(innerX, innerY, innerWidth, innerHeight, bgColor);

  // Draw filled portion
  if (fillWidth > 0)
  {
    sprite->fillRect(innerX, innerY, fillWidth, innerHeight, fillColor);
  }
}

// Get color based on progress (0-100): Red -> Orange -> Yellow -> Green
uint16_t getProgressColor(int progress)
{
  // Hardcoded color steps
  if (progress == 0)
    return TFT_RED; // Red
  if (progress == 10)
    return TFT_RED; // Red
  if (progress == 25)
    return TFT_ORANGE; // Orange
  if (progress == 40)
    return TFT_ORANGE; // Orange
  if (progress == 50)
    return TFT_YELLOW; // Yellow
  if (progress == 60)
    return TFT_YELLOW; // Yellow
  if (progress == 70)
    return TFT_GREENYELLOW; // Yellow-Green
  if (progress == 80)
    return TFT_GREENYELLOW; // Yellow-Green
  if (progress == 90)
    return TFT_GREEN; // Green
  if (progress == 100)
    return TFT_GREEN; // Green

  // Default to green for any other value
  return TFT_GREEN;
}

void drawTemperatureIcon(int cx, int cy)
{
  contentArea.fillSmoothCircle(cx, cy + 20, 20, TFT_RED);
  contentArea.fillRect(cx - 8, cy - 30, 16, 50, TFT_RED);
  contentArea.drawCircle(cx, cy + 20, 20, TFT_BLACK);
  contentArea.drawRect(cx - 8, cy - 30, 16, 50, TFT_BLACK);
}
void drawHumidityIcon(int cx, int cy)
{
  // drop
  contentArea.fillSmoothCircle(cx, cy, 20, TFT_CYAN);
  contentArea.fillTriangle(cx, cy - 28, cx - 18, cy, cx + 18, cy, TFT_CYAN);

  // outline
  contentArea.drawTriangle(cx, cy - 28, cx - 18, cy, cx + 18, cy, TFT_BLACK);
  contentArea.drawCircle(cx, cy, 20, TFT_BLACK);

  // humidity lines
  contentArea.drawWideLine(cx - 12, cy + 22, cx + 12, cy + 22, 3, TFT_BLUE);
  contentArea.drawWideLine(cx - 8, cy + 32, cx + 8, cy + 32, 3, TFT_BLUE);
}
void drawLightIcon(int cx, int cy)
{
  contentArea.fillSmoothCircle(cx, cy - 10, 22, TFT_YELLOW);
  contentArea.fillRect(cx - 12, cy + 10, 24, 20, TFT_YELLOW);

  contentArea.drawCircle(cx, cy - 10, 22, TFT_BLACK);
  contentArea.drawRect(cx - 12, cy + 10, 24, 20, TFT_BLACK);
}
void drawGasIcon(int cx, int cy)
{
  contentArea.fillSmoothCircle(cx, cy, 20, TFT_CYAN);
  contentArea.drawCircle(cx, cy, 20, TFT_BLACK);

  contentArea.fillSmoothCircle(cx - 15, cy + 22, 12, TFT_CYAN);
  contentArea.fillSmoothCircle(cx + 15, cy + 22, 12, TFT_CYAN);

  contentArea.drawCircle(cx - 15, cy + 22, 12, TFT_BLACK);
  contentArea.drawCircle(cx + 15, cy + 22, 12, TFT_BLACK);
}
void drawRoomIcon(int cx, int cy)
{
  contentArea.drawTriangle(cx - 30, cy, cx, cy - 30, cx + 30, cy, TFT_BLACK);
  contentArea.drawRect(cx - 22, cy, 44, 40, TFT_BLACK);
}
void drawGearIcon(int cx, int cy)
{
  contentArea.fillSmoothCircle(cx, cy, 14, TFT_DARKGREY);

  for (int i = 0; i < 8; i++)
  {
    float a = i * 45 * 0.01745;
    int x = cx + cos(a) * 22;
    int y = cy + sin(a) * 22;
    contentArea.fillRect(x - 4, y - 4, 8, 8, TFT_DARKGREY);
  }
}

void drawNotifyCard(int x, int y, int w, int h, uint32_t iconColor,
                    const char *title, const char *detail, const char *timeStr)
{
  // Card background
  contentArea.fillSmoothRoundRect(x, y, w, h, 20, TFT_WHITE);

  // Icon Circle
  contentArea.fillSmoothCircle(x + 45, y + h / 2 - 5, 25, iconColor);
  contentArea.drawCircle(x + 45, y + h / 2 - 5, 25, TFT_BLACK);

  // Title
  contentArea.setTextColor(TFT_BLACK);
  contentArea.setFont(&fonts::DejaVu12);
  contentArea.setTextSize(2);
  contentArea.drawString(title, x + 90, y + 18);

  // Detail small text
  contentArea.setTextColor(TFT_DARKGREY);
  contentArea.setTextSize(1);
  contentArea.drawString(detail, x + 90, y + 55);

  // Time (right side)
  contentArea.setTextColor(TFT_DARKGREY);
  contentArea.setTextSize(1);
  contentArea.drawRightString(timeStr, x + w - 20, y + 55);
}

// ============================================================================
// Page Transition Animation
// Shows page name in center of screen with fade effect
// ============================================================================
void playPageTransition(const char *pageName)
{
  // Clear content area
  contentArea.fillScreen(TFT_BLACK);

  // Set up text properties
  contentArea.setTextSize(1);
  contentArea.setFont(&fonts::FreeSansBold18pt7b);

  // Calculate center position
  int centerX = contentArea.width() / 2;
  int centerY = contentArea.height() / 2 - 20;

  // Draw border around text area (larger box)
  int borderWidth = 400;
  int borderHeight = 100;
  int borderX = centerX - borderWidth / 2;
  int borderY = centerY - borderHeight / 2;

  contentArea.drawRect(borderX, borderY, borderWidth, borderHeight, TFT_WHITE);
  contentArea.drawRect(borderX + 1, borderY + 1, borderWidth - 2, borderHeight - 2, TFT_WHITE);
  contentArea.drawRect(borderX + 2, borderY + 2, borderWidth - 4, borderHeight - 4, TFT_WHITE);

  // Draw page name in center
  contentArea.setTextColor(TFT_WHITE);
  contentArea.drawCenterString(pageName, centerX, centerY - 10);

  lcd.setClipRect(0, 40, 800, 420); // keep the bottom bar (y 460..480) on screen
  contentArea.pushSprite(0, 40);
  delay(400);

  // Final clear
  contentArea.fillScreen(TFT_BLACK);
  contentArea.pushSprite(0, 40);
  lcd.clearClipRect();
}

// Function to lighten a 16-bit color (RGB565)
uint16_t lightenColor(uint16_t color, int amount)
{
  // Extract RGB components (5-bit Red, 6-bit Green, 5-bit Blue)
  int r = (color >> 11) & 0x1F; // 5 bits
  int g = (color >> 5) & 0x3F;  // 6 bits
  int b = color & 0x1F;         // 5 bits

  // Lighten each component, clamping at max value
  r = min(0x1F, r + amount);
  g = min(0x3F, g + amount);
  b = min(0x1F, b + amount);

  // Recombine into uint16_t
  return (r << 11) | (g << 5) | b;
}