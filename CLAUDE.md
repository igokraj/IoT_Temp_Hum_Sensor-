# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# ESP32_MQTT_TempHum_OTA

ESP32-S3 firmware reading an HTU21D temperature/humidity sensor and publishing JSON over
MQTT to a local Mosquitto broker, with OTA firmware updates. Built incrementally as a
learning project.

## Working agreements (important)

- **All code and config comments in English.** Chat/discussion with the user is in Polish.
- **Propose before applying.** Always show the concrete change (diff/snippet) and wait for
  the user's explicit approval before editing any file — including small fixes. Only edit
  directly when the user explicitly says to (e.g. "zrób", "dostosuj", "zaimplementuj").
- The user is learning embedded C / ESP-IDF — explain the *why*, not just the *what*.

## Toolchain & build

- PlatformIO + **ESP-IDF 6.0** framework (not Arduino). Platform `espressif32 7.x`.
- Board: **ESP32-S3-DevKitC-1 N16R8** = 16 MB flash + 8 MB **OPI** PSRAM. (The build header
  prints `8MB Flash` — that is just PlatformIO's board-manifest default for the generic
  N8 variant, *not* a reading of the chip. Ignore it; the authoritative size is in sdkconfig.)
- Partitions (`partitions.csv`): dual OTA (`ota_0`/`ota_1`, 2 MB each), `nvs`, `otadata`,
  `phy_init`, `spiffs` 1 MB. Verified applied via
  `gen_esp32part.py .pio/build/<env>/partitions.bin`.
- **`sdkconfig.defaults`** (tracked; the generated `sdkconfig.<env>` is git-ignored — edit
  the defaults, not the generated file, or changes vanish on regen):
  ```
  CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
  CONFIG_ESPTOOLPY_FLASHSIZE="16MB"
  CONFIG_OTA_ALLOW_HTTP=y
  ```
  First two fix the 2 MB→16 MB mismatch (required for OTA); the third lets `esp_https_ota`
  use plain `http://` (no TLS yet — conscious decision, mirrors the MQTT no-TLS choice).

Commands:
```
pio run              # build  → .pio/build/esp32-s3-devkitc-1/firmware.bin (the OTA app image)
pio run -t upload    # flash over USB
pio device monitor   # serial log (115200)
pio run -t clean     # clean objects
```

Build gotchas learned the hard way:
- **Changes to meta-files (`idf_component.yml`, `sdkconfig.defaults`, `partitions.csv`) are
  ignored by cached builds.** Delete `.pio/build/` to force a full CMake reconfigure — that
  is when the IDF Component Manager downloads deps into `managed_components/` and sdkconfig
  regenerates.
- **Transient `ar.exe: ... .o: No such file or directory`** on Windows (Defender scanning
  fresh object files during parallel builds). Just retry `pio run`.
- **Editor red squiggles ≠ compiler errors.** After adding files/folders or changing
  CMakeLists, build then "PlatformIO: Rebuild IntelliSense Index". But a missing-header
  squiggle *can* be real (see esp-mqtt below) — `pio run` is the oracle.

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
`idf_component.yml` entry. (`esp_https_ota`, `esp_http_client` are still in the core.)

## Architecture

Modular: header = interface / `.c` = implementation, `#pragma once`. Modules live in
subfolders; `src/CMakeLists.txt` uses `GLOB_RECURSE` for sources (new `.c` files compile
automatically) plus explicit `INCLUDE_DIRS . mqtt wifi sensor`. `main.c` includes modules
two ways: bare `#include "wifi.h"` (folder is in `INCLUDE_DIRS`) or path-qualified
`#include "ota/ota.h"` (resolved via the `.` entry). **A new module folder should be added
to `INCLUDE_DIRS`** for the bare-include style; `ota` currently relies on the path-qualified
form instead.

- `src/main.c` — orchestration only: `led_init` → NVS init → `wifi_init_sta()` →
  `mqtt_start()` → `sensor_init()` → `ota_start()` → read loop: log +
  `mqtt_publish_reading()` + toggle `SENSOR_LED` (measurement heartbeat).
- `src/wifi/` — WiFi station. Exposes only `wifi_init_sta()`, which **blocks until first
  connect** (`xEventGroupWaitBits`, no give-up state). Internals: event handler, status
  LED, non-blocking `esp_timer` reconnect backoff (1→2→…→32 s, capped, retries forever).
- `src/mqtt/` — esp-mqtt client. Exposes `mqtt_start()` and
  `mqtt_publish_reading(float t, float h)`. Publishes JSON `{"t":23.45,"h":48.20}` to
  topic `esp32/sensor` (`MQTT_TOPIC` in mqtt.c), QoS 0, no retain. Event handler (on the
  MQTT client task) maintains `volatile bool s_connected` and drives the MQTT status LED;
  publish returns `ESP_ERR_INVALID_STATE` when not connected. **esp-mqtt reconnects on its
  own.** (No subscription yet — publish-only. MQTT-triggered OTA is the next step.)
- `src/ota/` — `esp_https_ota` over **plain HTTP**. Exposes `ota_start(void)` which, for
  now, uses a **hardcoded** `OTA_FIRMWARE_URL` (`http://192.168.1.107:8000/firmware.bin`),
  runs `esp_https_ota()` **blocking**, and `esp_restart()` on success. This is Etap-1
  scaffolding; Etap 2 makes the URL arrive from MQTT and moves the download to its own task.
- `src/sensor/` — HTU21D over I2C (`driver/i2c_master.h`). Addr `0x40`, no-hold commands
  `0xF3`/`0xF5`, 50 ms conversion delay, CRC-8 (poly `0x131`), soft reset `0xFE` at init
  (presence check). `sensor_read(float *t, float *h)` — either pointer may be NULL.
- `src/config.h` — pin map: `SENSOR_LED=GPIO16` (measurement heartbeat), `WIFI_LED_PIN=GPIO5`,
  `MQTT_LED_PIN=GPIO4`, I2C `SDA=GPIO7`, `SCL=GPIO6`. External LEDs. On N16R8 avoid: strapping
  0/3/45/46, OPI-PSRAM 33–37, USB 19/20, UART0 43/44, onboard RGB 38(/48). GPIO3 was rejected
  for the MQTT LED (strapping); GPIO16 chosen for the sensor LED as a known-safe pin.
- `src/secrets.h` — `WIFI_SSID`, `WIFI_PASS`, `MQTT_URI` (`"mqtt://192.168.1.107:1883"`).
  **git-ignored**; `secrets.h.example` is the tracked template. (The OTA URL is deliberately
  *not* in secrets.h — it is throwaway test scaffolding that Etap 2 replaces with MQTT-delivered
  runtime data.)

## OTA — how the Etap-1 test works (plain HTTP, pull)

1. `pio run` builds `firmware.bin` (the app-partition image — exactly what `esp_https_ota`
   flashes; not the bootloader/merged image).
2. Serve it from the PC: `python -m http.server 8000 --directory "<abs>/.pio/build/esp32-s3-devkitc-1"`.
   (Use `--directory` with an absolute path — a second `cd` into the build dir doubles the
   path and yields 404s. `http.server` is a long-running process; "Serving HTTP on ::" =
   ready, not hung. `::ffff:192.168.x.x` in its log = IPv4 reaching it via dual-stack, fine.)
3. Reset the ESP32 → `ota_start()` at boot pulls the image, writes to the passive OTA slot,
   `esp_restart()` into it. Verified on hardware end-to-end.
4. **Reboot loop caveat:** because `ota_start()` runs at *every* boot and there is no version
   check, a running server means boot→download→reboot forever (the sensor loop is never
   reached). **Stop the server (Ctrl+C) right after the first `GET …200`** — the next boot's
   OTA fails to connect and the app proceeds normally. This annoyance is exactly what the
   MQTT trigger (Etap 2) removes: OTA only on demand.

## Local MQTT broker (dev environment)

- Mosquitto 2.1.2 runs as a **Windows service** on the PC (`192.168.1.107`, DHCP without
  reservation — if MQTT/OTA "mysteriously" stops, first check `ipconfig` vs `MQTT_URI` /
  the OTA URL; the ESP32 gets its own DHCP address, seen as `.104`/`.108`).
- Config `C:\Program Files\mosquitto\mosquitto.conf`: plain TCP listener `1883`
  (`allow_anonymous true`), plus a `websockets` listener `9001` for browser clients. It once
  had `allow_anonymous false` + `password_file` which silently blocked clients — now open.
  Editing needs an elevated editor (the running service locks the file); restart with
  `net stop mosquitto && net start mosquitto`.
- Windows Firewall inbound rules: "Mosquitto MQTT" (1883), "Mosquitto MQTT WebSockets" (9001).
  The OTA HTTP server uses port **8000** (allowed via a Python firewall prompt / dual-stack).
- Verification tools: `mosquitto_sub -h 192.168.1.107 -t "esp32/#" -v`; **MQTT Explorer**
  (desktop GUI, plain TCP 1883) is the go-to viewer. `Get-NetTCPConnection -LocalPort 1883`
  shows who is actually connected. IoT MQTT Panel (phone) has only a *Text Input* (publish)
  panel on the free tier — no receive panel. Browser MQTT clients (HiveMQ) over `https://`
  are blocked by **mixed content** (→ `ws://`); use a `file://` page or a desktop app.

## Key technical decisions (already discussed with the user)

- `esp_err_t` return + output pointers: status via `return`, data via `*ptr`.
  `ESP_ERROR_CHECK` (abort/reboot) at top level; `ESP_RETURN_ON_ERROR` inside modules.
- `vTaskDelay` is fine on your own task, but **never** inside an event handler or
  `esp_timer` callback — that blocks the shared loop. Hence the WiFi `esp_timer` backoff and
  the short, non-blocking MQTT event handler. **Corollary for Etap 2:** `esp_https_ota` is
  long/blocking, so the MQTT `MQTT_EVENT_DATA` handler must only capture the URL and signal a
  dedicated OTA task — never run the download in the handler.
- Concurrency mental model: `app_main`'s `while(1)` is just one FreeRTOS task; the esp-mqtt
  client runs on its **own** task and keeps listening even while `app_main` loops. That is
  why an MQTT-triggered OTA can fire mid-run without a reboot or polling.
- MQTT/OTA connections are **asynchronous**: first publish often logs `MQTT publish skipped!`
  before `MQTT_EVENT_CONNECTED`. Expected, not a bug.
- Plain HTTP / no TLS for both MQTT and OTA (LAN learning project); QoS 0 / no retain for
  telemetry. Single JSON topic (`esp32/sensor`); consumers use JsonPath `$.t` / `$.h`.
- Credentials only in `secrets.h` (git-ignored); never in tracked files.

## Status (as of 2026-07-23)

- **WiFi, HTU21D sensor, MQTT: done, merged into `master`** (`WiFi`, `HTU21D`, `MQTT`
  branches merged `--no-ff`). Source tree in module subfolders.
- **Flash 16 MB fix + OTA (Etap 1, plain HTTP, pull): done and verified on hardware** —
  firmware delivered over WiFi, written to `ota_0`, new code ran. Work is on branch **`OTA`**
  (not yet merged; `sdkconfig.defaults` is a new tracked file).
- No git remote configured yet (nothing pushed).

## Next steps

1. **Etap 2 — MQTT-triggered OTA** (the goal): subscribe to `esp32/ota` on
   `MQTT_EVENT_CONNECTED`; on `MQTT_EVENT_DATA` copy the URL payload and signal a dedicated
   **OTA task** (task notification / queue) that runs `esp_https_ota`. Change signature to
   `ota_start(const char *url)`; remove the boot-time `ota_start()`.
2. Optional but removes the reboot loop: **version check** — `esp_https_ota_begin` →
   read `esp_app_desc_t` → skip if same version as running.
3. Clean up Etap-1 scaffolding (boot `ota_start`, hardcoded URL) once Etap 2 works.
4. Move the sensor read loop into a **dedicated FreeRTOS task** (currently gated behind the
   blocking `wifi_init_sta()`).
5. Deferred hardening: TLS (`mqtts://`/`https://` + CA cert + **SNTP** — without time sync the
   cert date check fails, clock starts at 1970), broker password, DHCP reservation for the PC.
6. Optional: browser dashboard over the `9001` websockets listener (local MQTT.js page).

## Known gotchas / open items

- **OPEN BUG in `main.c`:** the sensor-loop `vTaskDelay(pdMS_TO_TICKS(2000))` is currently
  **commented out**, so the loop has no pacing — it floods the broker (publishes many times
  per second) and the error branch can spin hot enough to trip the task watchdog. Restore the
  delay. (Left unfixed at end of session per user's call to wrap up.)
- **Rebuild before serving OTA:** `firmware.bin` does *not* refresh on a `.c` edit — run
  `pio run` first, or you serve a stale image and "the new code doesn't run".
- `wifi_init_sta()` blocks `app_main` until first connect — see Next steps #4.
- `%.2f` formatting: empty temp/hum in logs or JSON ⇒ newlib nano-formatting; enable full
  float formatting in menuconfig.
- MQTT topics are case- and whitespace-sensitive; iOS keyboards add stray capitals/spaces.
  Past "no data" issues were config typos (topic, prefix, wrong port/IP — broker `.107`,
  ESP32 a different DHCP address).
- `config.h` I2C comments were historically swapped — actual wiring is **SDA=GPIO7,
  SCL=GPIO6**. Trust the macro names, not stale comments.
