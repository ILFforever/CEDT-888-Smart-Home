#include "touch_handler.h"
#include "screen_definitions.h"
#include "touch_button.h"
#include "GUI/screen_manager.h"
#include <Arduino.h>
#include <WiFi.h>
#include "hub_network.h"
#include "camera_view.h"
#include "pages.h"
#include "home_page.h"
#include "call_page.h"
#include "hub_data.h"

// Function kept for the screen manager (alerts now come from the hub_data cache)
void resetAlertsLoadedFlag() {}


// Touch handling for all screens
void handleTouchInput()
{
  // Live and Home keep their buttons in small sprites (ui::ButtonPanel / camera_view):
  // no 800x480 touchArea fill/push per tick on those pages
  if (cur_Screen == SCREEN_CAMERA_VIEW)
  {
    touchAreaNeedsUpdate = false;
    handleCameraViewTouch();
    return;
  }
  if (cur_Screen == SCREEN_HOME)
  {
    touchAreaNeedsUpdate = false;
    handleHomeTouch();
    return;
  }

  // Every other page also keeps its buttons in sprites / tap areas: no full-screen touch layer
  touchAreaNeedsUpdate = false;
  if (cur_Screen == SCREEN_INCOMING_CALL)
    handleCallTouch();
  else if (cur_Screen == SCREEN_DOORBELL_SNAPSHOTS)
    handleSnapshotTouch();
  else if (cur_Screen == SCREEN_ROOMS)
    handleRoomsTouch();
  else if (cur_Screen == SCREEN_ROOM_DETAIL)
    handleRoomDetailTouch();
  else if (cur_Screen == SCREEN_ALERTS)
    handleAlertsTouch();
  else if (cur_Screen == SCREEN_SYSTEM)
    handleSystemTouch();
}
