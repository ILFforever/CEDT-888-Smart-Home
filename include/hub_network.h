#ifndef HUB_NETWORK_H
#define HUB_NETWORK_H

#include <Arduino.h>
#include <ArduinoJson.h>

// Device status structure
struct DeviceStatus {
  bool online;
  String last_seen;
  unsigned long last_heartbeat_ms;
  int wifi_rssi;
  int free_heap;
  bool data_valid;
  // From the Backend's doorbell status document
  long long last_heartbeat_epoch; // UTC seconds of the doorbell's last heartbeat (0 = unknown)
  unsigned long uptime_ms;
  char ip_address[20];
  bool camera_active;
  bool mic_active;
};

// Initialize heartbeat module (WiFi must already be connected)
void initHeartbeat(const char* serverUrl, const char* deviceId,
                   const char* deviceType, const char* apiToken,
                   const char* doorbellId);

// Send hub's own heartbeat
void sendHubHeartbeat();

// Check if doorbell is online
DeviceStatus checkDoorbellStatus();

// Note: Doorbell ring detection now uses MQTT (see mqtt_client.h)
// Polling functions removed to avoid API rate limits

// Get last heartbeat status
bool getLastHeartbeatSuccess();

// Send log/error to backend
void sendLogToBackend(const char* level, const char* message, const char* data = nullptr);


// Fetch and execute pending commands from backend (MQTT triggered)
void fetchAndExecuteCommands();

// Flag to indicate pending commands need to be fetched (non-blocking)
extern volatile bool hasPendingCommands;

// Process pending commands (call from main loop, non-blocking check)
void processPendingCommands();

// Acknowledge command execution to backend
void acknowledgeCommand(String commandId, bool success, String action);

// Execute a command
bool executeCommand(String action, JsonObject params);

// Send mesh sensor data to backend
void sendMeshSensorData(const char* jsonData);

// Send Main_mesh local sensor data to backend
void sendMainMeshLocalData(const char* jsonData);

// Report the amp's current playback state to the backend so the dashboard
// can show what is actually playing rather than what was last commanded.
void sendAmpStatusToBackend();

// Structure for alert data
struct Alert {
  char message[100];
  char level[20];  // "error", "warning", "info"
  char timestamp[30];
  bool valid;
};

// Fetch recent alerts for home screen (limit 5)
bool fetchHomeAlerts(Alert* alerts, int maxAlerts);

// Structure for sensor data
struct SensorData {
  // Device info
  char device_id[20];
  char device_type[20];
  char forwarded_by[20];

  // Sensor readings
  float temperature;
  float humidity;
  float gas_level;   // raw, uncalibrated sensor count (not shown in the UI)
  float co_ppm;      // carbon monoxide in ppm (what the Frontend shows); NAN if the sensor has none
  float light_lux;
  float battery_voltage;
  int battery_percent;
  int boot_count;

  // Metadata
  char last_updated[30];
  char timestamp[30];
  bool alert;
  bool averaged;
  int sample_count;

  // Status
  bool valid;
};

// Fetch sensor data for a specific sensor device
bool fetchSensorData(const char* deviceId, SensorData* sensorData);

// ============================================================================
// Camera Control Functions
// ============================================================================

// Send command to doorbell camera (camera_start, camera_stop, start_preview)
bool sendCameraCommand(const char* deviceId, const char* action, uint32_t timeoutMs = 10000);
const char* getBackendUrl();
const char* getHubApiToken();

// Fetch camera snapshot from backend
// Returns: true if successful, false otherwise
// imageData: buffer to store JPEG data (caller must provide buffer)
// maxSize: maximum size of buffer
// actualSize: actual size of received JPEG data
bool fetchCameraSnapshot(const char* deviceId, uint8_t* imageData, size_t maxSize, size_t* actualSize);

// ============================================================================
// Door Lock Control Functions
// ============================================================================

// Send lock command to door lock device
// Returns: true if successful, false otherwise
bool sendLockCommand(const char* deviceId);

// Send unlock command to door lock device
// duration: optional auto-lock duration in seconds (0 = no auto-lock)
// Returns: true if successful, false otherwise
bool sendUnlockCommand(const char* deviceId, int duration = 0);

#endif
