# ESP32_MQTT_TempHum_OTA

ESP32-S3 firmware for reading a temperature/humidity sensor and publishing over
MQTT, with OTA firmware updates. Built incrementally as a learning project.

## Working agreements (important)

- **All code and config comments in English.** Chat/discussion with the user is in Polish.
- **Propose before applying.** Always show the concrete change (diff/snippet) and wait for
  the user's explicit approval before editing any file — including small fixes. Only edit
  directly when the user explicitly says to (e.g. "zrób", "dostosuj", "zaimplementuj").
- The user is learning embedded C / ESP-IDF — explain the *why*, not just the *what*.

## Toolchain & hardware

- PlatformIO + **ESP-IDF** framework (not Arduino). Build: `pio run`.
- Board: `esp32-s3-devkitc-1`, 16 MB flash, OPI PSRAM, monitor 115200.
- Partitions (`partitions.csv`): dual OTA (`ota_0`/`ota_1`, 2 MB each), `nvs`, `spiffs` 1 MB.
- `src/CMakeLists.txt` uses `GLOB_RECURSE src/*.*`, so any new `.c` in `src/` is compiled
  automatically — no CMake edits needed when adding a module.
- Pin map lives in `config.h`: `LED_PIN=GPIO5`, I2C `SDA=GPIO7`, `SCL=GPIO6`.
  (Note: on-board LED of the DevKitC is addressable RGB on GPIO38/48; GPIO5 is for an
  external LED.)

## Architecture (modular, header = interface / .c = implementation, `#pragma once`)

- `main.c` — orchestration only: `led_init` -> NVS init -> `wifi_init_sta()` -> `sensor_init()`
  -> read loop every 2 s logging temp/humidity.
- `wifi.c` / `wifi.h` — WiFi station. Exposes only `wifi_init_sta()`. Internals: event handler,
  status LED (on at GOT_IP, off at DISCONNECTED), and a **non-blocking `esp_timer` reconnect
  backoff** (1→2→4→8→16→32 s, capped). **No `WIFI_FAIL_BIT`** — retries forever, so there is
  no give-up state; `wifi_init_sta()` blocks on `xEventGroupWaitBits(CONNECTED_BIT, portMAX_DELAY)`.
- `sensor.c` / `sensor.h` — HTU21D over I2C using the new `driver/i2c_master.h` API.
  Addr `0x40`, no-hold commands `0xF3` (temp) / `0xF5` (humidity), 50 ms conversion delay,
  CRC-8 check (poly `0x131`), soft reset `0xFE` at init (also a presence check).
  Exposes `sensor_init()` and `sensor_read(float *t, float *h)` (either pointer may be NULL).
- `config.h` — board pin map.
- `secrets.h` — `WIFI_SSID` / `WIFI_PASS`. **git-ignored**; `secrets.h.example` is the tracked template.

## Key technical decisions (already discussed with the user)

- `esp_err_t` return type + output pointers: status via `return`, data via `*ptr`. `ESP_ERROR_CHECK`
  (abort/reboot) at top level; `ESP_RETURN_ON_ERROR` (log + propagate) inside modules.
- `vTaskDelay` is fine on your own task (`app_main`, `sensor_read`) but **never** inside an event
  handler or `esp_timer` callback — that blocks the shared system event loop. This is why WiFi
  reconnect uses `esp_timer`, not `vTaskDelay`.
- Credentials only in `secrets.h` (git-ignored); never in tracked files. History verified clean.

## Status (as of this handoff)

- **WiFi: done**, merged into `master` (`--no-ff`).
- **HTU21D sensor: implemented**, committed on branch **`HTU21D`** (current branch, clean tree).
  Not yet merged to `master`.
- Branches: `HTU21D` (current), `WiFi`, `master`. No git remote configured yet (nothing pushed).

## Next steps

1. Build & flash to verify sensor readings on serial (`pio run` — not run this session).
2. **MQTT** (`esp-mqtt`): create `mqtt.c`/`mqtt.h`; replace the `ESP_LOGI` in the read loop with
   `esp_mqtt_client_publish(...)`. Same loop, just publish instead of log.
3. **OTA** (`esp_https_ota`): last, once the app is stable.
4. When adding MQTT, consider moving the sensor read loop into a **dedicated FreeRTOS task** so it
   is not gated behind the blocking `wifi_init_sta()`.

## Known gotchas / open items

- `wifi_init_sta()` blocks `app_main` until the first successful connect, so the sensor read loop
  is unreachable until WiFi is up. Fine for a networked device; annoying for bench-testing the
  sensor without WiFi. A dedicated sensor task fixes this.
- `config.h` I2C comments were historically swapped — actual wiring is **SDA=GPIO7, SCL=GPIO6**.
  Verify physical wiring matches the macro names, not any stale comment.
- `%.2f` in `ESP_LOGI` may print empty depending on the newlib nano-formatting config. If temp/hum
  log blank, enable full float formatting in menuconfig or log `(int)(val*100)`.
