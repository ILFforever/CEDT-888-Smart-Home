#include "debug_stats.h"

#include <TFT_eSPI.h>

#include "lcd_helper.h"
#include "uart_commands.h"

extern TFT_eSPI tft;

// Strip geometry: three font-1 lines (8px glyphs, 10px pitch) at the bottom of
// the video band, so it sits under the clock screen's last line (~y=216) and
// covers only the bottom 30px of the camera image.
#define DBG_LINE_H 10
#define DBG_STRIP_H (3 * DBG_LINE_H)
#define DBG_STRIP_Y (VIDEO_Y + VIDEO_H - DBG_STRIP_H)

// The panel shows red and blue swapped (see SM_RB in settings_menu.cpp), so
// colours are pre-swapped to come out as named.
#define DBG_RB(c) ((uint16_t)((((uint16_t)(c) & 0x001F) << 11) | \
                              ((uint16_t)(c) & 0x07E0) |         \
                              (((uint16_t)(c) >> 11) & 0x001F)))

// FPS readings older than this are shown as zero
#define DBG_FPS_STALE_MS 2000

enum Outcome : int8_t
{
  OUT_CORRECT_ACCEPT,
  OUT_CORRECT_REJECT,
  OUT_FALSE_REJECT,
  OUT_WRONG_PERSON,
  OUT_FALSE_ACCEPT,
  OUT_TIMEOUT,
  OUT_UNLABELED
};

static bool debugMode = false;
static DebugStats stats = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0.0f, -1};

// Display FPS: frames counted over one-second windows
static uint32_t lcdWindowStart = 0;
static uint16_t lcdWindowFrames = 0;
static float lcdFps = 0.0f;
static unsigned long lcdLastFrame = 0;

// Camera FPS from the last perf event
static float camSendFps = 0.0f;
static float camDetectFps = 0.0f;
static uint32_t camEncodeMs = 0;
static unsigned long camPerfTime = 0;

// Ground-truth label and the face list it cycles through
static int expectedId = DBG_EXPECT_UNSET;
static uint8_t faceCount = 0;
static int faceIds[DBG_MAX_FACES];
static char faceNames[DBG_MAX_FACES][DBG_NAME_LEN];
static bool faceListRequested = false;
static char labelBuf[DBG_NAME_LEN + 8];

// ---------------------------------------------------------------------------
// Mode
// ---------------------------------------------------------------------------

bool isDebugMode()
{
  return debugMode;
}

void setDebugMode(bool on)
{
  debugMode = on;
  Serial.printf("[DEBUG] Debug mode %s\n", on ? "ON" : "OFF");
}

// ---------------------------------------------------------------------------
// FPS
// ---------------------------------------------------------------------------

void debugNoteFrameDisplayed()
{
  const unsigned long now = millis();
  lcdLastFrame = now;
  lcdWindowFrames++;

  const unsigned long elapsed = now - lcdWindowStart;
  if (elapsed >= 1000)
  {
    // A window that spans a long gap (camera was off) would read low, so
    // throw it away and start fresh instead.
    lcdFps = (elapsed < DBG_FPS_STALE_MS) ? lcdWindowFrames * 1000.0f / elapsed : 0.0f;
    lcdWindowFrames = 0;
    lcdWindowStart = now;
  }
}

float getDisplayFps()
{
  return (millis() - lcdLastFrame > DBG_FPS_STALE_MS) ? 0.0f : lcdFps;
}

void debugSetCameraPerf(bool running, float sendFps, float detectFps, uint32_t encodeMs)
{
  camSendFps = running ? sendFps : 0.0f;
  camDetectFps = running ? detectFps : 0.0f;
  camEncodeMs = running ? encodeMs : 0;
  camPerfTime = millis();

  // One line per poll (~1 Hz, debug mode only) so tools/debug_report.py can
  // average frame rates over a test run.
  if (debugMode)
  {
    Serial.printf("[DEBUG] Perf: lcd=%.1f cam=%.1f det=%.1f enc=%lums\n",
                  getDisplayFps(), camSendFps, camDetectFps, (unsigned long)camEncodeMs);
  }
}

// The camera is only polled once a second, so allow two missed replies
static bool camPerfFresh()
{
  return camPerfTime != 0 && millis() - camPerfTime <= 2 * DBG_FPS_STALE_MS;
}

float getCameraSendFps()
{
  return camPerfFresh() ? camSendFps : 0.0f;
}

float getCameraDetectFps()
{
  return camPerfFresh() ? camDetectFps : 0.0f;
}

uint32_t getCameraEncodeMs()
{
  return camPerfFresh() ? camEncodeMs : 0;
}

void debugPerfPollTask()
{
  // Only worth asking while the camera is actually producing frames
  if (debugMode && slave_status >= 1)
    sendUARTCommand("get_perf");
}

// ---------------------------------------------------------------------------
// Label
// ---------------------------------------------------------------------------

int getDebugExpectedId()
{
  return expectedId;
}

static int faceIndexForId(int id)
{
  for (uint8_t i = 0; i < faceCount; i++)
  {
    if (faceIds[i] == id)
      return i;
  }
  return -1;
}

const char *getDebugExpectedLabel()
{
  if (expectedId == DBG_EXPECT_UNSET)
    return "Not set";
  if (expectedId == DBG_EXPECT_STRANGER)
    return "Stranger";

  const int i = faceIndexForId(expectedId);
  if (i >= 0 && faceNames[i][0] != '\0')
    snprintf(labelBuf, sizeof(labelBuf), "%s", faceNames[i]);
  else
    snprintf(labelBuf, sizeof(labelBuf), "ID %d", expectedId);
  return labelBuf;
}

void debugCycleExpected()
{
  if (expectedId == DBG_EXPECT_UNSET)
  {
    expectedId = DBG_EXPECT_STRANGER;
  }
  else if (expectedId == DBG_EXPECT_STRANGER)
  {
    expectedId = (faceCount > 0) ? faceIds[0] : DBG_EXPECT_UNSET;
  }
  else
  {
    const int i = faceIndexForId(expectedId);
    expectedId = (i >= 0 && i + 1 < faceCount) ? faceIds[i + 1] : DBG_EXPECT_UNSET;
  }
  Serial.printf("[DEBUG] Expect: %s\n", getDebugExpectedLabel());
}

uint8_t debugFaceCount()
{
  return faceCount;
}

void debugRequestFaceList()
{
  faceListRequested = true;
  sendUARTCommand("list_faces");
}

bool debugTakeFaceListRequest()
{
  const bool requested = faceListRequested;
  faceListRequested = false;
  return requested;
}

void debugSetFaceList(JsonArray faces)
{
  faceCount = 0;
  for (JsonObject face : faces)
  {
    if (faceCount >= DBG_MAX_FACES)
      break;
    faceIds[faceCount] = face["id"] | -1;
    snprintf(faceNames[faceCount], DBG_NAME_LEN, "%s", (const char *)(face["name"] | ""));
    faceCount++;
  }

  // A label for a face that has since been deleted would never match
  if (expectedId >= 0 && faceIndexForId(expectedId) < 0)
    expectedId = DBG_EXPECT_UNSET;

  Serial.printf("[DEBUG] Face list cached: %u faces\n", faceCount);
  // Logged so tools/debug_report.py can turn got_id into a name
  for (uint8_t i = 0; i < faceCount; i++)
    Serial.printf("[DEBUG] Face: id=%d name=%s\n", faceIds[i], faceNames[i]);
}

// ---------------------------------------------------------------------------
// Recording
// ---------------------------------------------------------------------------

static void countOutcome(int8_t outcome)
{
  switch (outcome)
  {
  case OUT_CORRECT_ACCEPT:
    stats.correctAccept++;
    break;
  case OUT_CORRECT_REJECT:
    stats.correctReject++;
    break;
  case OUT_FALSE_REJECT:
    stats.falseReject++;
    break;
  case OUT_WRONG_PERSON:
    stats.wrongPerson++;
    break;
  case OUT_FALSE_ACCEPT:
    stats.falseAccept++;
    break;
  case OUT_TIMEOUT:
    stats.timeouts++;
    break;
  default:
    stats.unlabeled++;
    break;
  }
  stats.lastOutcome = outcome;
}

void debugRecordResult(int id, float confidence, unsigned long latencyMs)
{
  if (!debugMode)
    return;

  const bool matched = (id >= 0);
  int8_t outcome;

  if (expectedId == DBG_EXPECT_UNSET)
    outcome = OUT_UNLABELED;
  else if (expectedId == DBG_EXPECT_STRANGER)
    outcome = matched ? OUT_FALSE_ACCEPT : OUT_CORRECT_REJECT;
  else if (!matched)
    outcome = OUT_FALSE_REJECT;
  else
    outcome = (id == expectedId) ? OUT_CORRECT_ACCEPT : OUT_WRONG_PERSON;

  countOutcome(outcome);
  stats.lastConfidence = confidence;
  if (latencyMs > 0)
  {
    stats.latencySumMs += latencyMs;
    stats.latencyCount++;
  }

  Serial.printf("[DEBUG] Attempt: expect=%s got_id=%d conf=%.2f latency=%lums -> %s | acc %u/%u\n",
                getDebugExpectedLabel(), id, confidence, latencyMs,
                debugOutcomeName(outcome), debugCorrect(), debugLabeledAttempts());
}

void debugRecordTimeout()
{
  if (!debugMode)
    return;

  countOutcome(expectedId == DBG_EXPECT_UNSET ? OUT_UNLABELED : OUT_TIMEOUT);
  Serial.printf("[DEBUG] Attempt: expect=%s -> timeout | acc %u/%u\n",
                getDebugExpectedLabel(), debugCorrect(), debugLabeledAttempts());
}

void debugResetStats()
{
  stats = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0.0f, -1};
  Serial.println("[DEBUG] Stats reset");
}

const DebugStats &getDebugStats()
{
  return stats;
}

uint16_t debugCorrect()
{
  return stats.correctAccept + stats.correctReject;
}

uint16_t debugLabeledAttempts()
{
  return debugCorrect() + stats.falseReject + stats.wrongPerson + stats.falseAccept + stats.timeouts;
}

const char *debugOutcomeName(int8_t outcome)
{
  switch (outcome)
  {
  case OUT_CORRECT_ACCEPT:
    return "correct accept";
  case OUT_CORRECT_REJECT:
    return "correct reject";
  case OUT_FALSE_REJECT:
    return "false reject";
  case OUT_WRONG_PERSON:
    return "wrong person";
  case OUT_FALSE_ACCEPT:
    return "false accept";
  case OUT_TIMEOUT:
    return "timeout";
  case OUT_UNLABELED:
    return "unlabeled";
  default:
    return "-";
  }
}

// ---------------------------------------------------------------------------
// Strip
// ---------------------------------------------------------------------------

void drawDebugStrip()
{
  if (!debugMode)
    return;

  char line[48];

  tft.fillRect(VIDEO_X, DBG_STRIP_Y, VIDEO_W, DBG_STRIP_H, TFT_BLACK);
  tft.setTextFont(1);
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(0);

  // Line 1: frame rates
  snprintf(line, sizeof(line), "FPS lcd %.1f cam %.1f det %.1f",
           getDisplayFps(), getCameraSendFps(), getCameraDetectFps());
  tft.setTextColor(DBG_RB(TFT_YELLOW), TFT_BLACK);
  tft.drawString(line, VIDEO_X + 4, DBG_STRIP_Y + 1);

  // Line 2: label and the last attempt (outcome + similarity)
  const uint16_t attempts = debugLabeledAttempts();
  if (stats.lastOutcome >= 0)
  {
    snprintf(line, sizeof(line), "Exp %.10s | last %s %.2f",
             getDebugExpectedLabel(), debugOutcomeName(stats.lastOutcome),
             stats.lastConfidence);
  }
  else
  {
    snprintf(line, sizeof(line), "Exp %s | no attempts yet", getDebugExpectedLabel());
  }
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(line, VIDEO_X + 4, DBG_STRIP_Y + 1 + DBG_LINE_H);

  // Line 3: accuracy and the failure breakdown
  if (attempts > 0)
  {
    snprintf(line, sizeof(line), "Acc %u/%u %.0f%% FR%u WP%u FA%u TO%u",
             debugCorrect(), attempts, debugCorrect() * 100.0f / attempts,
             stats.falseReject, stats.wrongPerson, stats.falseAccept, stats.timeouts);
  }
  else if (expectedId == DBG_EXPECT_UNSET)
  {
    snprintf(line, sizeof(line), "Acc - set Expect in Settings>Debug");
  }
  else
  {
    snprintf(line, sizeof(line), "Acc - no labeled attempts");
  }
  tft.setTextColor(DBG_RB(TFT_CYAN), TFT_BLACK);
  tft.drawString(line, VIDEO_X + 4, DBG_STRIP_Y + 1 + 2 * DBG_LINE_H);
}
