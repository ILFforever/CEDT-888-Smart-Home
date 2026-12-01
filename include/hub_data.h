#ifndef HUB_DATA_H
#define HUB_DATA_H

#include <Arduino.h>
#include "hub_network.h"

// ============================================================================
// Background data cache for the pages.
//
// A FreeRTOS task on core 0 does every Backend HTTP call the pages need, so the UI loop never
// blocks on the network. Pages read copies of the cached data with the getters below.
// When new data arrives for the page on screen, the task sets contentNeedsUpdate.
// ============================================================================

#define ROOM_COUNT 3
#define HUB_ALERT_MAX 8
#define HISTORY_MAX 48 // 24 h at 30 min

struct RoomInfo
{
  const char *id;   // ss_001...
  const char *name; // "Living Room"...
};
extern const RoomInfo ROOMS[ROOM_COUNT];

enum HistoryMetric
{
  METRIC_TEMPERATURE = 0,
  METRIC_HUMIDITY,
  METRIC_GAS,
  METRIC_LIGHT,
  METRIC_COUNT
};

struct RoomHistory
{
  char device_id[16];
  int count;
  float values[METRIC_COUNT][HISTORY_MAX];
  uint32_t minuteOfDay[HISTORY_MAX]; // local time of each point (0..1439), for the x labels
  unsigned long fetched_ms;
  bool valid;
};

// Start the task (call once from setup()).
void hubDataInit();

// Copies of the cached data. Each returns false while nothing has been fetched yet.
bool hubDataGetRoom(int index, SensorData *out, unsigned long *ageMs = nullptr);
int hubDataGetAlerts(Alert *out, int max, unsigned long *ageMs = nullptr); // count, or -1 before the first fetch
bool hubDataGetHistory(RoomHistory *out);

// Ask for the 24 h history of one room (fetched in the background, then cached).
void hubDataRequestHistory(const char *deviceId);

// Ask for an immediate refresh (e.g. when a page opens).
void hubDataRefreshNow();

// Door lock (dl_001) commands run in the background task too (no blocking HTTP on the UI).
enum LockJobState
{
  LOCKJOB_IDLE,
  LOCKJOB_BUSY,
  LOCKJOB_DONE,
  LOCKJOB_FAILED
};
void hubDataRequestLock(bool unlock);

// Doorbell snapshot (JPEG from /stream/snapshot/db_001), downloaded in the background.
enum SnapshotState
{
  SNAP_NONE,
  SNAP_LOADING,
  SNAP_READY,
  SNAP_FAILED
};
void hubDataRequestSnapshot();
SnapshotState hubDataSnapshotState(unsigned long *ageMs = nullptr);
// Borrow the JPEG (holds the cache lock: keep it short and always call the release).
bool hubDataBorrowSnapshot(const uint8_t **jpg, size_t *len);
void hubDataReleaseSnapshot();
LockJobState hubDataLockJob(bool *wasUnlock = nullptr, unsigned long *ageMs = nullptr);

#endif // HUB_DATA_H
