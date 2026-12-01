#include "hub_data.h"
#include "screen_definitions.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>

// ============================================================================
// Background data cache for the pages (see hub_data.h)
// ============================================================================

extern int cur_Screen;
extern volatile bool contentNeedsUpdate;

const RoomInfo ROOMS[ROOM_COUNT] = {
    {"ss_001", "Living Room"},
    {"ss_002", "Kitchen"},
    {"ss_003", "Bedroom"},
};

static const unsigned long ROOM_REFRESH_MS = 30000;
static const unsigned long ALERT_REFRESH_MS = 30000;
static const unsigned long HISTORY_REFRESH_MS = 5UL * 60UL * 1000UL;

static SemaphoreHandle_t mtx = nullptr;

static SensorData rooms[ROOM_COUNT];
static unsigned long roomFetchedMs[ROOM_COUNT] = {0, 0, 0};

static Alert alertCache[HUB_ALERT_MAX];
static int alertCount = 0;
static unsigned long alertFetchedMs = 0;
static bool alertsEverFetched = false;

static RoomHistory history;
static char historyWanted[16] = "";
static volatile bool refreshNow = true;

static const char *LOCK_DEVICE_ID = "dl_001";

static const size_t SNAP_MAX = 200 * 1024;
static uint8_t *snapBuf = nullptr;
static size_t snapLen = 0;
static volatile bool snapRequest = false;
static volatile SnapshotState snapState = SNAP_NONE;
static volatile unsigned long snapMs = 0;
static volatile int lockRequest = 0; // 0 none, 1 lock, 2 unlock
static volatile LockJobState lockJob = LOCKJOB_IDLE;
static volatile bool lockWasUnlock = false;
static volatile unsigned long lockJobMs = 0;

// ----------------------------------------------------------------------------
static int localOffsetMinutes()
{
  time_t now = time(nullptr);
  struct tm lt, gt;
  localtime_r(&now, &lt);
  gmtime_r(&now, &gt);
  int d = (lt.tm_hour * 60 + lt.tm_min) - (gt.tm_hour * 60 + gt.tm_min);
  if (d < -720)
    d += 1440;
  if (d > 720)
    d -= 1440;
  return d;
}

// "2026-12-01T09:30:00.000Z" (UTC) -> local minute of day
static uint32_t isoToLocalMinute(const char *iso, int offsetMin)
{
  if (!iso || strlen(iso) < 16)
    return 0;
  int hh = (iso[11] - '0') * 10 + (iso[12] - '0');
  int mm = (iso[14] - '0') * 10 + (iso[15] - '0');
  int m = hh * 60 + mm + offsetMin;
  m %= 1440;
  if (m < 0)
    m += 1440;
  return (uint32_t)m;
}

static bool fetchHistory(const char *deviceId, RoomHistory *out)
{
  out->valid = false;
  out->count = 0;
  strlcpy(out->device_id, deviceId, sizeof(out->device_id));

  HTTPClient http;
  String url = String(getBackendUrl()) + "/api/v1/devices/" + deviceId +
               "/sensors/readings/device?hours=24&limit=" + String(HISTORY_MAX) + "&window=30";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", String("Bearer ") + getHubApiToken());
  http.setTimeout(6000);
  // Device auth reads the caller id from the body (GET with body, same as fetchSensorData)
  int code = http.sendRequest("GET", "{\"device_id\":\"hb_001\"}");
  if (code != 200)
  {
    Serial.printf("[HubData] history %s: HTTP %d\n", deviceId, code);
    http.end();
    return false;
  }

  JsonDocument filter;
  filter["readings"][0]["timestamp"] = true;
  filter["readings"][0]["temperature"] = true;
  filter["readings"][0]["humidity"] = true;
  filter["readings"][0]["co_ppm"] = true;
  filter["readings"][0]["light_lux"] = true;
  filter["readings"][0]["pm2_5"] = true; // hub (hb_001) has PM2.5 instead of gas
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, http.getString(), DeserializationOption::Filter(filter));
  http.end();
  if (err)
  {
    Serial.printf("[HubData] history %s: JSON %s\n", deviceId, err.c_str());
    return false;
  }

  int off = localOffsetMinutes();
  JsonArray arr = doc["readings"].as<JsonArray>();
  int n = 0;
  for (JsonObject r : arr)
  {
    if (n >= HISTORY_MAX)
      break;
    out->values[METRIC_TEMPERATURE][n] = r["temperature"] | NAN;
    out->values[METRIC_HUMIDITY][n] = r["humidity"] | NAN;
    // rooms: carbon monoxide (ppm), like the Frontend; the hub (hb_001) has PM2.5 in this slot
    out->values[METRIC_GAS][n] = r["co_ppm"].is<float>() ? r["co_ppm"].as<float>() : (r["pm2_5"] | NAN);
    out->values[METRIC_LIGHT][n] = r["light_lux"] | NAN;
    out->minuteOfDay[n] = isoToLocalMinute(r["timestamp"] | "", off);
    n++;
  }
  out->count = n;
  out->fetched_ms = millis();
  out->valid = true;
  Serial.printf("[HubData] history %s: %d points\n", deviceId, n);
  return true;
}

static void notifyIf(int screenA, int screenB = -1)
{
  if (cur_Screen == screenA || (screenB >= 0 && cur_Screen == screenB))
    contentNeedsUpdate = true;
}

// ----------------------------------------------------------------------------
static void dataTask(void *)
{
  for (;;)
  {
    if (WiFi.status() != WL_CONNECTED)
    {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    // Door lock first: a user is waiting on it
    int req = lockRequest;
    if (req)
    {
      lockRequest = 0;
      lockWasUnlock = (req == 2);
      lockJob = LOCKJOB_BUSY;
      lockJobMs = millis();
      bool ok = (req == 2) ? sendUnlockCommand(LOCK_DEVICE_ID, 30) : sendLockCommand(LOCK_DEVICE_ID);
      lockJob = ok ? LOCKJOB_DONE : LOCKJOB_FAILED;
      lockJobMs = millis();
      notifyIf(SCREEN_HOME);
    }

    // Snapshot (someone is looking at the Snapshot page)
    if (snapRequest && snapBuf)
    {
      snapRequest = false;
      snapState = SNAP_LOADING;
      static uint8_t *tmp = nullptr;
      if (!tmp)
        tmp = (uint8_t *)heap_caps_malloc(SNAP_MAX, MALLOC_CAP_SPIRAM);
      size_t n = 0;
      bool ok = tmp && fetchCameraSnapshot("db_001", tmp, SNAP_MAX, &n) && n > 4;
      xSemaphoreTake(mtx, portMAX_DELAY);
      if (ok)
      {
        memcpy(snapBuf, tmp, n);
        snapLen = n;
      }
      snapState = ok ? SNAP_READY : SNAP_FAILED;
      snapMs = millis();
      xSemaphoreGive(mtx);
      notifyIf(SCREEN_DOORBELL_SNAPSHOTS);
    }

    unsigned long now = millis();
    bool force = refreshNow;
    refreshNow = false;

    // History of the room on screen
    char want[16];
    xSemaphoreTake(mtx, portMAX_DELAY);
    strlcpy(want, historyWanted, sizeof(want));
    // fresh enough, or a recent failed attempt (retry failures after 30 s)
    bool have = strcmp(history.device_id, want) == 0 && history.fetched_ms &&
                millis() - history.fetched_ms < (history.valid ? HISTORY_REFRESH_MS : 30000UL);
    xSemaphoreGive(mtx);
    if (want[0] && !have)
    {
      static RoomHistory tmpH; // large: keep off the task stack
      bool ok = fetchHistory(want, &tmpH);
      xSemaphoreTake(mtx, portMAX_DELAY);
      if (ok)
        history = tmpH;
      else
      {
        // remember the failure so we do not hammer the backend; retry after the refresh period
        strlcpy(history.device_id, want, sizeof(history.device_id));
        history.valid = false;
        history.fetched_ms = millis();
      }
      xSemaphoreGive(mtx);
      notifyIf(SCREEN_ROOM_DETAIL);
    }

    // Rooms
    for (int i = 0; i < ROOM_COUNT; i++)
    {
      if (!force && roomFetchedMs[i] && now - roomFetchedMs[i] < ROOM_REFRESH_MS)
        continue;
      SensorData d;
      bool ok = fetchSensorData(ROOMS[i].id, &d);
      xSemaphoreTake(mtx, portMAX_DELAY);
      if (ok)
        rooms[i] = d;
      roomFetchedMs[i] = millis();
      xSemaphoreGive(mtx);
      if (ok)
        notifyIf(SCREEN_ROOMS, SCREEN_ROOM_DETAIL), notifyIf(SCREEN_HOME);
    }

    // Alerts
    if (force || !alertsEverFetched || now - alertFetchedMs >= ALERT_REFRESH_MS)
    {
      Alert tmp[HUB_ALERT_MAX];
      for (int i = 0; i < HUB_ALERT_MAX; i++)
        tmp[i].valid = false;
      bool ok = fetchHomeAlerts(tmp, HUB_ALERT_MAX);
      xSemaphoreTake(mtx, portMAX_DELAY);
      if (ok)
      {
        alertCount = 0;
        for (int i = 0; i < HUB_ALERT_MAX; i++)
          if (tmp[i].valid)
            alertCache[alertCount++] = tmp[i];
        alertsEverFetched = true;
      }
      alertFetchedMs = millis();
      xSemaphoreGive(mtx);
      if (ok)
        notifyIf(SCREEN_ALERTS, SCREEN_HOME);
    }

    for (int i = 0; i < 10 && !refreshNow && !lockRequest && !snapRequest; i++)
      vTaskDelay(pdMS_TO_TICKS(100));
  }
}

// ----------------------------------------------------------------------------
void hubDataInit()
{
  if (mtx)
    return;
  mtx = xSemaphoreCreateMutex();
  for (int i = 0; i < ROOM_COUNT; i++)
    rooms[i].valid = false;
  history.valid = false;
  history.count = 0;
  history.device_id[0] = 0;
  history.fetched_ms = 0;
  snapBuf = (uint8_t *)heap_caps_malloc(SNAP_MAX, MALLOC_CAP_SPIRAM);
  xTaskCreatePinnedToCore(dataTask, "hub_data", 8192, nullptr, 1, nullptr, 0);
}

bool hubDataGetRoom(int index, SensorData *out, unsigned long *ageMs)
{
  if (!mtx || index < 0 || index >= ROOM_COUNT)
    return false;
  xSemaphoreTake(mtx, portMAX_DELAY);
  *out = rooms[index];
  if (ageMs)
    *ageMs = roomFetchedMs[index] ? millis() - roomFetchedMs[index] : 0;
  xSemaphoreGive(mtx);
  return out->valid;
}

int hubDataGetAlerts(Alert *out, int max, unsigned long *ageMs)
{
  if (!mtx)
    return 0;
  xSemaphoreTake(mtx, portMAX_DELAY);
  int n = alertCount < max ? alertCount : max;
  for (int i = 0; i < n; i++)
    out[i] = alertCache[i];
  for (int i = n; i < max; i++)
    out[i].valid = false;
  if (ageMs)
    *ageMs = alertsEverFetched ? millis() - alertFetchedMs : 0;
  bool fetched = alertsEverFetched;
  xSemaphoreGive(mtx);
  return fetched ? n : -1;
}

bool hubDataGetHistory(RoomHistory *out)
{
  if (!mtx)
    return false;
  xSemaphoreTake(mtx, portMAX_DELAY);
  bool ok = history.valid && strcmp(history.device_id, historyWanted) == 0;
  if (ok)
    *out = history;
  xSemaphoreGive(mtx);
  return ok;
}

void hubDataRequestHistory(const char *deviceId)
{
  if (!mtx)
    return;
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (strcmp(historyWanted, deviceId) != 0)
  {
    strlcpy(historyWanted, deviceId, sizeof(historyWanted));
    refreshNow = true;
  }
  xSemaphoreGive(mtx);
}

void hubDataRefreshNow() { refreshNow = true; }

void hubDataRequestLock(bool unlock)
{
  if (lockJob == LOCKJOB_BUSY)
    return;
  lockJob = LOCKJOB_BUSY;
  lockWasUnlock = unlock;
  lockJobMs = millis();
  lockRequest = unlock ? 2 : 1;
}

LockJobState hubDataLockJob(bool *wasUnlock, unsigned long *ageMs)
{
  if (wasUnlock)
    *wasUnlock = lockWasUnlock;
  if (ageMs)
    *ageMs = millis() - lockJobMs;
  return lockJob;
}

void hubDataRequestSnapshot()
{
  snapState = SNAP_LOADING;
  snapRequest = true;
}

SnapshotState hubDataSnapshotState(unsigned long *ageMs)
{
  if (ageMs)
    *ageMs = millis() - snapMs;
  return snapState;
}

bool hubDataBorrowSnapshot(const uint8_t **jpg, size_t *len)
{
  if (!mtx || !snapBuf)
    return false;
  xSemaphoreTake(mtx, portMAX_DELAY);
  if (!snapLen)
  {
    xSemaphoreGive(mtx);
    return false;
  }
  *jpg = snapBuf;
  *len = snapLen;
  return true; // caller must call hubDataReleaseSnapshot()
}

void hubDataReleaseSnapshot() { xSemaphoreGive(mtx); }
