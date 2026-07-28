# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

# ESP32_MQTT_TempHum_OTA

ESP32-S3 firmware reading an HTU21D temperature/humidity sensor and publishing JSON over
MQTT to a local Mosquitto broker, with **deep-sleep** duty-cycling and **version-checked,
rollback-protected OTA** over plain HTTP. Built incrementally as a learning project
(battery-sensor pattern).

**TLS is done and merged into `master`.** Broker password auth, a static IP for the dev PC,
a local CA + broker certificate, a Mosquitto TLS listener on 8883 (the only one left),
the CA cert embedded into the firmware, SNTP time sync, MQTT over `mqtts://` and OTA over
`https://` — all verified on hardware.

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
- Board: **ESP32-S3-DevKitC-1 N16R8** = 16 MB flash + 8 MB **OPI** PSRAM (N16 = flash,
  R8 = PSRAM). The build header prints `8MB Flash ... No PSRAM` — that is PlatformIO's
  board-manifest default for the generic N8 variant, *not* a reading of the chip. Ignore it;
  the authoritative values are in the generated sdkconfig.
- **Two lines in `platformio.ini` currently have no effect**, which is harmless but worth
  knowing before trusting them:
  - `board_build.flash_mode` — the build ends up with `CONFIG_ESPTOOLPY_FLASHMODE="dio"`
    regardless (boot log: `SPI Mode : DIO`). DIO uses two data lines instead of four, so
    flash reads are slower; the file now says `dio` to match reality.
  - `board_build.psram_type = opi` only declares *which kind* of PSRAM the module carries —
    it does not enable it. `sdkconfig` has `# CONFIG_SPIRAM is not set`, so the 8 MB is
    unused and the program lives entirely in the ~320 KB of internal SRAM (11.7% used).
    Deliberate: PSRAM costs power to refresh, and it cannot hold DMA buffers or ISR code.
    Enabling it would need `CONFIG_SPIRAM=y`.
- Partitions (`partitions.csv`): dual OTA (`ota_0`/`ota_1`, 2 MB each), `nvs`, `otadata`,
  `phy_init`, `spiffs` 1 MB.
- **`sdkconfig.defaults`** (tracked; the generated `sdkconfig.<env>` is git-ignored — edit
  the defaults, not the generated file, or changes vanish on regen):
  ```
  CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
  CONFIG_ESPTOOLPY_FLASHSIZE="16MB"
  CONFIG_APP_PROJECT_VER_FROM_CONFIG=y
  CONFIG_APP_PROJECT_VER="1.0.0"
  CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
  CONFIG_LWIP_SNTP_MAX_SERVERS=1
  CONFIG_LWIP_SNTP_MAXIMUM_STARTUP_DELAY=200
  ```
  Flash lines fix the 2 MB→16 MB mismatch (required for OTA). **`CONFIG_OTA_ALLOW_HTTP` is
  deliberately absent** — it used to permit plain `http://`; now that OTA runs over TLS,
  leaving it would let a plain-HTTP URL silently bypass encryption. `APP_PROJECT_VER*` sets the firmware
  version string the OTA version-check compares — **bump it for every new OTA image**.
  `BOOTLOADER_APP_ROLLBACK_ENABLE` turns on the bootloader-level rollback state machine
  (see "OTA rollback safety" below) — **this is a bootloader option**, so enabling/changing
  it requires a full clean rebuild **and a USB flash**, not just an OTA push (OTA never
  touches the bootloader partition). The two `LWIP_SNTP_*` lines tune time sync for a LAN
  server: one server is enough, and the default 5 s *randomised* startup delay (there to
  spread load across public NTP pools) is pure dead time against our own PC — see
  "Time sync (SNTP)" below.

- **`platformio.ini`** carries `board_build.embed_txtfiles = src/certs/ca.crt`, which pairs
  with `EMBED_TXTFILES certs/ca.crt` in `src/CMakeLists.txt` to bake the CA certificate into
  the binary — **both are required**, see the build gotcha below.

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
- **Adding/removing/renaming source files needs a clean rebuild too.** `src/CMakeLists.txt`
  uses `GLOB_RECURSE`, and CMake evaluates a glob only at *configure* time — a new module
  folder is invisible to an incremental build.
- **Transient `ar.exe: ... .o: No such file or directory`** on Windows (Defender scanning
  fresh object files during parallel builds). Just retry `pio run`. A GCC
  `internal compiler error: Segmentation fault` on an unrelated ESP-IDF component (seen on
  `esp_lcd_panel_rgb.c`) is the same class of Windows flakiness — retrying fixed it.
- **Everything else builds incrementally.** Editing `.c`/`.h` needs only `pio run` (~10 s vs
  ~90 s clean). Note `CONFIG_APP_PROJECT_VER` matters **only for OTA** — a USB flash
  overwrites the partition regardless of version, so there is no need to bump it (and
  therefore no need to clean-rebuild) while iterating over USB.
- **Embedding a file needs BOTH declarations — neither works alone.** Under PlatformIO +
  ESP-IDF the two halves of the job live in different build systems:
  ```ini
  # platformio.ini — generates .pio/build/<env>/ca.crt.S
  board_build.embed_txtfiles = src/certs/ca.crt
  ```
  ```cmake
  # src/CMakeLists.txt — compiles and links that .S
  idf_component_register(... EMBED_TXTFILES certs/ca.crt)
  ```
  With only the CMake half: ``Source `.pio\build\<env>\ca.crt.S' not found`` (PlatformIO's
  SCons layer doubles the build-dir path and nothing ever creates the file). With only the
  ini half: it silently builds but you get `undefined reference to _binary_ca_crt_start` the
  moment any code touches it — `_embed_files.py` only calls `FileToAsm()` for the `espidf`
  framework, generating the assembly without ever compiling it. The doubled path stays
  visible in the log (`Compiling .pio\build\<env>\.pio\build\<env>\ca.crt.S.o`) and is
  harmless once the file exists.
- The embedded bytes are reachable from C as `_binary_ca_crt_start` / `_binary_ca_crt_end`
  (the generated `.S` also defines `ca_crt` and `ca_crt_length`). Declare with
  `extern const uint8_t ca_crt_start[] asm("_binary_ca_crt_start");`. `FILE_TYPE=TEXT`
  appends a NUL byte, so it can be passed straight to APIs expecting a C string and
  `certificate_len` may stay 0. **Verify with `nm firmware.elf | grep ca_crt`** — the
  `_end - _start` gap should be the file size + 1.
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
`src/CMakeLists.txt` uses `GLOB_RECURSE` + `INCLUDE_DIRS . mqtt wifi sensor ota time_sync`.
`main.c` uses bare `#include "wifi.h"` (folder in `INCLUDE_DIRS`) or path-qualified
`#include "ota/ota.h"`.
**A new module folder should be added to `INCLUDE_DIRS`** for the bare-include style.

**Naming danger, cost a full debugging session:** every module folder here is on the global
include path and every module function lands in one flat C namespace shared with ESP-IDF and
lwIP. Do **not** name a module (or its functions, or its header) after a subsystem the
framework already owns — see the `sntp_sync_time` disaster under "Time sync (SNTP)" below.
That is why the time module is `time_sync/time_sync.[ch]` exposing `time_sync_ensure()`,
and deliberately *not* `sntp/sntp.[ch]`.

**`app_main` is LINEAR, not a loop.** Deep sleep = full CPU reset on wakeup, so `app_main`
re-runs from the top every cycle. The "loop" is the sleep→reset→sleep cycle itself:

```
led_init → NVS init → wifi_init_sta() [blocks until connected]
  → time_sync_ensure() [no-op unless the clock is unset; needed before any TLS handshake]
  → mqtt_start() → sensor_init()
  → sensor_read() [independent of MQTT — see "diagnostic must not depend on MQTT" below]
  → if MQTT connected AND sensor_ok: mqtt_publish_reading()
  → ota_confirm_or_rollback(sensor_ok)     [may return OTA_DIAGNOSTIC_FAILED — does NOT reboot itself]
  → ota_check_and_update()                 [may find a newer version and download it]
  → mqtt_stop() → wifi_stop()              [clean shutdown, ALWAYS, before either reboot path below]
  → if diag == FAILED:        ota_rollback_and_reboot()   [never returns]
  → if ota_result == READY:   esp_restart()               [never returns]
  → esp_sleep_enable_timer_wakeup(WAKEUP_TIME) → esp_deep_sleep_start()   [never returns]
```
`WAKEUP_TIME` = `(180 * 1000000)` µs (µs, not RTOS ticks — no `pdMS_TO_TICKS`; deep sleep
is independent of FreeRTOS). **The `ULL` suffix was dropped and should come back**: both
literals are `int`, so the `%llu` in the log line below it is fed a 32-bit value, and any
interval above ~35 min would overflow. `180ULL * 1000000` fixes both.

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
  (releases the AP association → cleaner reconnect after wake). Also sets
  `esp_wifi_set_ps(WIFI_PS_NONE)` after `esp_wifi_start()`: the default modem-sleep can drop
  unicast **UDP** replies that land while the radio naps between beacons (TCP survives via
  retransmission, UDP does not). Confirmed in the log as `wifi:pm start, type: 0` (was
  `type: 1`). The radio is only on for a few seconds per wake anyway. *Note this was added
  while chasing the SNTP failure and turned out not to be its cause — but it is correct on
  its own merits, so it stays.*
- `src/mqtt/` — esp-mqtt client. `mqtt_start()`, `mqtt_publish_reading(t,h)` (JSON
  `{"t":..,"h":..}` to topic `esp32/sensor`, QoS 0, no retain), `mqtt_wait_for_connection(ms)`
  (polls `volatile bool s_connected` every 100 ms up to timeout — **needed because deep sleep
  gives only one publish attempt**; the async connect would otherwise be skipped),
  `mqtt_stop()` (`esp_mqtt_client_stop`). Handler drives the MQTT status LED. **Publish-only,
  no subscription.** Runs over TLS: the `mqtts://` scheme in `MQTT_URI` selects the encrypted
  transport, and `.broker.verification.certificate` points at the embedded CA. Username and
  password still travel inside that tunnel — TLS proves *who the broker is*, the password
  proves *who the client is*; the two are independent layers.
- `src/ota/` — two independent responsibilities, both hardcoded to
  `OTA_FIRMWARE_URL` (`https://<PC-ip>:8000/firmware.bin`), verified against the embedded CA
  via `.cert_pem`:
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
- `src/time_sync/` — `time_sync_ensure(timeout_ms)`, SNTP against `NTP_SERVER` (the dev PC).
  See "Time sync (SNTP)" below for the naming trap and the skip-if-already-set logic.
- `src/certs/ca.crt` — the CA certificate embedded into the firmware. It is the **public**
  half (no private key), and it is **tracked in git** (explicit `!src/certs/ca.crt` exception
  in `.gitignore`) because without it the build fails. The working PKI directory `certs/` at
  the repo root — which *does* hold private keys — is fully git-ignored.
- `src/config.h` — pin map: `WIFI_LED_PIN=GPIO5`, `MQTT_LED_PIN=GPIO4`, I2C `SDA=GPIO7`,
  `SCL=GPIO6`. External LEDs. On N16R8 avoid: strapping 0/3/45/46, OPI-PSRAM 33–37, USB 19/20,
  UART0 43/44, onboard RGB 38(/48). GPIO3 rejected for MQTT LED (strapping); GPIO16/17/18 are
  known-safe free pins (17/18 doubled as deliberately-*wrong* I2C pins for rollback testing —
  **make sure these are back to 6/7 before any real flash**, see gotchas).
- `src/secrets.h` — `WIFI_SSID`, `WIFI_PASS`, `MQTT_URI` (`"mqtts://<PC-ip>:8883"`),
  `MQTT_USER`, `MQTT_PASS`, `NTP_SERVER` (bare IP, no scheme).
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
3. Serve it: `python tools\serve_ota.py` — an HTTPS wrapper around `http.server`, reusing the
   broker's `server.crt`/`server.key` (same host, and its SAN already carries the IP). Paths
   are derived from the script's own location, so the working directory is irrelevant and the
   old `--directory` double-path 404 trap is gone. It blocks; Ctrl+C to stop.
4. Reset (or wait for the wakeup). On wakeup the device compares versions:
   `running=X available=Y` → newer ⇒ `New version, downloading...` → `esp_restart`.
5. **No reboot loop** — the version check makes it self-limiting: once updated,
   `running==available` ⇒ `Already up to date — skipping`. **You can leave the server running.**

Reading the logs:
- `esp_https_ota: Starting OTA... Writing to <ota_N> partition` appears **even on skipped
  updates** — it comes from `esp_https_ota_begin` preparing the write before our version gate
  gets a chance to abort. It does not mean anything was overwritten.
- Repeated `GET /firmware.bin 200` in the server log does **not** prove a full download either;
  `esp_https_ota_begin` issues a GET just to read the header. The **serial log** is
  authoritative (`Already up to date` vs `downloading`).
- The requesting IP in the server log is worth a glance: `192.168.1.101` (the ESP32) proves
  the request came over the network, `192.168.1.222` would mean it came from the PC itself
  via loopback and proves nothing about reachability.
- Measured over HTTPS: ~956 KB in ~11.6 s (≈82 KB/s), then reboot into the new slot.

## Time sync (SNTP)

Needed **only** so TLS certificate date validation can pass: the ESP32 has no
battery-backed RTC, so a cold boot starts at the 1970 epoch and every certificate looks
"not yet valid". Precision is irrelevant — certificate validity windows are years wide.

**The `sntp_sync_time` trap — this one bug produced every symptom we chased for hours.**
ESP-IDF's lwIP port exports

```c
void sntp_sync_time(struct timeval *tv);   // WEAK — the stack calls this to apply the time
```

and its own docs say it is *"a weak-linked function… replace all SNTP update functionality
by placing a `sntp_sync_time()` function in the app firmware source."* Our module function
was called exactly that, so **the linker silently swapped lwIP's clock-setting code for
ours.** When a reply arrived, lwIP called *our* function, which knew nothing about `tv` and
instead started a whole new sync. Consequences, all of which looked like unrelated bugs:

- the clock was never set, so `esp_netif_sntp_sync_wait()` **always** hit its timeout —
  regardless of server, network, firewall or `pool.ntp.org` vs LAN;
- `esp_netif_sntp already initialized` + `SNTP init failed` appeared *alongside* a later
  timeout, which reads as impossible for one call — they were two **concurrent** invocations,
  the outer one from `app_main` and a nested one from the lwIP TCP/IP task;
- with a `esp_netif_sntp_deinit()` in the code, the nested call blocked the **TCP/IP task**
  inside `sync_wait` for the full timeout; the outer `deinit` then sent it an IPC message and
  waited forever → **the board froze**, which in turn made MQTT/ARP look dead and sent us
  hunting a phantom network fault.

**Verify the fix at the binary level** — `nm firmware.elf | grep sntp_sync_time` must show
`W` (lwIP's weak default). A `T` means an app symbol has overridden it again.

**Only syncs when the clock is actually unset.** `CONFIG_ESP_TIME_FUNCS_USE_RTC_TIMER=y`
keeps boot time in RTC retention registers (`RTC_BOOT_TIME_LOW/HIGH_REG`, source:
`components/esp_libc/src/port/esp_time_impl.c`), and the RTC domain stays powered through
deep sleep. So the clock survives wake cycles and `time_sync_ensure()` compares `time(NULL)`
against a 2025-01-01 sanity threshold and returns immediately on all but the first boot
after a real power loss. Measured: sync **230 ms** after getting an IP on a cold boot,
`Clock already set, skipping sync` instantly on every wake. This also cut ~10 s off each
duty cycle (7.8 s vs 17.6 s to deep sleep).

**lwIP SNTP timing is tuned for always-on devices, not duty-cycled sensors.**
`SNTP_RECV_TIMEOUT` is **15 s** and only *then* does lwIP move to the next server, on top of
a randomised startup delay of up to `CONFIG_LWIP_SNTP_MAXIMUM_STARTUP_DELAY`. With the
original 20 s app-side timeout that allowed **exactly one request attempt** — a multi-server
fallback list was decorative, since servers 2 and 3 were never reached. Against a LAN server
we cut the startup delay to 200 ms and use a single server.

**No `esp_netif_sntp_deinit()`.** Waking is a full CPU reset that wipes RAM, so there is
nothing to free; and unlike `mqtt_stop()`/`wifi_stop()` there is no peer-visible state to
close politely. (It is also the call that deadlocked above.)

## TLS / local PKI (dev environment)

Public CAs need a real public domain; this broker lives on a private LAN IP, so we run our
own CA. Both endpoints are ours, so this is a closed, two-party trust chain — standard
practice for home IoT, and cryptographically no weaker than a public CA. TLS is **one-way**:
the ESP32 verifies the broker, while the broker still identifies the client by
username/password (no mutual TLS).

Working directory `certs/` at the repo root is **git-ignored in full** (it holds `ca.key`).
Generated with Git-for-Windows OpenSSL (`C:\Program Files\Git\mingw64\bin\openssl.exe`):

```bash
# 1. Our own CA: self-signed root, 10 years. ca.key never leaves the PC.
MSYS_NO_PATHCONV=1 openssl req -x509 -new -nodes -newkey rsa:2048 -sha256 -days 3650 \
  -keyout ca.key -out ca.crt -subj "/CN=ESP32-Home-CA"

# 2. Broker key + CSR. A separate key from the CA's, deliberately: sharing one would
#    mean a compromised broker equals a compromised CA.
MSYS_NO_PATHCONV=1 openssl req -new -nodes -newkey rsa:2048 \
  -keyout server.key -out server.csr -subj "/CN=192.168.1.222"

# 3. CA signs it. SAN must carry the IP the ESP32 dials, or validation fails despite a
#    perfectly good signature — modern TLS stacks check SAN, not CN.
echo "subjectAltName=IP:192.168.1.222" > server_ext.cnf
MSYS_NO_PATHCONV=1 openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key \
  -CAcreateserial -out server.crt -days 825 -sha256 -extfile server_ext.cnf
```

Two Git Bash traps, both hit for real: **`MSYS_NO_PATHCONV=1` is mandatory** or Git Bash
mangles `-subj "/CN=…"` into a Windows path (`C:/Program Files/CN=…`); and **process
substitution `<(echo …)` does not work** with the native `openssl.exe` (it cannot open
`/dev/fd/63`) — write a real temp file instead.

Verify: `openssl x509 -in server.crt -noout -subject -issuer -dates -ext subjectAltName`
should show `issuer=CN=ESP32-Home-CA` (not self-signed) and the right SAN IP.

`mosquitto.conf` now carries **one listener, `8883`, and nothing else**. The plain `1883`
listener was kept only while TLS was being brought up (so a mistake could not lock us out),
and the `9001` websockets listener was plaintext `ws://` — both were removed once the ESP32
moved to `mqtts://`, since any open plaintext port makes the encryption trivially
bypassable.

```
listener 8883 0.0.0.0
cafile   D:\Projekty_ESP32\ESP32_MQTT_TempHum_OTA\certs\ca.crt
certfile D:\Projekty_ESP32\ESP32_MQTT_TempHum_OTA\certs\server.crt
keyfile  D:\Projekty_ESP32\ESP32_MQTT_TempHum_OTA\certs\server.key
allow_anonymous false
password_file C:\Program Files\Mosquitto\passwd
```

Verified from the PC (this is the test to repeat after any cert change):
```powershell
& "C:\Program Files\Mosquitto\mosquitto_sub.exe" -h 192.168.1.222 -p 8883 `
  --cafile "D:\...\certs\ca.crt" -t "esp32/#" -v -u esp32 -P <pass> -W 5
```

## Local MQTT broker (dev environment)

- Mosquitto 2.1.2 runs as a **Windows service** on the PC, which also hosts the OTA HTTP
  server and (now) the NTP server — three server roles the ESP32 dials into, all at the same
  address.
- **The PC's IP is now static: `192.168.1.222`** (set on the Wi-Fi adapter, `PrefixOrigin
  Manual` — no router admin password was needed, so no DHCP reservation). This ends the IP
  drift that plagued earlier sessions (`.107`→`.105`→`.102`→`.101`→`.100`). `.222` was picked
  well above the router's DHCP pool to avoid a conflict. All three hardcoded addresses must
  agree: `MQTT_URI` + `NTP_SERVER` (secrets.h) and `OTA_FIRMWARE_URL` (ota.c) —
  `grep -rn "192\.168\.1\." src/` checks all of them at once.
- **Password auth is on** (`allow_anonymous false` + `password_file` on every listener), user
  `esp32`. Create/update with
  `& "C:\Program Files\Mosquitto\mosquitto_passwd.exe" -c "C:\Program Files\Mosquitto\passwd" esp32`.
  Note MQTT auth is **plaintext on the wire unless TLS is on** — the password stops strangers
  connecting, it does not hide the traffic. That is what the TLS work is for.
- Config `mosquitto.conf`: a single listener `8883` (TLS, see above). The plain `1883` and
  websockets `9001` listeners were both removed once the device moved to `mqtts://`. Editing
  needs an elevated editor (the service locks the file); restart with `net stop mosquitto` /
  `net start mosquitto`.
- **When the service refuses to start, run the broker in the foreground to see why** — the
  Windows service log says nothing useful:
  `& "C:\Program Files\Mosquitto\mosquitto.exe" -c "C:\Program Files\Mosquitto\mosquitto.conf" -v`
  (stop the service first, or it fails on the already-bound port). This is how we found
  `Unable to open pwfile` — `mosquitto_passwd` had created `passwd` with an ACL that
  `LocalSystem` could not read. Fix: `icacls "C:\Program Files\Mosquitto\passwd" /reset`.
- Windows Firewall inbound rules: "Mosquitto MQTT TLS" (TCP 8883), "OTA HTTPS Server"
  (TCP 8000), "NTP Server (UDP 123)".
  **Opening a new listener in `mosquitto.conf` does not open the port** — 8883 and 8000 both
  had to be added by hand, and until then the ESP32 failed with a bare
  `esp-tls: select() timeout` (a TCP-level failure, *not* a certificate problem — a cert
  error would name `mbedtls`/`X509`). An earlier note here claimed a rule for 8000 existed;
  it did not. Most likely a Windows "allow python.exe?" prompt once created a
  **program-scoped** rule, which stops matching when the interpreter path changes.
  ```powershell
  New-NetFirewallRule -DisplayName "Mosquitto MQTT TLS" -Direction Inbound -Protocol TCP -LocalPort 8883 -Action Allow
  New-NetFirewallRule -DisplayName "OTA HTTPS Server"   -Direction Inbound -Protocol TCP -LocalPort 8000 -Action Allow
  ```
  Fast check (`Get-NetFirewallRule` piped through `Get-NetFirewallPortFilter` takes minutes):
  `netsh advfirewall firewall show rule name=all dir=in | Select-String "^LocalPort:\s+8883"`.
- **Windows as an NTP server** (for `time_sync_ensure`) — off by default and, on a
  non-domain PC, refuses to serve even once enabled, because `AnnounceFlags` defaults to
  "automatic", which a workgroup machine resolves as *"I am not authoritative"*. Force it
  (elevated shell), then restart:
  ```powershell
  Set-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Services\W32Time\TimeProviders\NtpServer" Enabled 1 -Type DWord
  Set-ItemProperty "HKLM:\SYSTEM\CurrentControlSet\Services\W32Time\Config" AnnounceFlags 5 -Type DWord
  Restart-Service w32time
  New-NetFirewallRule -DisplayName "NTP Server (UDP 123)" -Direction Inbound -Protocol UDP -LocalPort 123 -Action Allow
  ```
  Check with `w32tm /query /status` (expect `Stratum: 1`, `Leap Indicator: 0`). Side effect of
  `AnnounceFlags 5`: the PC stops syncing from the internet and reports `Source: Local CMOS
  Clock` — fine here, since we only need the date roughly right.
- **No test run *from the PC against the PC* proves reachability from the LAN.** Traffic to
  your own address takes the loopback path and skips inbound firewall rules entirely. This
  applies to `w32tm /stripchart /computer:<own-IP>`, to `mosquitto_sub -h <own-IP>`, and to
  `curl https://<own-IP>:8000/...` — all three passed here while the ESP32 could not connect
  at all. Only the device's own serial log settles it.
- **`curl` on Windows uses Schannel, which fails our private CA** with
  `schannel: the revocation status is unknown` — it insists on a CRL/OCSP check that a
  home-made CA has no infrastructure for. Add `--ssl-no-revoke`. This is a limitation of the
  test tool, not of the certificate: mbedTLS on the ESP32 does not check revocation.
- Verification: `mosquitto_sub -h <ip> -p 8883 --cafile <ca.crt> -u esp32 -P <pass>
  -t "esp32/#" -v`. **MQTT Explorer** is the go-to viewer; it needs *Encryption (tls)* on,
  port 8883, username/password, and `ca.crt` loaded under **Advanced → Server Certificate
  (CA)** — that slot wants the *CA*, not `server.crt`, and the other two slots (client
  certificate/key) stay empty because we do not use mutual TLS. Connecting with TLS off
  against 8883 fails as `read ECONNRESET`: the broker gets a plain MQTT packet where it
  expects a TLS ClientHello and drops the connection. Browser MQTT clients are no longer an
  option at all now that the websockets listener is gone.
- `$SYS/#` is the broker's own statistics tree (uptime, connected clients, message counters).
  Handy for a quick health check, and note a plain `#` subscription does **not** include it.
- **Phone clients (IoT MQTT Panel and similar) usually have no slot for a custom CA** — only
  a *client certificate (PKCS12)* field, which is for mutual TLS and must stay empty here;
  putting `ca.crt` there triggers a pointless "Export password is required". The workable
  setting is *Allow untrusted certificates*: traffic stays encrypted, only the server's
  identity goes unverified. Installing `ca.crt` into Android's trust store is the cleaner
  route, but recent Android versions let apps ignore user-added CAs. Either way the phone
  must be on the LAN and dial `192.168.1.222`, because that is what the SAN says.
- Read-only panels need the JSON path (`$.t` / `$.h`) plus the topic `esp32/sensor`; a fresh
  panel stays blank until the device next wakes, since we publish QoS 0 without retain.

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
- QoS 0 / no retain; single JSON topic `esp32/sensor` (consumers use JsonPath `$.t` / `$.h`).
  Credentials only in `secrets.h`. MQTT/OTA started as plain HTTP (LAN learning project);
  TLS was layered on afterwards — see the PKI section above.
- **Time comes from the LAN, not the internet** — the PC is already the broker and OTA host,
  so making it the NTP server too adds no new dependency, gives a ~1 ms round trip (vs. the
  0.76 s offset seen against a public pool) and removes any reliance on internet access.
  Internet fallback servers were considered and **deliberately dropped**: with lwIP's 15 s
  per-server timeout they could never be reached inside a sane duty-cycle budget anyway.
- **Sync the clock once, not every wake** — the RTC keeps time across deep sleep, so paying
  for a network round trip on every cycle would be pure waste. See "Time sync (SNTP)".

## Status (as of 2026-07-28)

- **WiFi, HTU21D, MQTT, deep sleep, version-checked OTA, OTA rollback safety + NVS
  blacklist: all done, merged into `master`.** Verified end-to-end on hardware across many
  test cycles, including deliberately-broken-firmware rollback tests.
- **TLS is done and merged into `master`** (`TLS` → `SECURITY` → `master`, commit `ff91cce`),
  hardware-verified end to end. Broker
  password auth; static PC IP `192.168.1.222`; own CA + broker certificate; Mosquitto TLS
  listener on 8883; CA cert embedded in the firmware and used by both clients; SNTP time sync
  (`Time synced` on cold boot, `Clock already set, skipping sync` on every wake);
  **MQTT over `mqtts://8883`** (handshake ≈580 ms, well inside the 5 s
  `mqtt_wait_for_connection` budget); **OTA over `https://8000`**, including a real
  version-gated download (1.2.0 → 1.2.1, ~956 KB in ~11.6 s) and reboot into the new slot.
- **The rollback safety net finally ran for real.** The OTA-delivered image booted in
  `PENDING_VERIFY` and logged `Diagnostics completed successfully! Continuing execution ...`,
  then correctly stopped logging it on later wakes (image marked valid). This had never
  triggered before, because every previous image had been USB-flashed — exactly as the
  "Non-obvious mechanic" note in the rollback section predicts.
- Steady-state cycle: ~3.8 s awake, then `WAKEUP_TIME` (currently 180 s) asleep.
- No git remote configured yet (nothing pushed).

## Next steps

1. ~~TLS hardening~~ — **done**, see Status. The broker now exposes only `8883`; MQTT
   Explorer is reconfigured for TLS with `ca.crt` and verified working.
2. ~~Fix the broker IP drift~~ — **done**: the PC now has a static `192.168.1.222`.
3. **Restore the `ULL` suffix on `WAKEUP_TIME`** — small but real, see the Architecture
   section. Currently the `%llu` log argument is a 32-bit `int`.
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
   existing single JSON topic). Also the practical answer to "how do I see this on my
   phone" — it handles a private CA properly, unlike the phone MQTT apps.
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
- ~~Broker IP drift~~ — fixed by the static `192.168.1.222`. Still worth a
  `grep -rn "192\.168\.1\." src/` if things "mysteriously" stop, to confirm all three
  hardcoded addresses agree.
- **Never name an app symbol after something ESP-IDF/lwIP owns.** `sntp_sync_time()` is a
  *weak* framework function; defining one silently hijacks the stack. Cost a full session of
  misdiagnosis — see "Time sync (SNTP)". Check with
  `nm firmware.elf | grep <name>`: `W` = framework's, `T` = ours has overridden it.
- **A hang looks exactly like a network fault.** When the board froze inside SNTP, MQTT went
  quiet and the ESP32 vanished from the PC's ARP table — which sent us auditing firewall
  rules, listeners and routing for hours. **Before blaming the network, prove the firmware is
  still executing**: drop `ESP_LOGI` markers between the suspect calls. The last line printed
  localises the hang in a single flash cycle.
- **A truncated serial log is not evidence of absence.** Several wrong turns came from
  screenshots cut off right after the interesting line. When a step's outcome matters, check
  for the *next* expected line (e.g. `sensor: HTU21D ready`), not just the one you were
  watching.
- **Writing under `C:\Program Files\` needs an elevated shell**, and the agent's shell is not
  elevated — `mosquitto_passwd`, `mosquitto.conf` edits, service restarts and firewall/registry
  changes must be run by the user in an "Administrator: Windows PowerShell" window. The
  failure mode is unhelpful ("Bad file descriptor", `EPERM`, or a service that will not start).
- **Call native exes from PowerShell with `&`**, e.g.
  `& "C:\Program Files\Mosquitto\mosquitto_sub.exe" …` — Mosquitto's tools are not on `PATH`,
  and a bare quoted path is parsed as a string, not a command. Also: `<` and `>` are
  redirection operators, so a placeholder like `-P <password>` is a syntax error.
- **PowerShell ≠ bash:** `&&` is invalid (use `;`); `rm -rf` → `Remove-Item -Recurse -Force`.
- `%.2f` empty in logs/JSON ⇒ newlib nano-formatting; enable full float formatting in menuconfig.
- `config.h` I2C comments were historically swapped — actual wiring is **SDA=GPIO7, SCL=GPIO6**.
  Trust the macro names, not stale comments.
