# ESP32_Embedded_Home
This is an IoT project simulating a full-fledged smart home ecosystem using ESP32 boards, developed in accordance with Chulalongkorn's 2110356 Embedded System class.

## Branches Explanation
- **3D-Models** - Holds project's 3D models for 3D printing (SketchUp and Cura files)
- **Main_lcd** - Holds code for main LCD hub (PlatformIO)
- **Main_mesh** - Secondary LCD which connects Main_lcd to sensor mesh (PlatformIO)
- **Room_Sensors** - Code for room sensors (PlatformIO)
- **Doorbell_lcd** - LCD for doorbell, communicates with Doorbell_Camera via SPI (PlatformIO)
- **Doorbell_Camera** - Code for Xiao ESP32-S3 Sense camera running AI face recognition, communicates with Doorbell_lcd using SPI (ESP-IDF)
## ⚠️ Important Workflow Note
**Each branch contains operational code for a different hardware module.**

- Each branch is **independent** and should **NOT** be merged together
- Do **NOT** merge branches together 😡😡😡
- ใครทำเเตกเเก้เองนะ 🫠

## Branch Usage
- Clone the branch you are assigned to!!!
- Keep the codes off main and in their respective branches :)

## Branch Commands

### View all branches
```bash
git branch -a
```
### Clone a specific branch
```bash
git clone -b <branch-name> <repository-url>
```
### Switch to your assigned branch
```bash
git switch <branch-name>
```
### Check Current Branch
```bash
git branch
```

## Changes 2026-12-01 (branch `Backend-mqtt`)

This branch contains everything below; `Backend-tsdb` and `Backend-voice` are earlier steps of it.

**Hosting moved from Fly.io to Oracle Cloud** at `arduino-888.duckdns.org`.
- Docker Compose stack in `deploy/oracle/` (backend, Caddy, InfluxDB). Setup steps: `deploy/oracle/README.md`.
- Caddy serves plain HTTP (boards have no TLS) and HTTPS (dashboard) on the same domain.
- Fly auto-deploy is now manual only (`.github/workflows/fly-deploy.yml`).
- `.env` must set `FIREBASE_STORAGE_BUCKET=embedded-smart-home-888.firebasestorage.app`. Without it visitor photos fail ("bucket does not exist").
- Caddy has `GODEBUG=http2xconnect=0` (WebSockets over HTTP/1.1 only).

**Time-series DB (InfluxDB)**: every sensor reading is also written to InfluxDB (`config/influx.js`). `GET /devices/:id/sensors/readings` reads 5- or 30-minute averages from it (`"source": "influxdb"`) and falls back to Firestore. Disabled unless `INFLUX_*` env vars are set.

**MQTT sensor ingest**: the backend subscribes to `smarthome/sensors/+` and stores each reading through `processRoomSensorData`, the same path as `POST /devices/sensor-data`. Each message must carry the device's `api_token` and match the topic's device id. Current sensor docs record `received_via: mqtt | http`. Needs Main_lcd firmware from `Main_lcd-mqtt`.

**Voice broadcast**: `POST /devices/:id/voice` (user login) takes a browser recording, converts it to MP3 with ffmpeg (in the Docker image) and queues `amp_play` so the hub speaker plays it. Clips are served at `/api/v1/voice/<id>.mp3` over plain HTTP for 10 minutes.

**Other**: `server.js` exports `app` and only connects services when run directly (tests can import it). `tests/devices.test.js` now loads; 25 of its tests are written for an older API and still fail.
