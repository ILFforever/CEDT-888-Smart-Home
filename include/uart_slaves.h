#ifndef UART_SLAVES_H
#define UART_SLAVES_H

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HardwareSerial.h>

// UART interfaces for slave modules
extern HardwareSerial MeshSerial;   // Main Mesh module
extern HardwareSerial AmpSerial;    // Main Amp module

// Main Mesh ping-pong
extern uint32_t mesh_ping_counter;
extern unsigned long last_mesh_pong_time;
extern int mesh_status;  // 0 = standby, -1 = disconnected, 1 = running

// Main Amp ping-pong
extern uint32_t amp_ping_counter;
extern unsigned long last_amp_pong_time;
extern int amp_status;  // 0 = standby, -1 = disconnected, 1 = playing

// Send ping message to Main Mesh
void sendMeshPing();

// Send ping message to Main Amp
void sendAmpPing();

// Send command to Main Mesh (for future use)
void sendMeshCommand(const char *cmd, const char *param = nullptr);

// Send command to Main Amp
void sendAmpCommand(const char *cmd, const char *url);

// Ask Main Amp what it is currently doing (replies with {"type":"status",...})
void requestAmpStatus();

// Handle UART response from Main Mesh
void handleMeshResponse(String line);

// Handle UART response from Main Amp
void handleAmpResponse(String line);

// Structure for Main_mesh local sensor data
struct MainMeshLocalSensors {
  float temperature;   // DHT11 temperature in °C
  float humidity;      // DHT11 humidity in %
  int pm2_5;           // PMS5003 PM2.5 in µg/m³
  unsigned long timestamp; // Last update timestamp
  bool valid;          // Data validity flag
};

// Global variable for Main_mesh local sensor data
extern MainMeshLocalSensors meshLocalSensors;

// Flag to trigger screen refresh when new sensor data arrives
extern volatile bool meshSensorDataUpdated;

// Playback state as last reported by Main_amp over UART.
// The amp only answers when asked, so this is refreshed by polling it
// with requestAmpStatus() and parsing the {"type":"status"} reply.
struct AmpPlaybackState {
  bool playing;              // Amp is actively producing audio
  char url[192];             // Stream URL or SPIFFS path currently loaded
  int volume;                // 0-21
  bool from_spiffs;          // true = local file, false = network stream
  bool wifi_connected;       // Amp's own WiFi (it streams over its own link)
  unsigned long updated_ms;  // millis() when the last status reply arrived
  bool valid;                // false until the amp has answered at least once
};

// A status reply older than this means the amp has stopped answering and
// its last known state should no longer be trusted.
#define AMP_STATUS_STALE_MS 15000UL

// Latest known amp playback state
extern AmpPlaybackState ampPlayback;

// Set when a status reply differs from what we last saw, so the reporting
// task can push the change to the backend immediately instead of waiting.
extern volatile bool ampPlaybackChanged;

#endif
