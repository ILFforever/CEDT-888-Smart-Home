#include "audio_relay.h"
#include "hub_network.h"
#include <WiFi.h>
#include <WebSocketsClient.h>

// ============================================================================
// Doorbell audio relay (see audio_relay.h)
//
// Upstream: the same WebSocket the web Frontend uses (/ws/stream, subscribe to db_001).
// It carries the doorbell's IMA-ADPCM blocks (64 ms each, ~8 KB/s) at a steady real-time rate.
// The HTTP /stream/audio PCM endpoint was measured at only ~65% of real time and bursty,
// which sounded like a robot on a bad connection; the WebSocket delivered ~96% steadily.
// Each ADPCM block starts from its own predictor, so a lost block only costs 64 ms.
// ============================================================================

static const char *AUDIO_DEVICE_ID = "db_001";

static const uint32_t SAMPLE_RATE = 16000;
static const uint32_t CHUNK_MS = 20;
static const uint32_t CHUNK_BYTES = SAMPLE_RATE * 2 * CHUNK_MS / 1000; // 640

// Small jitter buffer (the WebSocket is steady): start after 0.3 s, re-buffer 0.2 s,
// never hold more than 0.8 s.
static const uint32_t RING_SIZE = 65536;
static const uint32_t RING_MASK = RING_SIZE - 1;
static const uint32_t PREROLL_BYTES = 9600;       // 0.3 s
static const uint32_t REBUFFER_BYTES = 6400;      // 0.2 s
static const uint32_t TARGET_LATENCY_BYTES = 9600;
static const uint32_t MAX_LATENCY_BYTES = 25600;  // 0.8 s

static const uint8_t TYPE_AUDIO_PCM = 0x02;
static const uint8_t TYPE_AUDIO_ADPCM = 0x03;
static const size_t ADPCM_HEADER_SIZE = 13;

static WiFiServer server(AUDIO_RELAY_PORT);
static WebSocketsClient ws;
static volatile bool enabled = false;
static volatile bool ampConnected = false;
static volatile uint32_t lastRealAudioMs = 0;
static bool serverStarted = false;
static bool wsStarted = false;
static volatile bool wsUp = false;

static uint8_t *ring = nullptr;
static volatile uint32_t head = 0, tail = 0; // both touched only from the relay task

// ----------------------------------------------------------------------------
// IMA ADPCM decode (same format and tables as the Frontend decoder)
// ----------------------------------------------------------------------------
static const int16_t STEP_TABLE[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130,
    143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449,
    494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
    1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
    4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};
static const int8_t INDEX_TABLE[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static inline void ringPush(int16_t s)
{
  uint32_t h = head;
  ring[h & RING_MASK] = (uint8_t)(s & 0xFF);
  ring[(h + 1) & RING_MASK] = (uint8_t)((s >> 8) & 0xFF);
  head = h + 2;
}

static void onAdpcmPacket(const uint8_t *p, size_t len)
{
  if (len < ADPCM_HEADER_SIZE || p[12] != 1)
    return;
  uint16_t sampleCount = ((uint16_t)p[7] << 8) | p[8];
  size_t need = ((size_t)(sampleCount > 0 ? sampleCount - 1 : 0) + 1) / 2;
  if (sampleCount == 0 || len < ADPCM_HEADER_SIZE + need)
    return;

  int32_t predictor = (int16_t)(((uint16_t)p[9] << 8) | p[10]);
  int stepIndex = p[11] > 88 ? 88 : p[11];
  ringPush((int16_t)predictor);
  for (uint16_t i = 1; i < sampleCount; i++)
  {
    uint16_t e = i - 1;
    uint8_t packed = p[ADPCM_HEADER_SIZE + (e >> 1)];
    uint8_t code = (e & 1) == 0 ? (packed & 0x0F) : (packed >> 4);
    int32_t step = STEP_TABLE[stepIndex];
    int32_t delta = step >> 3;
    if (code & 4)
      delta += step;
    if (code & 2)
      delta += step >> 1;
    if (code & 1)
      delta += step >> 2;
    predictor += (code & 8) ? -delta : delta;
    if (predictor > 32767)
      predictor = 32767;
    if (predictor < -32768)
      predictor = -32768;
    stepIndex += INDEX_TABLE[code];
    if (stepIndex < 0)
      stepIndex = 0;
    if (stepIndex > 88)
      stepIndex = 88;
    ringPush((int16_t)predictor);
  }
  lastRealAudioMs = millis();
  if (head - tail > MAX_LATENCY_BYTES) // keep latency bounded
    tail = head - TARGET_LATENCY_BYTES;
}

static void onLegacyPcmPacket(const uint8_t *p, size_t len)
{
  if (len <= 7)
    return;
  for (size_t i = 7; i + 1 < len; i += 2)
    ringPush((int16_t)(p[i] | (p[i + 1] << 8)));
  lastRealAudioMs = millis();
  if (head - tail > MAX_LATENCY_BYTES)
    tail = head - TARGET_LATENCY_BYTES;
}

static void wsEvent(WStype_t type, uint8_t *payload, size_t length)
{
  switch (type)
  {
  case WStype_CONNECTED:
  {
    char msg[96];
    snprintf(msg, sizeof(msg), "{\"type\":\"subscribe\",\"device_id\":\"%s\"}", AUDIO_DEVICE_ID);
    ws.sendTXT(msg);
    wsUp = true;
    Serial.println("[AudioRelay] websocket connected");
    break;
  }
  case WStype_DISCONNECTED:
    if (wsUp)
      Serial.println("[AudioRelay] websocket disconnected");
    wsUp = false;
    break;
  case WStype_BIN:
    if (length > 0)
    {
      if (payload[0] == TYPE_AUDIO_ADPCM)
        onAdpcmPacket(payload, length);
      else if (payload[0] == TYPE_AUDIO_PCM)
        onLegacyPcmPacket(payload, length);
      // JPEG video packets (0x01) are ignored here; the video session has its own stream
    }
    break;
  default:
    break;
  }
}

// ----------------------------------------------------------------------------
static bool parseHostPort(String &host, int &port)
{
  String url = getBackendUrl();
  if (!url.startsWith("http://"))
    return false;
  url.remove(0, 7);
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

static int readLine(WiFiClient &c, char *buf, size_t n, uint32_t timeoutMs)
{
  uint32_t deadline = millis() + timeoutMs;
  size_t len = 0;
  while (millis() < deadline && enabled)
  {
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
      return -1;
    else
      vTaskDelay(pdMS_TO_TICKS(2));
  }
  return -2;
}

// 44-byte WAV header for an endless 16 kHz mono 16-bit stream (sizes set to the maximum)
static void writeWavHeader(WiFiClient &c)
{
  uint8_t h[44];
  auto le32 = [&](int off, uint32_t v) {
    h[off] = v & 0xFF;
    h[off + 1] = (v >> 8) & 0xFF;
    h[off + 2] = (v >> 16) & 0xFF;
    h[off + 3] = (v >> 24) & 0xFF;
  };
  auto le16 = [&](int off, uint16_t v) {
    h[off] = v & 0xFF;
    h[off + 1] = (v >> 8) & 0xFF;
  };
  memcpy(h, "RIFF", 4);
  le32(4, 0x7FFFFFFF);
  memcpy(h + 8, "WAVE", 4);
  memcpy(h + 12, "fmt ", 4);
  le32(16, 16);
  le16(20, 1); // PCM
  le16(22, 1); // mono
  le32(24, SAMPLE_RATE);
  le32(28, SAMPLE_RATE * 2);
  le16(32, 2);
  le16(34, 16);
  memcpy(h + 36, "data", 4);
  le32(40, 0x7FFFFFFF);
  c.write(h, sizeof(h));
}

// ----------------------------------------------------------------------------
static void relayTask(void *)
{
  WiFiClient amp;
  uint8_t chunk[CHUNK_BYTES];
  uint32_t nextSendAt = 0;
  bool buffering = true; // true until the jitter buffer has filled
  bool everPlayed = false;

  for (;;)
  {
    if (!enabled || WiFi.status() != WL_CONNECTED)
    {
      if (amp)
        amp.stop();
      if (wsStarted)
      {
        ws.disconnect();
        wsStarted = false;
        wsUp = false;
      }
      ampConnected = false;
      head = tail = 0;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    if (!serverStarted)
    {
      server.begin();
      serverStarted = true;
    }

    // ---- upstream: the Frontend's WebSocket ----
    if (!wsStarted)
    {
      String host;
      int port;
      if (parseHostPort(host, port))
      {
        ws.begin(host.c_str(), port, "/ws/stream");
        ws.onEvent(wsEvent);
        ws.setReconnectInterval(2000);
        wsStarted = true;
      }
    }
    if (wsStarted)
      ws.loop();

    // ---- amp side: accept a connection, answer its GET with a WAV header ----
    if (!amp || !amp.connected())
    {
      if (ampConnected)
        Serial.println("[AudioRelay] amp disconnected");
      ampConnected = false;
      WiFiClient c = server.available();
      if (c)
      {
        uint32_t deadline = millis() + 1500;
        char line[128];
        bool gotBlank = false;
        while (millis() < deadline && !gotBlank)
        {
          int n = readLine(c, line, sizeof(line), 500);
          if (n == 0)
            gotBlank = true;
          else if (n < 0)
            break;
        }
        c.print("HTTP/1.0 200 OK\r\nContent-Type: audio/x-wav\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n");
        writeWavHeader(c);
        amp = c;
        ampConnected = true;
        nextSendAt = millis();
        buffering = true;
        everPlayed = false;
        Serial.println("[AudioRelay] amp connected");
      }
    }

    // ---- paced output to the amp: real audio if we have it, silence otherwise ----
    if (amp && amp.connected())
    {
      uint32_t now = millis();
      int guard = 0;
      while ((int32_t)(now - nextSendAt) >= 0 && guard++ < 8)
      {
        uint32_t avail = head - tail;
        if (buffering && avail >= (everPlayed ? REBUFFER_BYTES : PREROLL_BYTES))
        {
          buffering = false;
          everPlayed = true;
        }
        if (!buffering && avail < CHUNK_BYTES)
          buffering = true; // underrun: go quiet until 0.2 s is back
        if (!buffering)
        {
          for (uint32_t i = 0; i < CHUNK_BYTES; i++)
            chunk[i] = ring[(tail + i) & RING_MASK];
          tail += CHUNK_BYTES;
        }
        else
        {
          memset(chunk, 0, CHUNK_BYTES); // silence keeps the amp's connection alive
        }
        if (amp.write(chunk, CHUNK_BYTES) != CHUNK_BYTES)
        {
          amp.stop();
          break;
        }
        nextSendAt += CHUNK_MS;
      }
      if ((int32_t)(now - nextSendAt) > 500)
        nextSendAt = now; // fell far behind: resync instead of bursting
    }

    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

// ----------------------------------------------------------------------------
bool audioRelayInit()
{
  static bool done = false;
  if (done)
    return true;
  ring = (uint8_t *)heap_caps_malloc(RING_SIZE, MALLOC_CAP_SPIRAM);
  if (!ring)
    return false;
  xTaskCreatePinnedToCore(relayTask, "audio_relay", 8192, nullptr, 2, nullptr, 0);
  done = true;
  return true;
}

void audioRelayEnable(bool on) { enabled = on; }

String audioRelayUrl()
{
  return String("http://") + WiFi.localIP().toString() + ":" + String(AUDIO_RELAY_PORT) + AUDIO_RELAY_PATH;
}

bool audioRelayAmpConnected() { return ampConnected; }
bool audioRelayHasLiveAudio() { return millis() - lastRealAudioMs < 3000; }
