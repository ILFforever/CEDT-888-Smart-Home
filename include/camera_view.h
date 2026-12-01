#ifndef CAMERA_VIEW_H
#define CAMERA_VIEW_H

#include <Arduino.h>

// ============================================================================
// Doorbell live Camera View (SCREEN_CAMERA_VIEW)
//
// UI only. The network session lives in camera_stream.*; the screen manager calls
// cameraViewSync() / cameraViewPostPush() every tick and the session state is mapped here.
// All coordinates are contentArea coordinates (screen y = content y + 40).
// ============================================================================

enum CameraStreamState
{
  CAM_IDLE,         // not started, "Tap Start to view"
  CAM_CONNECTING,   // start requested, waiting for the first frame
  CAM_LIVE,         // frames arriving
  CAM_RECONNECTING, // stream stalled, auto-reconnect in progress
  CAM_OFFLINE       // doorbell unreachable
};

enum CameraAudioState
{
  CAM_AUDIO_OFF,     // not playing
  CAM_AUDIO_WAITING, // Main Amp told to play, no audio yet
  CAM_AUDIO_PLAYING, // audio reaching the Main Amp
  CAM_AUDIO_ERROR    // amp unreachable (never blocks video)
};

// Video viewport: 4:3 image area centred in the black viewport inside the card
#define CAM_VIDEO_X 51
#define CAM_VIDEO_Y 18
#define CAM_VIDEO_W 448
#define CAM_VIDEO_H 336

// --- State setters (called by the stream client) ---
void setCameraStreamState(CameraStreamState state);
void setCameraAudioState(CameraAudioState state);
void setCameraStreamStats(int fps, int latencyMs);
CameraStreamState getCameraStreamState();
CameraAudioState getCameraAudioState();
bool cameraViewAudioMuted();

// Open the Camera View because the doorbell rang (auto-start, no page transition)
void cameraViewOpenFromRing();

// Per-tick hooks called by updateContent() while the Camera View is up
void cameraViewSync();                          // before deciding what to redraw
bool cameraViewNeedsFullRedraw();               // true only on state transitions
void cameraViewPostPush(bool contentWasPushed); // after the sprite pushes: draw frame, stats, buttons

// --- Screen lifecycle / rendering (called from the screen manager) ---
void cameraViewOnEnter();
void cameraViewOnLeave();
void drawCameraViewContent(); // draws into contentArea
void drawCameraViewBotBar();  // draws into botBar
void handleCameraViewTouch(); // buttons on touchArea + periodic refresh

// --- Actions shared by touch buttons and capacitive pads ---
void cameraViewToggleStream();
void cameraViewToggleMute();

#endif // CAMERA_VIEW_H
