#ifndef CAMERA_STREAM_H
#define CAMERA_STREAM_H

#include <Arduino.h>

// ============================================================================
// Doorbell live video session (video only; audio is a separate step).
//
// A FreeRTOS task on core 0 owns everything that blocks: the camera_start /
// camera_stop commands and the HTTP multipart stream. The UI loop never blocks
// on the network; it only calls the non-blocking functions below.
//
// Frames are held in 3 PSRAM slots. The UI loop takes the newest ready slot,
// draws it, and releases it.
// ============================================================================

enum CameraTrigger
{
  CAM_TRIGGER_MANUAL,
  CAM_TRIGGER_RING
};

// Session state as seen by the UI (mapped to CameraStreamState by camera_view)
enum CameraSessionState
{
  CAMSESS_IDLE,
  CAMSESS_CONNECTING,   // command sent / waiting for the first frame
  CAMSESS_LIVE,         // frames arriving
  CAMSESS_RECONNECTING, // stalled after being live
  CAMSESS_OFFLINE       // no recovery for a long time (retries continue)
};

// Call once from setup() after PSRAM is available. Allocates the frame slots
// and creates the session task. Returns false if allocation failed.
bool cameraStreamInit();

// Non-blocking. Start is idempotent while running (it only resets the timer).
void cameraSessionStart(CameraTrigger trigger);
void cameraSessionStop();

CameraSessionState cameraSessionState();
bool cameraSessionWanted(); // true between Start and Stop

// True once (then cleared) when a doorbell-started call ended on the doorbell's side and the
// session closed itself. The live view shows "Call ended" and goes back Home.
bool cameraSessionTakeCallEnded();

// Frames per second over the last full second (0 when not live)
int cameraStreamFps();

// UI loop only: take the newest frame that has not been drawn yet.
// Returns false when there is none. Every true must be paired with Release.
bool cameraStreamTakeFrame(const uint8_t **jpg, size_t *len);
void cameraStreamReleaseFrame();

#endif // CAMERA_STREAM_H
