# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# ESP32_MQTT_TempHum_OTA

ESP32-S3 firmware reading an HTU21D temperature/humidity sensor and publishing JSON over
MQTT to a local Mosquitto broker, with **deep-sleep** duty-cycling and **version-checked,
rollback-protected OTA** over plain HTTP. Built incrementally as a learning project
(battery-sensor pattern).

## Working agreements (important)

- **All code and config comments in English.** Chat/discussion with the user is in Polish.
- **Propose before applying.** Always show the concrete change (diff/snippet) and wait for
  the user's explicit approval before editing any file — including small fixes. Only edit
  directly when the user explicitly says to (e.g. "zrób", "dostosuj", "zaimplementuj",
  "popraw", "wklej", "zaktualizuj").
- The user is learning embedded C / ESP-IDF — explain the *why*, not just the *what*.
- **Never rewrite already-merged git history** (no `rebase -i` on `master`) just to "clean
  up" an old commit — prefer a new fix commit. The user has been burned by an interactive
  rebase before; treat that tool as last-resort only, and only on an unmerged branch.

## Toolchain & build

- PlatformIO + **ESP-IDF 6.0** framework (not Arduino). Platform `espressif32 7.x`.
- Board: **ESP32-S3-DevKitC-1 N16R8** = 16 MB flash + 8 MB **OPI** PSRAM. (The build header
  prints `8MB Flash` — that is just PlatformIO's board-manifest default for the generic
  N8 variant, *not* a reading of the chip. Ignore it; the authoritative size is in sdkconfig.)
- Partitions (`partitions.csv`): dual OTA (`ota_0`/`ota_1`, 2 MB each), `nvs`, `otadata`,
  `phy_init`, `spiffs` 1 MB.
- **`sdkconfig.defaults`** (tracked; the generated `sdkconfig.<env>` is git-ignored — edit
  the defaults, not the generated file, or changes vanish on regen):
  ```
  CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
  CONFIG_ESPTOOLPY_FLASHSIZE="16MB"
  CONFIG_OTA_ALLOW_HTTP=y
  CONFIG_APP_PROJECT_VER_FROM_CONFIG=y
  CONFIG_APP_PROJECT_VER="1.0.0"
  CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
  ```
  Flash lines fix the 2 MB→16 MB mismatch (required for OTA). `OTA_ALLOW_HTTP` lets
  `esp_https_ota` use plain `http://` (no TLS yet). `APP_PROJECT_VER*` sets the firmware
  version string the OTA version-check compares — **bump it for every new OTA image**.
  `BOOTLOADER_APP_ROLLBACK_ENABLE` turns on the bootloader-level rollback state machine
  (see "OTA rollback safety" below) — **this is a bootloader option**, so enabling/changing
  it requires a full clean rebuild **and a USB flash**, not just an OTA push (OTA never
  touches the bootloader partition).

Commands (PowerShell — note `;` not `&&`, and `Remove-Item -Recurse -Force` not `rm -rf`):
```
pio run              # build  → .pio/build/esp32-s3-devkitc-1/firmware.bin (the OTA app image)
pio run -t upload    # flash over USB (bootloader + app + partition table)
pio device monitor   # serial log (115200)
```

Build gotchas learned the hard way:
- **Changes to meta-files (`idf_component.yml`, `sdkconfig.defaults`, `partitions.csv`) are
  ignored by cached builds.** Delete the generated sdkconfig **and** `.pio/build/` to force a
  full reconfigure — this is required after **every `CONFIG_APP_PROJECT_VER` bump** and
  after any other sdkconfig.defaults edit:
  `Remove-Item .pio\build,sdkconfig.esp32-s3-devkitc-1 -Recurse -Force -EA SilentlyContinue; pio run`
- **Transient `ar.exe: ... .o: No such file or directory`** on Windows (Defender scanning
  fresh object files during parallel builds). Just retry `pio run`.
- **Editor red squiggles ≠ compiler errors** — `pio run` is the oracle. But a missing-header
  squiggle *can* be real (see esp-mqtt below).
- **`sdkconfig.defaults` reflects only the *next build*, not what is actually on the chip.**
  Changing `CONFIG_APP_PROJECT_VER` and never running `pio run -t upload` (or a successful
  OTA) leaves the device running whatever was flashed last. When in doubt, trust the
  `App version:` line in the serial boot log, never the config file.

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
`esp_http_client`, `esp_ota_ops.h`, `nvs.h`, `esp_app_desc.h`, `esp_wifi.h`, `esp_sleep.h`
are still in the core.)

## Architecture — deep-sleep duty cycle

Modular: header = interface / `.c` = implementation, `#pragma once`. Modules in subfolders;
`src/CMakeLists.txt` uses `GLOB_RECURSE` + `INCLUDE_DIRS . mqtt wifi sensor`. `main.c` uses
bare `#include "wifi.h"` (folder in `INCLUDE_DIRS`) or path-qualified `#include "ota/ota.h"`.
**A new module folder should be added to `INCLUDE_DIRS`** for the bare-include style.

**`app_main` is LINEAR, not a loop.** Deep sleep = full CPU reset on wakeup, so `app_main`
re-runs from the top every cycle. The "loop" is the sleep→reset→sleep cycle itself:

```
led_init → NVS init → wifi_init_sta() [blocks until connected] → mqtt_start() → sensor_init()
  → sensor_read() [independent of MQTT — see "diagnostic must not depend on MQTT" below]
  → if MQTT connected AND sensor_ok: mqtt_publish_reading()
  → ota_confirm_or_rollback(sensor_ok)     [may return OTA_DIAGNOSTIC_FAILED — does NOT reboot itself]
  → ota_check_and_update()                 [may find a newer version and download it]
  → mqtt_stop() → wifi_stop()              [clean shutdown, ALWAYS, before either reboot path below]
  → if diag == FAILED:        ota_rollback_and_reboot()   [never returns]
  → if ota_result == READY:   esp_restart()               [never returns]
  → esp_sleep_enable_timer_wakeup(WAKEUP_TIME) → esp_deep_sleep_start()   [never returns]
```
`WAKEUP_TIME` = `(15ULL * 1000000)` µs (µs, not RTOS ticks — no `pdMS_TO_TICKS`).

**Golden rule learned twice the hard way:** *any* function that can trigger a reset
(`esp_restart`, `esp_ota_mark_app_invalid_rollback_and_reboot`, `esp_deep_sleep_start`)
**never returns** — code after it in that call simply never executes, no exception, no
skip-logic involved. Such a function must therefore never be the one deciding *when* to
reset; it should only be invoked by `main.c`, and only *after* `mqtt_stop()`/`wifi_stop()`
have run. Both `ota_check_and_update()` (returns an enum, doesn't call `esp_restart` itself)
and `ota_confirm_or_rollback()` (returns an enum, doesn't call the rollback-reboot itself)
follow this pattern for exactly this reason — the first version of the rollback path called
`esp_ota_mark_app_invalid_rollback_and_reboot()` directly and reintroduced the exact
"MQTT torn down mid-connection" log noise (`tcp_read error`, `MQTT error`,
`wifi: disconnected, retry`) that the first fix (for `esp_restart`) had already eliminated.

**Diagnostic must not depend on MQTT.** `sensor_ok` is computed from `sensor_read()` alone,
*before* the MQTT-connected check — a broker outage (e.g. restarting Mosquitto on the dev
PC) must never be able to trigger a false-positive OTA rollback of an otherwise-healthy
firmware image. `ota_confirm_or_rollback()` itself takes a plain `bool` and knows nothing
about sensors/WiFi/MQTT — `main.c` decides what "healthy" means and passes the verdict in.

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
- `src/ota/` — two independent responsibilities, both hardcoded to
  `OTA_FIRMWARE_URL` (`http://<PC-ip>:8000/firmware.bin`), plain HTTP:
  - `ota_check_and_update()` — the **advanced** `esp_https_ota` flow with a version gate
    *and* a persistent per-version blacklist (see "OTA rollback safety" below).
    `esp_https_ota_begin` (fetch header only) → `esp_https_ota_get_img_desc` → **blacklist
    check** (skip if this exact version previously failed diagnostics) → compare
    `new_app.version` vs `esp_app_get_description()->version` → same ⇒ `abort` + skip
    (cheap, no full download); newer ⇒ `esp_https_ota_perform` loop → `esp_https_ota_finish`
    → returns `OTA_RESULT_UPDATE_READY` (does **not** call `esp_restart` itself — see golden
    rule above). Server-down, same-version, and blacklisted-version all return
    `OTA_RESULT_NO_UPDATE` (graceful skip → just sleep).
  - `ota_confirm_or_rollback(bool diagnostic_is_ok)` — **OTA rollback safety net**, see
    dedicated section below.
- `src/sensor/` — HTU21D over I2C (`driver/i2c_master.h`). Addr `0x40`, no-hold commands
  `0xF3`/`0xF5`, 50 ms conversion, CRC-8 (poly `0x131`), soft reset `0xFE` at init.
  `sensor_read(float *t, float *h)` — either pointer may be NULL. **Intermittent
  post-deep-sleep I2C hiccup, mitigated:** a `5 ms` settle delay after bus/device setup
  (GPIO pull-ups need a moment to charge back up after "isolate all GPIO pins in sleep") plus
  one retry (another 5 ms + retransmit) on the initial soft-reset command. Verified on
  hardware: first attempt still fails on most (not all) deep-sleep wakes, but the retry
  always catches it — zero hard failures observed across many cycles. A plain power-on/USB
  reset never shows the symptom at all (supports the GPIO-isolation theory).
- `src/config.h` — pin map: `WIFI_LED_PIN=GPIO5`, `MQTT_LED_PIN=GPIO4`, I2C `SDA=GPIO7`,
  `SCL=GPIO6`. External LEDs. On N16R8 avoid: strapping 0/3/45/46, OPI-PSRAM 33–37, USB 19/20,
  UART0 43/44, onboard RGB 38(/48). GPIO3 rejected for MQTT LED (strapping); GPIO16/17/18 are
  known-safe free pins (17/18 doubled as deliberately-*wrong* I2C pins for rollback testing —
  **make sure these are back to 6/7 before any real flash**, see gotchas).
- `src/secrets.h` — `WIFI_SSID`, `WIFI_PASS`, `MQTT_URI` (`"mqtt://<PC-ip>:1883"`).
  **git-ignored**; `secrets.h.example` is the tracked template. (The OTA URL is hardcoded in
  ota.c, not in secrets.h.)

## OTA rollback safety (bootloader-level, ESP-IDF built-in)

**Mental model:** when `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, an OTA-delivered image
boots in a `PENDING_VERIFY` state. The app must explicitly confirm it's healthy
(`esp_ota_mark_app_valid_cancel_rollback()`) or the bootloader will revert to the previous
image on the next boot. We go further and revert **immediately** on failure
(`esp_ota_mark_app_invalid_rollback_and_reboot()`) rather than waiting for a future crash.

**Non-obvious mechanic, cost real debugging time:** `PENDING_VERIFY` is set by the
*bootloader*, and only when it finds `otadata` state `ESP_OTA_IMG_NEW` for the selected
slot — a state written **only** by `esp_ota_set_boot_partition()`, called internally by
`esp_https_ota_finish()` during a *real OTA update*. **A plain USB flash
(`pio run -t upload`) never touches `otadata`**, so a USB-flashed image is never
`PENDING_VERIFY` and `ota_confirm_or_rollback()` silently no-ops on it (both branches
skipped — this is correct, not a bug). Only genuinely OTA-delivered images go through the
confirm/rollback dance. (Source-verified against
`components/bootloader_support/src/bootloader_utility.c` in the installed ESP-IDF.)

**Per-version blacklist (NVS) prevents an infinite retry loop.** Without it: a firmware bug
doesn't fix itself with time, so a good baseline would re-download and re-fail the *same*
broken version forever on every wake (real battery/bandwidth cost). `ota.c` stores the
failed version string under NVS namespace `"ota"`, key `"bad_ver"` (survives deep sleep —
plain globals don't; chosen over `RTC_DATA_ATTR` because it also survives full power loss).
Comparison is by **exact string match** — pushing a genuinely new version number always gets
a fresh chance; re-pushing the *same* broken version number stays blacklisted until you bump
the version or the device is otherwise reset. To clear early: bump the version, or manually
erase the NVS key (no helper for this exists yet).

**Verified end-to-end on hardware**, several full cycles: bad I2C pins (GPIO17/18, nothing
connected) → `sensor_read()` fails → diagnostics fail → blacklist written → clean
`mqtt_stop`/`wifi_stop` (no transport-error log noise) → `ota_rollback_and_reboot()` →
bootloader reverts to the other (untouched) partition → confirmed by the `App version:` line
reverting → subsequent wakes correctly skip re-downloading the blacklisted version
(`"Version X previously failed diagnostics — skipping"`), settling into stable operation.

**Testing recipe** (mirrors the normal OTA test workflow):
1. Confirm rollback is actually active: `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` in
   sdkconfig.defaults, then a **clean rebuild + USB flash** (not OTA — bootloader only
   updates via USB). Verify the bootloader's own `compile time` line in the serial log
   actually changed vs. the previous flash.
2. This becomes the confirmed-good baseline. Note its `App version:`.
3. Break something real for the test (e.g. `config.h` I2C pins → GPIO17/18, nothing wired
   there) and bump `CONFIG_APP_PROJECT_VER` to a new value. Clean build (**no** `-t upload`).
4. Serve + trigger via the normal OTA workflow (see below).
5. Expect: version-check finds it → downloads → reboots into it → diagnostics fail →
   blacklist written → clean shutdown (no MQTT/WiFi error noise) → rollback reboot → back to
   the confirmed-good baseline version. Leave the server running and confirm subsequent wakes
   log the blacklist-skip instead of re-downloading.
6. **Clean up afterward:** restore real pin values in `config.h` before any further real use.

## OTA test workflow (deep sleep + version check, no rollback failure)

1. Set `CONFIG_APP_PROJECT_VER` in `sdkconfig.defaults`, clean-rebuild, flash the baseline via
   USB (`pio run -t upload`). Device now runs that version.
2. Bump `CONFIG_APP_PROJECT_VER` (e.g. `"1.0.0"`→`"1.1.0"`), clean-rebuild (**not** USB-flash).
   `firmware.bin` is now the newer image.
3. Serve it: `python -m http.server 8000 --directory "<abs>\.pio\build\esp32-s3-devkitc-1"`.
   (`--directory` with an absolute path — a second `cd` into the build dir doubles the path →
   404. "Serving HTTP on ::" = ready, not hung. `::ffff:192.168.x.x` = IPv4 via dual-stack.)
4. Reset (or wait for the wakeup). On wakeup the device compares versions:
   `running=X available=Y` → newer ⇒ `New version, downloading...` → `esp_restart`.
5. **No reboot loop** — the version check makes it self-limiting: once updated,
   `running==available` ⇒ `Already up to date — skipping`. **You can leave the server running.**

Serving repeated `GET /firmware.bin 200` in the server log does **not** prove a full download —
`esp_https_ota_begin` issues a GET just to read the header, so a version-check-then-abort also
logs a 200. The **serial log** is authoritative (`Already up to date` vs `downloading`).

## Local MQTT broker (dev environment)

- Mosquitto 2.1.2 runs as a **Windows service** on the PC. **DHCP without reservation — the
  PC's IP drifts** (seen `.107`→`.105`→`.102` across this project's sessions); the ESP32 gets
  its own DHCP address, always different from the PC's. If MQTT/OTA "mysteriously" stops,
  **first check the PC's `ipconfig` against `MQTT_URI` (secrets.h) and `OTA_FIRMWARE_URL`
  (ota.c)** — this has bitten us repeatedly. Not yet fixed (see Next steps).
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
  device can't listen to MQTT, so OTA is **pull-on-wakeup with a version check**, *not*
  MQTT-push (that idea was dropped early on).
- **Version check is mandatory, not optional** — without it every wakeup re-flashes the same
  image and kills the battery. The advanced `esp_https_ota_begin`/`get_img_desc` flow fetches
  only the header to decide, so a full download happens only for a genuinely newer,
  not-previously-failed image.
- **Rollback safety is layered on top of, not instead of, the version check** — the version
  check prevents wasted downloads of unchanged firmware; rollback protects against a
  genuinely broken *new* version bricking the device; the NVS blacklist prevents rollback
  from turning into its own infinite retry loop. All three are independent, composable
  safety nets, verified together on hardware.
- **Must wait for the broker before the single publish** (`mqtt_wait_for_connection`) — deep
  sleep gives one shot; the async MQTT connect (~1 s after `mqtt_start`) would otherwise miss it.
- **Clean shutdown before ANY reset: `mqtt_stop()` then `wifi_stop()`**, unconditionally,
  before branching into rollback-reboot / update-reboot / deep-sleep. See the "golden rule"
  in the Architecture section — this was broken and re-broken once each for the two
  reboot-triggering paths before landing on "shutdown always runs first, unconditionally".
- `esp_err_t`/enum return + output pointers; `ESP_ERROR_CHECK` at top level,
  `ESP_RETURN_ON_ERROR` in modules. `vTaskDelay` never inside an event handler / `esp_timer`
  callback.
- Plain HTTP / no TLS for MQTT and OTA (LAN learning project); QoS 0 / no retain; single JSON
  topic `esp32/sensor` (consumers use JsonPath `$.t` / `$.h`). Credentials only in `secrets.h`.

## Status (as of 2026-07-25)

- **WiFi, HTU21D, MQTT, deep sleep, version-checked OTA, OTA rollback safety + NVS
  blacklist: all done, merged into `master`.** Verified end-to-end on hardware across many
  test cycles, including deliberately-broken-firmware rollback tests.
- `src/config.h` currently has an **uncommitted fix** restoring real I2C pins (GPIO7/6) after
  the last rollback test left the deliberately-wrong GPIO17/18 committed to `master` — needs
  a fresh commit (+ ideally a clean build/USB-flash to get a known-good confirmed baseline
  back on the physical device before further work).
- No git remote configured yet (nothing pushed).

## Next steps

1. Commit the `config.h` pin fix (see Status). Re-flash a clean confirmed-good baseline via
   USB afterward.
2. **TLS hardening** (deferred consciously): `mqtts://` + `https://` OTA + CA cert + **SNTP**
   (without time sync the cert date check fails — clock starts at 1970). Broker password.
3. **Fix the broker IP drift**: DHCP reservation for the PC, or mDNS (`<host>.local`) so the
   hardcoded IPs stop going stale. Has caused repeated confusion this project already.
4. **Battery voltage monitoring** — discussed, deliberately deferred pending a hardware
   decision: ESP32-S3 needs 3.0–3.6 V, so a single 1.5 V cell needs either several cells in
   series *or* a boost converter. If a boost converter is used, the ADC must sample the raw
   battery voltage **before** the converter (its regulated output stays ~3.3 V regardless of
   battery state and would be useless for level-sensing). Software side: `esp_adc/adc_oneshot.h`
   + `adc_cali_*` (ADC1 only — ADC2 is unreliable while WiFi is active), a new
   `src/battery/` module mirroring `sensor/`'s style, published as an extra `"batt"` field in
   the MQTT JSON. Recommendation: publish raw voltage, not an estimated percentage — Li-Ion's
   discharge curve is too nonlinear (flat mid-plateau) for a naive linear estimate to be
   meaningful; alkaline/NiMH is more linear but still chemistry/temperature-dependent.
5. Optional: Home Assistant integration via MQTT Discovery (near-zero code, reuses the
   existing single JSON topic).
6. Optional: configurable sleep interval via MQTT (would need a subscription — currently
   publish-only).
7. ~~Move the sensor read loop into a dedicated FreeRTOS task~~ — **no longer applicable**;
   that need was specific to the old always-on architecture (sensor loop gated behind
   blocking `wifi_init_sta()`). The deep-sleep pivot made `app_main` linear/single-pass,
   which resolves the underlying concern by itself.

## Known gotchas / open items

- **`config.h` I2C pins get repurposed for rollback testing (GPIO17/18, deliberately wrong)
  and must be manually restored to GPIO7/6 afterward** — this has already leaked into a
  `master` commit once. Always check `sensor: HTU21D ready (SDA=7, SCL=6)` in the boot log
  before trusting a build is the "real" one.
- **`sdkconfig.defaults`'s `CONFIG_APP_PROJECT_VER` is not what's on the device** unless you
  actually ran `pio run -t upload` or a successful OTA with that exact config — trust the
  serial log's `App version:` line, not the file.
- **Rollback bootloader changes need a USB flash, not OTA** — OTA never writes the bootloader
  partition. If `ota_confirm_or_rollback()` silently never logs anything (neither success nor
  failure), the most likely cause is that the currently-running image was USB-flashed and
  therefore never entered `PENDING_VERIFY` in the first place — not a code bug.
- **Bumping `CONFIG_APP_PROJECT_VER` (or any sdkconfig.defaults change) needs a clean
  rebuild**: delete the generated sdkconfig + `.pio/build`, else the change doesn't take and
  behavior is silently stale.
- **Rebuild before serving OTA:** `firmware.bin` does *not* refresh on a `.c` edit — `pio run`
  first, or you serve a stale image and "the new code doesn't run".
- **Broker IP drift** (DHCP, no reservation) — check `ipconfig` vs `MQTT_URI` and
  `OTA_FIRMWARE_URL` first when things "mysteriously" stop.
- **PowerShell ≠ bash:** `&&` is invalid (use `;`); `rm -rf` → `Remove-Item -Recurse -Force`.
- `%.2f` empty in logs/JSON ⇒ newlib nano-formatting; enable full float formatting in menuconfig.
- `config.h` I2C comments were historically swapped — actual wiring is **SDA=GPIO7, SCL=GPIO6**.
  Trust the macro names, not stale comments.
