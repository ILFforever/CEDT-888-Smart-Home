# ESP32 Smart Door Lock System

## Overview

This project implements a smart door lock system using ESP32 with remote control capabilities via MQTT and backend server integration. The system features a servo motor for physical lock control and buzzer for audio feedback.

## Features

- **Remote Lock/Unlock Control**: Control the door lock via MQTT commands
- **Manual Toggle Button**: Physical button that switches between locked and unlocked, and tells the backend
- **Backend Integration**: Fetches commands from a REST API backend server
- **Audio Feedback**: Buzzer provides different tones for locked/unlocked/error states
- **Status Reporting**: Sends lock state to the backend over HTTP after every lock/unlock
- **WiFi Connectivity**: Connects to local WiFi network
- **Auto-Reconnect**: Automatically reconnects to WiFi and MQTT if connection is lost
- **Periodic Heartbeat**: Sends a heartbeat to the backend every 2 minutes

## Hardware Requirements

### Components

- **ESP32-DevKitC** or **ESP32-S3-DevKitC**
- **SG90 Servo Motor** (or similar 180° servo)
- **Passive Buzzer** (for audio feedback)
- **Green LED** (unlocked indicator) and **Yellow LED** (locked indicator), each with a resistor
- **5V Power Supply** (capable of powering ESP32 + servo)
- **Jumper Wires**
- **Breadboard** (for prototyping)

### Wiring Diagram

```
ESP32          Component
-----          ---------
GPIO 12   -->  Servo Signal (Orange/Yellow wire)
5V        -->  Servo VCC (Red wire)
GND       -->  Servo GND (Brown/Black wire)

GPIO 14   -->  Buzzer Positive (+)
GND       -->  Buzzer Negative (-)

GPIO 25   -->  Green LED (unlocked)
GPIO 26   -->  Yellow LED (locked)

GPIO 13   -->  Button (one side)
3.3V      -->  Button (other side)
              (Pin is plain INPUT, read as pressed when HIGH -
               add an external pull-down resistor, e.g. 10k to GND)
```

**Important Notes:**
- Ensure the servo is powered from a stable 5V source
- For high-torque servos, use an external power supply with common ground
- Add a 100µF capacitor across servo power lines to reduce noise

## Software Configuration

### 1. Device Identification

Edit [src/main_doorlock.cpp](src/main_doorlock.cpp):

```cpp
#define DEVICE_ID "dl_001"           // Unique device ID
#define DEVICE_TYPE "actuator"       // Device type
#define LOCATION_NAME "Front Door"   // Human-readable location
```

### 2. WiFi Configuration

```cpp
const char* WIFI_SSID = "Your_WiFi_SSID";
const char* WIFI_PASSWORD = "Your_WiFi_Password";
```

### 3. Backend Server Configuration

```cpp
const char* BACKEND_URL = "http://your-backend-server.com/api/commands";
const char* DEVICE_API_TOKEN = "your_secure_api_token_here";
```

### 4. MQTT Configuration

Edit [src/doorlock_mqtt.cpp](src/doorlock_mqtt.cpp) if needed:

```cpp
const char* MQTT_SERVER = "broker.hivemq.com";  // Change to your broker
const int MQTT_PORT = 1883;
```

### 5. Servo Calibration

Adjust servo positions in [src/main_doorlock.cpp](src/main_doorlock.cpp):

```cpp
#define SERVO_LOCKED_POS    0    // Locked position (0°)
#define SERVO_UNLOCKED_POS  180  // Unlocked position (180°)
```

Test and adjust these values to match your physical lock mechanism.

## Building and Uploading

### Using PlatformIO

1. **Install PlatformIO** in VS Code or use PlatformIO CLI

2. **Build the project:**
   ```bash
   pio run -e esp32-doorlock
   ```

3. **Upload to ESP32:**
   ```bash
   pio run -e esp32-doorlock --target upload
   ```

4. **Monitor serial output:**
   ```bash
   pio device monitor -e esp32-doorlock
   ```

### Dependencies

The following libraries are automatically installed by PlatformIO:

- **ArduinoJson** (^7.4.2) - JSON parsing and serialization
- **PubSubClient** (^2.8) - MQTT client library
- **ESP32Servo** (^3.0.5) - Servo motor control for ESP32

## MQTT Topics

### Subscribe Topics

- `smarthome/device/{DEVICE_ID}/command` - Receives command notifications

### Publish Topics

None. Lock state is sent to the backend over HTTP (see below). The topic
`smarthome/doorlock/status` is defined in code but nothing is published to it.

### MQTT Message Format

**Command Notification (Received):**
```json
{
  "fetch_commands": true,
  "device_id": "dl_001",
  "command_id": "cmd_12345",
  "action": "unlock"
}
```

**Lock State Update (Sent to Backend after every lock/unlock):**
```http
POST /api/v1/devices/dl_001/lock/state
Authorization: Bearer {your_token_here}

{
  "lock_state": "unlocked",
  "last_action": "unlock",
  "manual_trigger": true
}
```
`manual_trigger` is `true` when the physical button was used, `false` for remote commands.

## Backend API Integration

### Command Fetch Endpoint

**Request:**
```http
POST /api/v1/devices/commands/pending
Content-Type: application/json
Authorization: Bearer {your_token_here}

{
  "device_id": "dl_001"
}
```

**Expected Response:**
```json
{
  "commands": [
    {
      "id": "cmd_12345",
      "action": "unlock",
      "timestamp": "2025-12-06T10:30:00Z"
    }
  ]
}
```

**Note:** This follows the same pattern as the doorbell device - POST request with Bearer token authentication.

### Other Endpoints Used

- `POST /api/v1/devices/commands/ack` - Confirms a command was carried out
- `POST /api/v1/devices/{DEVICE_ID}/lock/state` - Reports the new lock state
- `POST /api/v1/devices/heartbeat` - Heartbeat on startup and every 2 minutes

### Supported Actions

- `lock` or `LOCK` - Lock the door
- `unlock` or `UNLOCK` - Unlock the door
- `status` or `STATUS` - Report current status

## Audio Feedback

The buzzer provides different tones for different events:

- **Locked**: Two short high-pitched beeps (2000 Hz)
- **Unlocked (Remote)**: One long low-pitched beep (1000 Hz)
- **Locked (Manual Button)**: The locked tone played twice
- **Unlocked (Manual Button)**: The unlocked tone played twice
- **Error**: Three short low-pitched beeps (500 Hz)

## LED Indicators

- **Yellow LED on**: Door is locked
- **Green LED on**: Door is unlocked
- Green LED blinks as feedback:
  - **WiFi Connecting**: one blink every ~0.5s
  - **WiFi Connected**: 3 quick blinks
  - **Remote Lock / Unlock**: 2 blinks / 3 blinks
  - **Manual Button (lock or unlock)**: 5 blinks

## Operation Flow

1. **Startup**:
   - Initialize pins, servo, WiFi
   - Connect to MQTT broker
   - Set initial state to LOCKED (security default)

2. **Main Loop**:
   - Process MQTT messages
   - Check the physical button
   - Send heartbeat every 2 minutes
   - Check WiFi connection status

3. **Command Execution**:
   - **Remote**: Receive MQTT notification → Fetch from backend → Execute → Acknowledge → Send lock state
   - **Manual**: Button press → Toggle lock/unlock → Send lock state (manual_trigger = true)
   - Provide audio/visual feedback for all actions
   - Commands are only fetched when an MQTT notification arrives (no polling)

## Troubleshooting

### Servo doesn't move

- Check power supply (servo needs sufficient current)
- Verify wiring connections
- Adjust `SERVO_LOCKED_POS` and `SERVO_UNLOCKED_POS` values
- Test servo separately with example code

### MQTT not connecting

- Verify MQTT broker address and port
- Check WiFi connection
- Ensure firewall allows MQTT port (1883)
- Try public broker first (broker.hivemq.com)

### WiFi connection fails

- Double-check SSID and password
- Ensure 2.4GHz WiFi (ESP32 doesn't support 5GHz)
- Check signal strength
- Increase `WIFI_CONNECT_TIMEOUT` if needed

### Commands not received

- Verify backend API URL is correct
- Check API token authentication
- Monitor serial output for HTTP errors
- Test API endpoint with curl/Postman first

### Button not working

- Check wiring (GPIO 13 to one side, 3.3V to other side, pull-down resistor to GND)
- Verify button is momentary switch (not latching)
- Check serial monitor for button press messages
- Test with multimeter in continuity mode
- Debounce delay is 500ms (don't press too rapidly)

## Security Considerations

1. **Change default API token** - Never use the example token in production
2. **Use HTTPS** for backend communication when possible
3. **Secure MQTT** with authentication (username/password or certificates)
4. **Network Security** - Use WPA2/WPA3 for WiFi
5. **Physical Security** - Ensure servo mechanism is tamper-resistant
6. **Fail-safe Mode** - Door defaults to LOCKED on startup

## Future Enhancements

- [ ] Add fingerprint sensor integration
- [ ] Implement keypad/PIN entry
- [ ] Battery backup for power outages
- [ ] Door open/close sensor integration
- [ ] Web interface for configuration
- [ ] OTA (Over-The-Air) firmware updates
- [ ] Access log with timestamp recording
- [ ] Multi-user access control
- [ ] Auto-lock timer feature

## File Structure

```
Doorlock/
├── src/
│   ├── main_doorlock.cpp      # Main application code
│   ├── doorlock_mqtt.h        # MQTT header file
│   ├── doorlock_mqtt.cpp      # MQTT implementation
│   └── heartbeat.h            # Heartbeat interface
├── platformio.ini             # PlatformIO configuration
└── README_DOORLOCK.md         # This file
```

## License

This project is open-source. Feel free to modify and adapt for your needs.

## Support

For issues or questions:
1. Check serial monitor output for error messages
2. Verify all configuration settings
3. Test individual components separately
4. Review wiring connections

---

**⚠️ Safety Warning**: This is a prototype system for educational purposes. For production use in critical security applications, implement additional safety measures, redundancy, and professional security audits.
