#ifndef DEBUG_STATS_H
#define DEBUG_STATS_H

#include <Arduino.h>
#include <ArduinoJson.h>

// Debug mode: FPS and face-recognition accuracy, switched on from
// Settings > Debug. While it is on, a three-line strip is drawn at the bottom
// of the video band (over the camera feed, and on the clock screen).
//
// FPS
//   lcd - JPEG frames decoded onto the panel per second (measured here)
//   cam - JPEG frames the camera queued to SPI per second  (get_perf reply)
//   det - face-detection inferences per second on the camera (get_perf reply)
//
// Accuracy needs ground truth, so before each attempt the operator picks who
// will be in front of the camera with Settings > Debug > "Expect". Each
// attempt is then classified; "failure" means a wrong answer against that
// label, not a red screen:
//
//   correct accept  expected face N, camera returned face N
//   correct reject  expected Stranger, camera returned unknown (red screen,
//                   but the right answer - counts as correct)
//   false reject    expected face N, camera returned unknown
//   wrong person    expected face N, camera returned face M
//   false accept    expected Stranger, camera returned an enrolled face
//   timeout         no result within FACE_RECOGNITION_TIMEOUT
//
// accuracy = (correct accept + correct reject) / labeled attempts
//
// Attempts made while the label is "Not set" are counted as unlabeled and kept
// out of the accuracy figure. Nothing is recorded while debug mode is off.

#define DBG_EXPECT_UNSET -2
#define DBG_EXPECT_STRANGER -1
#define DBG_MAX_FACES 10
#define DBG_NAME_LEN 16

struct DebugStats
{
  uint16_t correctAccept;
  uint16_t correctReject;
  uint16_t falseReject;
  uint16_t wrongPerson;
  uint16_t falseAccept;
  uint16_t timeouts;
  uint16_t unlabeled;
  uint32_t latencySumMs; // button press -> face_recognized, labeled or not
  uint16_t latencyCount;
  float lastConfidence;
  int8_t lastOutcome; // index into debugOutcomeName(), -1 = none yet
};

// Mode
bool isDebugMode();
void setDebugMode(bool on);

// FPS
void debugNoteFrameDisplayed();
float getDisplayFps();
void debugSetCameraPerf(bool running, float sendFps, float detectFps, uint32_t encodeMs);
float getCameraSendFps();
float getCameraDetectFps();
uint32_t getCameraEncodeMs();
void debugPerfPollTask(); // TaskScheduler, 1s: asks the camera for get_perf

// Ground-truth label
int getDebugExpectedId();
const char *getDebugExpectedLabel();
void debugCycleExpected(); // Not set -> Stranger -> face 1..N -> Not set
uint8_t debugFaceCount();

// Face list (names for the label). The request flag lets the list_faces
// handler skip the backend upload for lists the debug screen asked for.
void debugRequestFaceList();
bool debugTakeFaceListRequest();
void debugSetFaceList(JsonArray faces);

// Recording
void debugRecordResult(int id, float confidence, unsigned long latencyMs);
void debugRecordTimeout();
void debugResetStats();
const DebugStats &getDebugStats();
uint16_t debugLabeledAttempts();
uint16_t debugCorrect();
const char *debugOutcomeName(int8_t outcome);

// Drawing (caller must hold tftMutex)
void drawDebugStrip();

#endif
