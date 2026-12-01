#ifndef AUDIO_RELAY_H
#define AUDIO_RELAY_H

#include <Arduino.h>

// ============================================================================
// Doorbell audio relay (Hub only; Main_amp and the Backend are unchanged).
//
// The Backend serves the doorbell microphone as raw PCM (audio/pcm, 16 kHz mono 16-bit),
// which Main_amp cannot play. The Main_amp already plays any http URL with
// {"cmd":"play","url":...}, including WAV. So the Hub:
//   1. pulls the raw PCM from the Backend,
//   2. serves it as an endless real-time WAV stream on its own HTTP port,
//   3. tells the amp to `play` that URL.
// When the doorbell is silent or the stream is not up yet, the relay sends silence so the
// amp's connection never times out.
// ============================================================================

#define AUDIO_RELAY_PORT 8081
#define AUDIO_RELAY_PATH "/doorbell.wav"

// Call once from setup() after WiFi is up (starts the relay task on core 0).
bool audioRelayInit();

// Enable/disable the relay. While disabled any amp connection is closed.
void audioRelayEnable(bool on);

// URL the amp should be told to play (uses the Hub's current IP).
String audioRelayUrl();

// True while the amp is connected and being fed.
bool audioRelayAmpConnected();

// True while real doorbell audio (not just silence) has arrived in the last second.
bool audioRelayHasLiveAudio();

#endif // AUDIO_RELAY_H
