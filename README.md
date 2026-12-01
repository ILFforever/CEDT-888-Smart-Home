# ESP32_Embbeded_Home
This is a IoT project simulating a full fledged smart home ecosystem using ESP32 boards, developed in according to  Chulalongkorn's 2110356 Embedded System class.

## Changes 2026-12-01 (branch `Main_lcd-mqtt`)

- Backend URL is `http://arduino-888.duckdns.org` (Oracle Cloud) in `src/main.cpp`.
- Sensor readings (hub DHT11/PMS5003 and room sensors via the mesh) are published to MQTT topic `smarthome/sensors/<device_id>` with the device token in the message. The HTTP POST to `/sensor-data` is used only if MQTT is down. MQTT buffer raised to 1024 bytes.
- Needs backend `Backend-mqtt` (subscriber). Serial log shows `[MeshData] ... published via MQTT`.
- Known gaps: `hub_alert` ("Send a message") is only logged, not drawn on the LCD; `mic_start`/`mic_stop` are not handled.
