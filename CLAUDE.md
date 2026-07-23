# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# ESP32_MQTT_TempHum_OTA

ESP32-S3 firmware reading an HTU21D temperature/humidity sensor and publishing JSON over
MQTT to a local Mosquitto broker. OTA firmware updates planned. Built incrementally as a
learning project.

## Working agreements (important)

- **All code and config comments in English.** Chat/discussion with the user is in Polish.
- **Propose before applying.** Always show the concrete change (diff/snippet) and wait for
  the user's explicit approval before editing any file — including small fixes. Only edit
  directly when the user explicitly says to (e.g. "zrób", "dostosuj", "zaimplementuj").
- The user is learning embedded C / ESP-IDF — explain the *why*, not just the *what*.

## Toolchain & build

- PlatformIO + **ESP-IDF 6.0** framework (not Arduino). Platform `espressif32 7.x`.
- Board: `esp32-s3-devkitc-1`, 16 MB flash, OPI PSRAM, monitor 115200.
- Partitions (`partitions.csv`): dual OTA (`ota_0`/`ota_1`, 2 MB each), `nvs`, `spiffs` 1 MB.

Commands:
```
pio run              # build
pio run -t upload    # flash
pio device monitor   # serial log
pio run -t clean     # clean objects
```

Build gotchas learned the hard way:
- **Changes to `src/idf_component.yml` (or other CMake meta-files) are ignored by cached
  builds.** Delete `.pio/build/` to force a full CMake reconfigure — that is when the IDF
  Component Manager actually downloads dependencies into `managed_components/`.
- **Transient `ar.exe: ... .o: No such file or directory` failures** happen on Windows
  (Defender scanning fresh object files during parallel builds). Just retry `pio run`.
- **Editor red squiggles ≠ compiler errors.** After adding files/folders or changing
  CMakeLists, run a build and then "PlatformIO: Rebuild IntelliSense Index". But a
  missing-header squiggle *can* be real (see the esp-mqtt case below) — `pio run` is
  the oracle.
- Build prints `Warning! Flash memory size mismatch detected. Expected 16MB, found 2MB!`
  — sdkconfig still says 2 MB while platformio.ini says 16 MB. Harmless for now but
  **must be fixed before OTA work** (OTA partitions need the real 16 MB).

## Dependencies (ESP-IDF 6.0 specifics)

**ESP-IDF 6.0 moved esp-mqtt (and e.g. cJSON) out of the core into the ESP Component
Registry.** `#include "mqtt_client.h"` only works because `src/idf_component.yml` declares:

```yaml
dependencies:
  espressif/mqtt: "^1.0.0"
```

The Component Manager downloads it into `managed_components/` (git-ignored, as is
`dependencies.lock`). Any future "No such file or directory" on a core-looking `#include`
should first be checked against the IDF 6 migration guide — the component may need an
`idf_component.yml` entry.

## Architecture

Modular: header = interface / `.c` = implementation, `#pragma once`. Modules live in
subfolders; `src/CMakeLists.txt` uses `GLOB_RECURSE` for sources (new `.c` files compile
automatically) plus explicit `INCLUDE_DIRS . mqtt wifi sensor` so `#include "wifi.h"`
works from anywhere — **a new module subfolder must be appended to `INCLUDE_DIRS`**.

- `src/main.c` — orchestration only: `led_init` → NVS init → `wifi_init_sta()` →
  `mqtt_start()` → `sensor_init()` → read loop every 2 s: log + `mqtt_publish_reading()`.
- `src/wifi/` — WiFi station. Exposes only `wifi_init_sta()`, which **blocks until first
  connect** (`xEventGroupWaitBits`, no give-up state). Internals: event handler, status
  LED, non-blocking `esp_timer` reconnect backoff (1→2→4→8→16→32 s, capped, retries forever).
- `src/mqtt/` — esp-mqtt client. Exposes `mqtt_start()` and
  `mqtt_publish_reading(float t, float h)`. Publishes JSON `{"t":23.45,"h":48.20}` to
  topic `esp32/sensor` (`MQTT_TOPIC` in mqtt.c), QoS 0, no retain. Event handler (runs on
  the MQTT client task) maintains a `volatile bool s_connected` flag and drives the MQTT
  status LED; publish returns `ESP_ERR_INVALID_STATE` when not connected.
  **esp-mqtt reconnects on its own** — no custom backoff, unlike WiFi.
- `src/sensor/` — HTU21D over I2C using the new `driver/i2c_master.h` API.
  Addr `0x40`, no-hold commands `0xF3` (temp) / `0xF5` (humidity), 50 ms conversion delay,
  CRC-8 check (poly `0x131`), soft reset `0xFE` at init (also a presence check).
  Exposes `sensor_init()` and `sensor_read(float *t, float *h)` (either pointer may be NULL).
- `src/config.h` — board pin map: `WIFI_LED_PIN=GPIO5`, `MQTT_LED_PIN=GPIO4`, I2C
  `SDA=GPIO7`, `SCL=GPIO6`. External LEDs (on-board RGB is GPIO38/48). GPIO3 was rejected
  for the MQTT LED because it is a strapping pin on ESP32-S3.
- `src/secrets.h` — `WIFI_SSID`, `WIFI_PASS`, `MQTT_URI` (e.g.
  `"mqtt://192.168.1.107:1883"`). **git-ignored**; `secrets.h.example` is the tracked template.

## Local MQTT broker (dev environment)

- Mosquitto 2.1.2 runs as a **Windows service** on the user's PC (`192.168.1.107`, DHCP
  without reservation — if MQTT "mysteriously" stops, first check `ipconfig` vs `MQTT_URI`).
- Config: `C:\Program Files\mosquitto\mosquitto.conf` — plain TCP listener `1883`
  (`allow_anonymous true`; conscious decision: no TLS/password yet) and a `websockets`
  listener `9001` for browser clients. Editing that file needs an elevated editor; restart
  the service afterwards (`net stop mosquitto && net start mosquitto`).
- Windows Firewall has inbound rules "Mosquitto MQTT" (1883) and
  "Mosquitto MQTT WebSockets" (9001).
- Verification tools: `mosquitto_sub -h 192.168.1.107 -t "esp32/#" -v` (CLI),
  MQTT Explorer (desktop GUI, plain TCP 1883). Browser clients like HiveMQ's websocket
  client are blocked by **mixed content** (https page → `ws://`) — use a local `file://`
  page or a desktop app instead.

## Key technical decisions (already discussed with the user)

- `esp_err_t` return type + output pointers: status via `return`, data via `*ptr`.
  `ESP_ERROR_CHECK` (abort/reboot) at top level; `ESP_RETURN_ON_ERROR` (log + propagate)
  inside modules.
- `vTaskDelay` is fine on your own task, but **never** inside an event handler or
  `esp_timer` callback — that blocks the shared event loop. Hence the WiFi `esp_timer`
  backoff and the short, non-blocking MQTT event handler.
- MQTT connection is **asynchronous**: `mqtt_start()` returns immediately, so the first
  sensor publish typically logs `MQTT publish skipped!` before `MQTT_EVENT_CONNECTED`
  arrives — expected behaviour, not a bug.
- QoS 0 / no retain for telemetry: a lost sample is replaced 2 s later.
- Single JSON topic (`esp32/sensor`) instead of one topic per value — consumers extract
  fields via JsonPath (`$.t`, `$.h`).
- Credentials only in `secrets.h` (git-ignored); never in tracked files. History verified clean.

## Status (as of 2026-07-23)

- **WiFi, HTU21D sensor, MQTT: done, merged into `master`** (feature branches `WiFi`,
  `HTU21D`, `MQTT` merged `--no-ff`). Source tree restructured into module subfolders.
- End-to-end verified on hardware: sensor → ESP32 → broker → MQTT Explorer / mosquitto_sub.
- No git remote configured yet (nothing pushed).

## Next steps

1. Move the sensor read loop into a **dedicated FreeRTOS task** (currently unreachable
   until the blocking `wifi_init_sta()` returns; annoying for benching without WiFi).
2. Fix sdkconfig flash size (2 MB → 16 MB) — prerequisite for OTA.
3. **OTA** (`esp_https_ota`).
4. Optional hardening, deferred consciously: TLS (`mqtts://` + own CA cert + SNTP time
   sync — without SNTP the cert date check fails, clock starts at 1970), broker password,
   DHCP reservation for the broker PC.
5. Optional: browser dashboard over the websockets listener (local MQTT.js page).

## Known gotchas / open items

- `wifi_init_sta()` blocks `app_main` until the first successful connect — see Next steps #1.
- `%.2f` formatting: if temp/hum logs or the JSON payload ever print empty, newlib
  nano-formatting is the suspect (enable full float formatting in menuconfig).
- MQTT topics are case- and whitespace-sensitive; phone/web client "no data" issues were
  repeatedly config typos (topic, prefix, wrong port, wrong IP — the broker is `.107`,
  the ESP32 itself gets a different DHCP address, e.g. `.108`).
- `config.h` I2C comments were historically swapped — actual wiring is **SDA=GPIO7,
  SCL=GPIO6**. Verify physical wiring matches the macro names, not any stale comment.
