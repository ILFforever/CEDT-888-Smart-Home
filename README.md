# Door_lock

ESP32 door lock (`dl_001`): servo lock, unlock button, MQTT command notifications, HTTP heartbeat, and commands fetched over HTTP when an MQTT notification arrives.

Build/flash: `pio run -e esp32-doorlock -t upload`.

## Changes 2026-12-01

- Backend URL is `https://arduino-888.duckdns.org/api/v1` (Oracle Cloud), in `src/main_doorlock.cpp`.
- The lock needs Wi-Fi with working internet/DNS. On a Windows mobile hotspot shared from university Wi-Fi it connected but DNS failed.
