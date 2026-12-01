#include "cap_sensor_manager.h"
#include <CapSensor.h>
#include "uart_slaves.h"
#include "screen_definitions.h"
#include "GUI/screen_manager.h"
#include "camera_view.h"
#include "call_page.h"

// The amp (speaker + power draw) makes the MPR121 report ~200-230 ms ghost presses while the
// live view plays audio; those sent the Camera View back to Home. On that screen a pad must be
// held a bit longer to count.
static bool padLongPressed(uint8_t pad, uint32_t minMs)
{
  if (!isPadPressed(pad))
    return false;
  return millis() - capState.padTouchStartTime[pad] >= minMs;
}
static const uint32_t CAMERA_PAD_HOLD_MS = 300; // ghosts were 200-230 ms, real presses 450 ms+

void updateCapSensor()
{
  capSensorUpdate();

  // Main pages share one bottom bar: Home | Rooms | Alerts | System  (pads 3 / 2 / 1 / 0)
  if (cur_Screen == SCREEN_HOME || cur_Screen == SCREEN_ROOMS || cur_Screen == SCREEN_ROOM_DETAIL ||
      cur_Screen == SCREEN_ALERTS || cur_Screen == SCREEN_SYSTEM)
  {
    if (isPadPressed(3))
      cur_Screen = SCREEN_HOME;
    else if (isPadPressed(2))
      cur_Screen = SCREEN_ROOMS;
    else if (isPadPressed(1))
      cur_Screen = SCREEN_ALERTS;
    else if (isPadPressed(0))
      cur_Screen = SCREEN_SYSTEM;
  }
  else if (cur_Screen == SCREEN_CAMERA_VIEW)
  {
    if (padLongPressed(3, CAMERA_PAD_HOLD_MS))
    {
      cur_Screen = SCREEN_HOME;
    }
    else if (padLongPressed(2, CAMERA_PAD_HOLD_MS))
    {
      cameraViewToggleStream();
    }
    else if (padLongPressed(1, CAMERA_PAD_HOLD_MS))
    {
      cameraViewToggleMute();
    }
    else if (padLongPressed(0, CAMERA_PAD_HOLD_MS))
    {
      cur_Screen = SCREEN_DOORBELL_SNAPSHOTS;
    }
  }
  else if (cur_Screen == SCREEN_DOORBELL_SNAPSHOTS)
  {
    if (isPadPressed(3))
      cur_Screen = SCREEN_HOME;
  }
  else if (cur_Screen == SCREEN_INCOMING_CALL)
  {
    if (isPadPressed(3))
      callPageDecline();
    else if (isPadPressed(2))
      callPageAnswer();
  }
}
