# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# ESP32_MQTT_TempHum_OTA

ESP32-S3 firmware reading an HTU21D temperature/humidity sensor and publishing JSON over
MQTT to a local Mosquitto broker, with **deep-sleep** duty-cycling and **version-checked OTA**
over plain HTTP. Built incrementally as a learning project (battery-sensor pattern).

## Working agreements (important)

- **All code and config comments in English.** Chat/discussion with the user is in Polish.
- **Propose before applying.** Always show the concrete change (diff/snippet) and wait for
  the user's explicit approval before editing any file — including small fixes. Only edit
  directly when the user explicitly says to (e.g. "zrób", "dostosuj", "zaimplementuj",
  "popraw", "wklej").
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
  CONFIG_APP_PROJECT_VER_FROM_CONFIG=y
  CONFIG_APP_PROJECT_VER="1.0.0"
  ```
  Flash lines fix the 2 MB→16 MB mismatch (required for OTA). `OTA_ALLOW_HTTP` lets
  `esp_https_ota` use plain `http://` (no TLS yet). `APP_PROJECT_VER*` sets the firmware
  version string the OTA version-check compares — **bump it for every new OTA image**.

Commands (PowerShell — note `;` not `&&`, and `Remove-Item -Recurse -Force` not `rm -rf`):
```
pio run              # build  → .pio/build/esp32-s3-devkitc-1/firmware.bin (the OTA app image)
pio run -t upload    # flash over USB
pio device monitor   # serial log (115200)
```

Build gotchas learned the hard way:
- **Changes to meta-files (`idf_component.yml`, `sdkconfig.defaults`, `partitions.csv`) are
  ignored by cached builds.** Delete the generated sdkconfig **and** `.pio/build/` to force a
  full reconfigure — this is required after **every `CONFIG_APP_PROJECT_VER` bump**:
  `Remove-Item .pio\build,sdkconfig.esp32-s3-devkitc-1 -Recurse -Force -EA SilentlyContinue; pio run`
- **Transient `ar.exe: ... .o: No such file or directory`** on Windows (Defender scanning
  fresh object files during parallel builds). Just retry `pio run`.
- **Editor red squiggles ≠ compiler errors** — `pio run` is the oracle. But a missing-header
  squiggle *can* be real (see esp-mqtt below).

## Dependencies (ESP-IDF 6.0 specifics)

**ESP-IDF 6.0 moved esp-mqtt (and e.g. cJSON) out of the core into the ESP Component
Registry.** `#include "mqtt_client.h"` only works because `src/idf_component.yml` declares:

```yaml
dependencies:
  espressif/mqtt: "^1.0.0"
```

Component Manager downloads it into `managed_components/` (git-ignored, as is
`dependencies.lock`). Any future "No such file or directory" on a core-looking `#include`
should first be checked against the IDF 6 migration guide. (`esp_https_ota`,
`esp_http_client`, `esp_app_desc.h`, `esp_wifi.h`, `esp_sleep.h` are still in the core.)

## Architecture — deep-sleep duty cycle

Modular: header = interface / `.c` = implementation, `#pragma once`. Modules in subfolders;
`src/CMakeLists.txt` uses `GLOB_RECURSE` + `INCLUDE_DIRS . mqtt wifi sensor`. `main.c` uses
bare `#include "wifi.h"` (folder in `INCLUDE_DIRS`) or path-qualified `#include "ota/ota.h"`.
**A new module folder should be added to `INCLUDE_DIRS`** for the bare-include style.

**`app_main` is LINEAR, not a loop.** Deep sleep = full CPU reset on wakeup, so `app_main`
re-runs from the top every cycle. The "loop" is the sleep→reset→sleep cycle itself:

```
led_init → NVS init → wifi_init_sta() [blocks until connected] → mqtt_start() → sensor_init()
  → mqtt_wait_for_connection(5000): if OK → sensor_read() + mqtt_publish_reading()
  → ota_check_and_update()          [may reboot into new firmware]
  → mqtt_stop() → wifi_stop()       [clean shutdown, in that order]
  → esp_sleep_enable_timer_wakeup(WAKEUP_TIME) → esp_deep_sleep_start()   [never returns]
```
`WAKEUP_TIME` = `(60ULL * 1000000)` µs (µs, not RTOS ticks — no `pdMS_TO_TICKS`).

- `src/wifi/` — WiFi station. `wifi_init_sta()` **blocks until first connect**
  (`xEventGroupWaitBits`, portMAX_DELAY, retries forever via non-blocking `esp_timer`
  backoff 1→2→…→32 s). `wifi_stop()` sets a `s_stopping` flag (an early-return guard in the
  disconnect handler suppresses the pointless pre-sleep reconnect+log) then `esp_wifi_stop()`
  (releases the AP association → cleaner reconnect after wake).
- `src/mqtt/` — esp-mqtt client. `mqtt_start()`, `mqtt_publish_reading(t,h)` (JSON
  `{"t":..,"h":..}` to topic `esp32/sensor`, QoS 0, no retain), `mqtt_wait_for_connection(ms)`
  (polls `volatile bool s_connected` every 100 ms up to timeout — **needed because deep sleep
  gives only one publish attempt**; the async connect would otherwise be skipped),
  `mqtt_stop()` (`esp_mqtt_client_stop`). Handler drives the MQTT status LED. **Publish-only,
  no subscription.**
- `src/ota/` — `ota_check_and_update()`: the **advanced** `esp_https_ota` flow with a version
  gate. `esp_https_ota_begin` (fetch header only) → `esp_https_ota_get_img_desc` → compare
  `new_app.version` vs `esp_app_get_description()->version` → **same ⇒ `esp_https_ota_abort`
  and return** (cheap, no full download); **newer ⇒ `esp_https_ota_perform` loop →
  `esp_https_ota_finish` → `esp_restart`**. Hardcoded `OTA_FIRMWARE_URL`
  (`http://<PC-ip>:8000/firmware.bin`), plain HTTP. Server-down and same-version both return
  `ESP_OK` (graceful skip → just sleep).
- `src/sensor/` — HTU21D over I2C (`driver/i2c_master.h`). Addr `0x40`, no-hold commands
  `0xF3`/`0xF5`, 50 ms conversion, CRC-8 (poly `0x131`), soft reset `0xFE` at init.
  `sensor_read(float *t, float *h)` — either pointer may be NULL.
- `src/config.h` — pin map: `WIFI_LED_PIN=GPIO5`, `MQTT_LED_PIN=GPIO4`, I2C `SDA=GPIO7`,
  `SCL=GPIO6`. External LEDs. On N16R8 avoid: strapping 0/3/45/46, OPI-PSRAM 33–37, USB 19/20,
  UART0 43/44, onboard RGB 38(/48). GPIO3 rejected for MQTT LED (strapping); GPIO16 is a known
  safe pin (used earlier for a test LED, since removed).
- `src/secrets.h` — `WIFI_SSID`, `WIFI_PASS`, `MQTT_URI` (`"mqtt://<PC-ip>:1883"`).
  **git-ignored**; `secrets.h.example` is the tracked template. (The OTA URL is hardcoded in
  ota.c, not in secrets.h.)

## OTA test workflow (deep sleep + version check)

1. Set `CONFIG_APP_PROJECT_VER` in `sdkconfig.defaults`, clean-rebuild, flash the baseline via
   USB (`pio run -t upload`). Device now runs that version.
2. Bump `CONFIG_APP_PROJECT_VER` (e.g. `"1.0.0"`→`"1.1.0"`), clean-rebuild (**not** USB-flash).
   `firmware.bin` is now the newer image.
3. Serve it: `python -m http.server 8000 --directory "<abs>\.pio\build\esp32-s3-devkitc-1"`.
   (`--directory` with an absolute path — a second `cd` into the build dir doubles the path →
   404. "Serving HTTP on ::" = ready, not hung. `::ffff:192.168.x.x` = IPv4 via dual-stack.)
4. Reset (or wait for the 60 s wakeup). On wakeup the device compares versions:
   `running=X available=Y` → newer ⇒ `New version, downloading...` → `esp_restart`.
5. **No reboot loop** — the version check makes it self-limiting: once updated,
   `running==available` ⇒ `Already up to date — skipping`. **You can leave the server running.**
   (This is the whole payoff of the advanced flow over the simple boot-`ota_start` from before.)

Serving repeated `GET /firmware.bin 200` in the server log does **not** prove a full download —
`esp_https_ota_begin` issues a GET just to read the header, so a version-check-then-abort also
logs a 200. The **serial log** is authoritative (`Already up to date` vs `downloading`).

## Local MQTT broker (dev environment)

- Mosquitto 2.1.2 runs as a **Windows service** on the PC (`C:\Program Files\mosquitto`).
  **DHCP without reservation — the PC's IP drifts** (seen `.107`→`.105` mid-session); the ESP32
  gets its own DHCP address (`.104`/`.106`/`.108`). If MQTT/OTA "mysteriously" stops, **first
  check the PC's `ipconfig` against `MQTT_URI` (secrets.h) and `OTA_FIRMWARE_URL` (ota.c)** —
  this bit us twice.
- Config `mosquitto.conf`: plain TCP listener `1883` (`allow_anonymous true`) + `websockets`
  listener `9001`. Editing needs an elevated editor (service locks the file); restart with
  `net stop mosquitto` / `net start mosquitto`.
- Windows Firewall inbound: "Mosquitto MQTT" (1883), "Mosquitto MQTT WebSockets" (9001),
  and port **8000** for the OTA HTTP server.
- Verification: `mosquitto_sub -h <ip> -t "esp32/#" -v`; **MQTT Explorer** (desktop GUI, TCP
  1883) is the go-to viewer. IoT MQTT Panel (phone) free tier is publish-only. Browser MQTT
  clients (HiveMQ) over `https://` are blocked by **mixed content** (→ `ws://`); use a desktop
  app or a `file://` page.

## Key technical decisions (already discussed with the user)

- **Deep sleep over always-on**, chosen for a practical battery-sensor. Wakeup = full reset, so
  `app_main` is linear (no `while`). This **resolves the deep-sleep-vs-OTA tension**: a sleeping
  device can't listen to MQTT, so OTA is **pull-on-wakeup with a version check**, *not* the
  once-planned MQTT-push. (The MQTT-triggered-OTA idea was dropped.)
- **Version check is mandatory here, not optional** — without it every wakeup re-flashes the
  same image and kills the battery. The advanced `esp_https_ota_begin`/`get_img_desc` flow
  fetches only the header to decide, so a full download happens only for a genuinely newer image.
- **Must wait for the broker before the single publish** (`mqtt_wait_for_connection`) — deep
  sleep gives one shot; the async MQTT connect (~1 s after `mqtt_start`) would otherwise miss it.
- **Clean shutdown before sleep: `mqtt_stop()` then `wifi_stop()`** (higher layer first, since
  MQTT rides on WiFi). Silences the `transport error`/`MQTT error` noise from deep sleep tearing
  the socket down, and releases the AP association.
- `esp_err_t` return + output pointers; `ESP_ERROR_CHECK` at top level, `ESP_RETURN_ON_ERROR`
  in modules. `vTaskDelay` never inside an event handler / `esp_timer` callback.
- Plain HTTP / no TLS for MQTT and OTA (LAN learning project); QoS 0 / no retain; single JSON
  topic `esp32/sensor` (consumers use JsonPath `$.t` / `$.h`). Credentials only in `secrets.h`.

## Status (as of 2026-07-24)

- **WiFi, HTU21D, MQTT: done, merged into `master`** (`WiFi`/`HTU21D`/`MQTT` branches, `--no-ff`).
- **Deep sleep + version-checked HTTP OTA: done, builds clean, verified on hardware** (firmware
  delivered over WiFi, version-gated, deep-sleep cycle working). On branch **`OTA`** (~5 commits
  ahead of `master`, **not yet merged**). Clean shutdown (`mqtt_stop`/`wifi_stop`) added last.
- No git remote configured yet (nothing pushed).

## Next steps

1. **Merge `OTA` → `master`** (`git merge --no-ff OTA`), per the branch-per-feature convention.
2. **TLS hardening** (deferred consciously): `mqtts://` + `https://` OTA + CA cert + **SNTP**
   (without time sync the cert date check fails — clock starts at 1970). Broker password.
3. **Fix the broker IP drift**: DHCP reservation for the PC, or mDNS (`<host>.local`) so the
   hardcoded IPs stop going stale.
4. Investigate the intermittent `sensor: soft reset failed` right after a deep-sleep wakeup
   (I2C lines affected by the "isolate all GPIO pins in sleep" step). Reads still succeed, so
   low priority.

## Known gotchas / open items

- **`WAKEUP_TIME` log format:** `ESP_LOGI(TAG, "Deep sleep for %d s", WAKEUP_TIME / 1000000)` —
  `WAKEUP_TIME` is `unsigned long long`, so `%d` is technically wrong (works by luck for small
  values); should be `%llu`. Build does not warn.
- **Bumping `CONFIG_APP_PROJECT_VER` needs a clean rebuild** (meta-file): delete the generated
  sdkconfig + `.pio/build`, else the version doesn't change and OTA always says "up to date".
- **Rebuild before serving OTA:** `firmware.bin` does *not* refresh on a `.c` edit — `pio run`
  first, or you serve a stale image and "the new code doesn't run".
- **Broker IP drift** (DHCP, no reservation) — see the broker section. Check `ipconfig` vs
  `MQTT_URI` and `OTA_FIRMWARE_URL` first when things "mysteriously" stop.
- **PowerShell ≠ bash:** `&&` is invalid (use `;`); `rm -rf` → `Remove-Item -Recurse -Force`.
- `%.2f` empty in logs/JSON ⇒ newlib nano-formatting; enable full float formatting in menuconfig.
- `config.h` I2C comments were historically swapped — actual wiring is **SDA=GPIO7, SCL=GPIO6**.
  Trust the macro names, not stale comments.
