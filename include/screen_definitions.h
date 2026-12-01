#ifndef SCREEN_DEFINITIONS_H
#define SCREEN_DEFINITIONS_H

// Hub pages (task 2.2: mock/debug pages removed, every page shows real data)
enum Screen
{
  SCREEN_HOME = 0,               // alerts, environment, quick actions
  SCREEN_ROOMS = 1,              // all rooms at a glance (ss_001..ss_003 + hub)
  SCREEN_ROOM_DETAIL = 2,        // one room: current values + 24 h graph
  SCREEN_ALERTS = 3,             // alert list with detail panel
  SCREEN_SYSTEM = 4,             // hub / doorbell / amp / mesh / backend status
  SCREEN_CAMERA_VIEW = 5,        // live doorbell video + audio
  SCREEN_DOORBELL_SNAPSHOTS = 6, // latest doorbell snapshot
  SCREEN_INCOMING_CALL = 7,      // doorbell rang: Answer / Decline (30 s)
  SCREEN_COUNT = 8
};

// Helper function to get screen name (top bar title and logs)
inline const char *getScreenName(int screen)
{
  switch (screen)
  {
  case SCREEN_HOME:
    return "Home";
  case SCREEN_ROOMS:
    return "Rooms";
  case SCREEN_ROOM_DETAIL:
    return "Room";
  case SCREEN_ALERTS:
    return "Alerts";
  case SCREEN_SYSTEM:
    return "System";
  case SCREEN_CAMERA_VIEW:
    return "Front Door";
  case SCREEN_DOORBELL_SNAPSHOTS:
    return "Snapshot";
  case SCREEN_INCOMING_CALL:
    return "Incoming call";
  default:
    return "Unknown";
  }
}

#endif // SCREEN_DEFINITIONS_H
