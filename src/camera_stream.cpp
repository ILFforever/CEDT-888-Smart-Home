#include "camera_stream.h"
#include "hub_network.h"
#include "uart_slaves.h"
#include "camera_view.h"
#include "audio_relay.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// ============================================================================
// Doorbell live video session (see camera_stream.h)
// ============================================================================

static const char *CAM_ID = "db_001";

static const int SLOT_COUNT = 3;
static const size_t SLOT_SIZE = 64 * 1024; // frames are ~2-6 KB; generous cap

// Timing (ms). T_cmd measured 2-13 s (median 2.6 s), so the first-frame wait is long.
static const uint32_t STALL_MS = 3000;           // no frame while LIVE -> RECONNECTING
static const uint32_t RESEND_FIRST_MS = 15000;   // no first frame this long -> resend camera_start
static const uint32_t RESEND_LOST_MS = 6000;     // was live, frames stopped this long -> resend camera_start
static const uint32_t RESEND_MIN_GAP_MS = 10000; // at most one resend per this period
static const uint32_t OFFLINE_MS = 45000;        // no frame this long -> OFFLINE (retries continue)

enum SlotState : uint8_t
{
  SLOT_FREE,
  SLOT_WRITING,
  SLOT_READY,
  SLOT_DRAWING
};

static uint8_t *slotBuf[SLOT_COUNT] = {nullptr, nullptr, nullptr};
static size_t slotLen[SLOT_COUNT] = {0, 0, 0};
static uint32_t slotSeq[SLOT_COUNT] = {0, 0, 0};
static SlotState slotState[SLOT_COUNT] = {SLOT_FREE, SLOT_FREE, SLOT_FREE};
static SemaphoreHandle_t slotMutex = nullptr;
static uint32_t seqCounter = 0;
static uint32_t lastDrawnSeq = 0;
static int drawingSlot = -1;

static volatile bool wanted = false;
static volatile CameraSessionState sessState = CAMSESS_IDLE;
static volatile int fpsNow = 0;
static volatile CameraTrigger wantedTrigger = CAM_TRIGGER_MANUAL;
static volatile bool callEndedFlag = false;

// A call the doorbell started (it rang and streams by itself) is the doorbell's: when its
// stream ends, the call is over. Only a call the Hub started (Live button, or a ring where the
// doorbell did not stream) is reconnected and has camera_start re-sent.
static const uint32_t RING_WAIT_FOR_DOORBELL_MS = 4000; // ring: give the doorbell's own stream this long
static const uint32_t DOORBELL_CALL_END_MS = 5000;      // doorbell call: stream gone this long = ended
static TaskHandle_t taskHandle = nullptr;

// ----------------------------------------------------------------------------
// Frame slots
// ----------------------------------------------------------------------------
static int acquireWriteSlot()
{
  int pick = -1;
  xSemaphoreTake(slotMutex, portMAX_DELAY);
  for (int i = 0; i < SLOT_COUNT && pick < 0; i++)
    if (slotState[i] == SLOT_FREE)
      pick = i;
  if (pick < 0)
  {
    // overwrite the oldest READY frame (never the one being drawn)
    uint32_t oldest = 0xFFFFFFFF;
    for (int i = 0; i < SLOT_COUNT; i++)
      if (slotState[i] == SLOT_READY && slotSeq[i] < oldest)
      {
        oldest = slotSeq[i];
        pick = i;
      }
  }
  if (pick >= 0)
    slotState[pick] = SLOT_WRITING;
  xSemaphoreGive(slotMutex);
  return pick;
}

static void publishSlot(int i, size_t len)
{
  xSemaphoreTake(slotMutex, portMAX_DELAY);
  slotLen[i] = len;
  slotSeq[i] = ++seqCounter;
  slotState[i] = SLOT_READY;
  xSemaphoreGive(slotMutex);
}

static void freeSlot(int i)
{
  xSemaphoreTake(slotMutex, portMAX_DELAY);
  slotState[i] = SLOT_FREE;
  xSemaphoreGive(slotMutex);
}

bool cameraStreamTakeFrame(const uint8_t **jpg, size_t *len)
{
  if (!slotMutex)
    return false;
  bool ok = false;
  xSemaphoreTake(slotMutex, portMAX_DELAY);
  int best = -1;
  for (int i = 0; i < SLOT_COUNT; i++)
    if (slotState[i] == SLOT_READY && slotSeq[i] > lastDrawnSeq && (best < 0 || slotSeq[i] > slotSeq[best]))
      best = i;
  if (best >= 0)
  {
    slotState[best] = SLOT_DRAWING;
    lastDrawnSeq = slotSeq[best];
    drawingSlot = best;
    *jpg = slotBuf[best];
    *len = slotLen[best];
    ok = true;
  }
  xSemaphoreGive(slotMutex);
  return ok;
}

void cameraStreamReleaseFrame()
{
  if (drawingSlot >= 0)
  {
    freeSlot(drawingSlot);
    drawingSlot = -1;
  }
}

// ----------------------------------------------------------------------------
// HTTP multipart stream (HTTP/1.0 request so the server does not use chunked encoding)
// ----------------------------------------------------------------------------
static bool parseHostPort(String &host, int &port)
{
  String url = getBackendUrl();
  if (url.startsWith("http://"))
    url.remove(0, 7);
  else if (url.startsWith("https://"))
    return false; // boards cannot do TLS
  int slash = url.indexOf('/');
  if (slash >= 0)
    url = url.substring(0, slash);
  int colon = url.indexOf(':');
  port = 80;
  if (colon >= 0)
  {
    port = url.substring(colon + 1).toInt();
    url = url.substring(0, colon);
  }
  host = url;
  return host.length() > 0;
}

// Returns line length (CR/LF stripped), -1 on closed connection, -2 on timeout, -3 on stop request
static int readLine(WiFiClient &c, char *buf, size_t n, uint32_t timeoutMs)
{
  uint32_t deadline = millis() + timeoutMs;
  size_t len = 0;
  while (millis() < deadline)
  {
    if (!wanted)
      return -3;
    if (c.available())
    {
      int ch = c.read();
      if (ch == '\n')
      {
        while (len > 0 && buf[len - 1] == '\r')
          len--;
        buf[len] = 0;
        return (int)len;
      }
      if (len < n - 1)
        buf[len++] = (char)ch;
    }
    else if (!c.connected())
    {
      return -1;
    }
    else
    {
      vTaskDelay(pdMS_TO_TICKS(2));
    }
  }
  return -2;
}

// 200 -> connected and headers skipped; 404 -> stream not up yet; other -> failure
static int openStream(WiFiClient &c)
{
  String host;
  int port;
  if (!parseHostPort(host, port))
    return -1;
  c.stop();
  if (!c.connect(host.c_str(), port, 3000))
    return -1;
  c.printf("GET /api/v1/stream/camera/%s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", CAM_ID, host.c_str());

  char line[160];
  int n = readLine(c, line, sizeof(line), 4000);
  if (n < 0)
  {
    c.stop();
    return -1;
  }
  int code = 0;
  const char *sp = strchr(line, ' ');
  if (sp)
    code = atoi(sp + 1);
  if (code != 200)
  {
    c.stop();
    return code ? code : -1;
  }
  for (int i = 0; i < 40; i++) // skip response headers
  {
    n = readLine(c, line, sizeof(line), 3000);
    if (n < 0)
    {
      c.stop();
      return -1;
    }
    if (n == 0)
      return 200;
  }
  c.stop();
  return -1;
}

// 1 = frame published, 0 = nothing yet, -1 = error / closed / stalled, -3 = stop requested
static int readFrame(WiFiClient &c)
{
  char line[160];
  long contentLen = 0;
  for (int i = 0; i < 24; i++)
  {
    int n = readLine(c, line, sizeof(line), STALL_MS);
    if (n == -3)
      return -3;
    if (n < 0)
      return -1;
    if (n == 0)
    {
      if (contentLen > 0)
        break;
      continue; // blank line before the boundary
    }
    if (strncasecmp(line, "Content-Length:", 15) == 0)
      contentLen = atol(line + 15);
  }
  if (contentLen <= 0)
    return -1;

  int slot = (contentLen <= (long)SLOT_SIZE) ? acquireWriteSlot() : -1;
  size_t got = 0;
  uint32_t deadline = millis() + 3000;
  uint8_t scratch[256];
  while ((long)got < contentLen && millis() < deadline)
  {
    if (!wanted)
    {
      if (slot >= 0)
        freeSlot(slot);
      return -3;
    }
    int avail = c.available();
    if (avail <= 0)
    {
      if (!c.connected())
        break;
      vTaskDelay(pdMS_TO_TICKS(2));
      continue;
    }
    size_t want = (size_t)(contentLen - (long)got);
    if (slot >= 0)
    {
      int r = c.read(slotBuf[slot] + got, want);
      if (r > 0)
        got += r;
    }
    else
    {
      int r = c.read(scratch, want < sizeof(scratch) ? want : sizeof(scratch)); // oversize: discard
      if (r > 0)
        got += r;
    }
  }
  if ((long)got < contentLen)
  {
    if (slot >= 0)
      freeSlot(slot);
    return -1;
  }
  if (slot < 0)
    return 0;
  publishSlot(slot, got);
  return 1;
}

// ----------------------------------------------------------------------------
// Commands
// ----------------------------------------------------------------------------
static bool sendStart()
{
  for (int i = 0; i < 3 && wanted; i++)
  {
    if (sendCameraCommand(CAM_ID, "camera_start", 5000))
      return true;
    vTaskDelay(pdMS_TO_TICKS(500));
  }
  return false;
}

static bool sendMicStart()
{
  for (int i = 0; i < 2 && wanted; i++)
    if (sendCameraCommand(CAM_ID, "mic_start", 5000))
      return true;
  return false;
}

// Number of clients (including us) currently reading the video stream, or -1 if unknown
static int videoClientCount()
{
  HTTPClient http;
  String url = String(getBackendUrl()) + "/api/v1/stream/stats/" + CAM_ID;
  http.begin(url);
  http.setTimeout(2000);
  int code = http.GET();
  int count = -1;
  if (code == 200)
  {
    JsonDocument doc;
    if (!deserializeJson(doc, http.getString()))
      count = doc["stats"]["videoClientsConnected"] | -1;
  }
  http.end();
  return count;
}

// ----------------------------------------------------------------------------
// Session task
// ----------------------------------------------------------------------------
static void runSession()
{
  sessState = CAMSESS_CONNECTING;
  fpsNow = 0;
  WiFiClient client;

  uint32_t startedAt = millis();
  uint32_t lastGoodAt = startedAt; // last frame, or session start
  uint32_t lastStartSentAt = 0;
  bool everLive = false;
  uint32_t fpsWindowStart = millis();
  int fpsCount = 0;
  uint32_t backoff = 1000;

  Serial.printf("[CamStream] start (trigger=%d)\n", (int)wantedTrigger);
  bool micOn = false;
  bool audioOn = false;
  uint32_t lastAudioStartAt = 0;
  int audioSends = 0;
  bool hubOwned = (wantedTrigger == CAM_TRIGGER_MANUAL);
  if (hubOwned)
  {
    if (sendStart())
    {
      lastStartSentAt = millis();
      micOn = sendMicStart();
    }
    else
      Serial.println("[CamStream] camera_start failed (will retry)");
  }
  else
    Serial.println("[CamStream] doorbell call: watching the doorbell's own stream");

  while (wanted)
  {
    uint32_t now = millis();

    // Audio supervision. The Hub relays the doorbell PCM as a WAV stream (audio_relay.cpp) and
    // tells the unchanged Main_amp to `play` that URL. After a ring the chime gets 4 s first.
    bool wantAudio = (micOn || !hubOwned) && !cameraViewAudioMuted() &&
                     (wantedTrigger != CAM_TRIGGER_RING || now - startedAt > 4000);
    if (wantAudio)
    {
      audioRelayEnable(true);
      if (audioRelayAmpConnected())
      {
        audioSends = 0;
        setCameraAudioState(audioRelayHasLiveAudio() ? CAM_AUDIO_PLAYING : CAM_AUDIO_WAITING);
      }
      else if (!audioOn || now - lastAudioStartAt > 10000)
      {
        // amp not (or no longer) connected: ask it to play the relay URL, then retry every 10 s
        if (audioSends >= 3)
          setCameraAudioState(CAM_AUDIO_ERROR);
        else
        {
          setCameraAudioState(CAM_AUDIO_WAITING);
          sendAmpCommand("play", audioRelayUrl().c_str());
          audioSends++;
        }
        audioOn = true;
        lastAudioStartAt = now;
      }
    }
    else if (audioOn || audioRelayAmpConnected())
    {
      sendAmpCommand("stop", "");
      audioRelayEnable(false);
      audioOn = false;
      audioSends = 0;
      setCameraAudioState(CAM_AUDIO_OFF);
    }

    if (!client.connected())
    {
      int code = openStream(client);
      if (code != 200)
      {
        // 404 = doorbell has not started streaming yet; anything else = transient network error
        uint32_t waited = now - lastGoodAt;
        if (everLive && waited > STALL_MS && sessState == CAMSESS_LIVE)
          sessState = CAMSESS_RECONNECTING;
        if (!hubOwned)
        {
          if (everLive && waited >= DOORBELL_CALL_END_MS)
          {
            Serial.println("[CamStream] doorbell ended the call");
            callEndedFlag = true;
            wanted = false; // session closes itself (no camera_stop: the call was the doorbell's)
            break;
          }
          if (!everLive && waited >= RING_WAIT_FOR_DOORBELL_MS)
          {
            // the doorbell rang but is not streaming: the Hub starts (and now owns) the call
            Serial.println("[CamStream] ring without a stream: starting the camera from the Hub");
            hubOwned = true;
            if (sendStart())
            {
              lastStartSentAt = millis();
              micOn = sendMicStart();
            }
          }
        }
        else if (waited >= (everLive ? RESEND_LOST_MS : RESEND_FIRST_MS) &&
            (lastStartSentAt == 0 || now - lastStartSentAt >= RESEND_MIN_GAP_MS))
        {
          Serial.println("[CamStream] no stream, re-sending camera_start");
          if (sendStart())
          {
            lastStartSentAt = millis();
            micOn = sendMicStart();
          }
        }
        if (waited >= OFFLINE_MS)
          sessState = CAMSESS_OFFLINE;
        vTaskDelay(pdMS_TO_TICKS(code == 404 ? 500 : backoff));
        if (code != 404 && backoff < 8000)
          backoff *= 2;
        continue;
      }
      backoff = 1000;
      Serial.printf("[CamStream] stream open (%lu ms after start)\n", (unsigned long)(millis() - startedAt));
    }

    int r = readFrame(client);
    now = millis();
    if (r == 1)
    {
      lastGoodAt = now;
      if (!everLive)
        Serial.printf("[CamStream] first frame after %lu ms\n", (unsigned long)(now - startedAt));
      everLive = true;
      sessState = CAMSESS_LIVE;
      fpsCount++;
      if (now - fpsWindowStart >= 1000)
      {
        fpsNow = (fpsCount * 1000) / (int)(now - fpsWindowStart);
        fpsCount = 0;
        fpsWindowStart = now;
      }
    }
    else if (r == -3)
    {
      break;
    }
    else if (r < 0)
    {
      // closed or stalled: drop the connection and go through the reconnect path
      client.stop();
      fpsNow = 0;
      if (everLive)
        sessState = CAMSESS_RECONNECTING;
      Serial.println("[CamStream] stream lost, reconnecting");
    }
    else if (now - lastGoodAt > STALL_MS && sessState == CAMSESS_LIVE)
    {
      sessState = CAMSESS_RECONNECTING;
    }
  }

  // ---- Stop: read viewer count while our connection is still open ----
  int viewers = (client.connected() || everLive) ? videoClientCount() : -1;
  client.stop();
  sessState = CAMSESS_IDLE;
  fpsNow = 0;

  // Amp first, then the doorbell
  if (audioOn || audioRelayAmpConnected())
    sendAmpCommand("stop", "");
  audioRelayEnable(false);
  setCameraAudioState(CAM_AUDIO_OFF);

  if (!hubOwned)
  {
    Serial.println("[CamStream] doorbell call: leaving the doorbell's camera as it is");
  }
  else if (viewers > 1)
  {
    Serial.printf("[CamStream] %d viewers on the stream, leaving the doorbell running\n", viewers);
  }
  else
  {
    for (int i = 0; i < 3; i++)
      if (sendCameraCommand(CAM_ID, "camera_stop", 5000))
        break;
    if (micOn)
      for (int i = 0; i < 3; i++)
        if (sendCameraCommand(CAM_ID, "mic_stop", 5000))
          break;
  }
  Serial.println("[CamStream] stopped");
}

static void sessionTask(void *)
{
  for (;;)
  {
    if (wanted)
      runSession();
    else
      vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// ----------------------------------------------------------------------------
// Public API
// ----------------------------------------------------------------------------
bool cameraStreamInit()
{
  if (taskHandle)
    return true;
  slotMutex = xSemaphoreCreateMutex();
  for (int i = 0; i < SLOT_COUNT; i++)
  {
    slotBuf[i] = (uint8_t *)heap_caps_malloc(SLOT_SIZE, MALLOC_CAP_SPIRAM);
    if (!slotBuf[i])
    {
      Serial.println("[CamStream] PSRAM allocation failed");
      return false;
    }
  }
  xTaskCreatePinnedToCore(sessionTask, "cam_session", 12288, nullptr, 2, &taskHandle, 0);
  return true;
}

void cameraSessionStart(CameraTrigger trigger)
{
  if (!taskHandle)
    return;
  callEndedFlag = false;
  wantedTrigger = trigger;
  wanted = true;
}

void cameraSessionStop() { wanted = false; }

CameraSessionState cameraSessionState() { return sessState; }
bool cameraSessionWanted() { return wanted; }

bool cameraSessionTakeCallEnded()
{
  bool f = callEndedFlag;
  callEndedFlag = false;
  return f;
}
int cameraStreamFps() { return fpsNow; }
