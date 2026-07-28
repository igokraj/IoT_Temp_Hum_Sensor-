# ESP32_MQTT_TempHum_OTA

A battery-minded ESP32-S3 sensor node. It wakes from deep sleep, reads temperature and humidity from an HTU21D sensor, publishes them over TLS MQTT protocol, checks whether new firmware is available, and goes back to sleep.

The measurement itself is almost beside the point. What I actually wanted to get is fully funcional IoT device with functions like: duty cycling, WiFi and MQTT configuration, running an MQTT broker on a local PC, safe OTA updates with rollback over HTTPS, and a working TLS chain on a private LAN.

![MQTT Explorer showing live readings](docs/mqtt-explorer.png)

---

## Toolchain

- **PlatformIO** with the **ESP-IDF 6.0** framework (not Arduino)
- Platform `espressif32` 7.x
- `esp-mqtt` pulled from the ESP Component Registry via `src/idf_component.yml`. In IDF 6 it is no longer part of the core, so you have to add it yourself.

```bash
pio run              # build → .pio/build/esp32-s3-devkitc-1/firmware.bin
pio run -t upload    # flash over USB
pio device monitor   # serial log @ 115200
```

> If you touch `sdkconfig.defaults`, `platformio.ini`, `partitions.csv` or the module file list, do a clean rebuild. CMake caches those: `Remove-Item .pio\build,sdkconfig.esp32-s3-devkitc-1 -Recurse -Force; pio run`

---

## Hardware & pinout

**Board:** ESP32-S3-DevKitC-1 **N16R8**, 16 MB flash, 8 MB PSRAM. I left PSRAM disabled on purpose: the firmware fits in about 12% of internal SRAM, so PSRAM would only cost power.

| Function        | GPIO | Notes                                       |
| --------------- | ---- | ------------------------------------------- |
| I2C SDA         | 7    | HTU21D, address `0x40`, 100 kHz             |
| I2C SCL         | 6    | internal pull-ups enabled                   |
| WiFi status LED | 5    | external, lit while associated              |
| MQTT status LED | 4    | external, lit while connected to the broker |

Pins to avoid on this module: strapping `0/3/45/46`, OPI-PSRAM `33–37`, USB `19/20`, UART0 `43/44`, onboard RGB `38/48`.

**Flash layout** (`partitions.csv`): `nvs`, `otadata`, `phy_init`, `ota_0` (2 MB), `ota_1` (2 MB), `storage` (1 MB). The two app slots are what make OTA and rollback possible.

---

## Setup before building

**1. Credentials.** Copy the template and fill it in:

```bash
cp src/secrets.h.example src/secrets.h
```

```c
#define WIFI_SSID   ""    // your WiFi name
#define WIFI_PASS   ""    // your WiFi password
#define MQTT_URI    ""    // e.g. "mqtts://xxx.xxx.x.xxx:xxxx"
#define MQTT_USER   ""    // MQTT broker username
#define MQTT_PASS   ""    // MQTT broker password
#define NTP_SERVER  ""    // bare IP, no scheme
```

`src/secrets.h` is git-ignored; only the template is tracked.

**2. Certificates.** The firmware verifies the broker against a CA baked into the binary. Generate your own (see _TLS_ below) and put the public certificate at `src/certs/ca.crt`. The build fails without it.

**3. OTA server address.** Hardcoded in `src/ota/ota.c` as `OTA_FIRMWARE_URL`.

> All three addresses have to agree. `grep -rn "xxx\.xxx\.x\." src/` checks them at once.

---

## Architecture

### `app_main` is linear, not a loop

Waking from deep sleep is a **full CPU reset**, so `app_main` runs from the top every cycle. The "loop" is really the sleep → reset → sleep cycle itself.

```
led_init → NVS init → wifi_init_sta()          [blocks until connected]
  → time_sync_ensure()                          [no-op unless the clock is unset]
  → mqtt_start() → sensor_init()
  → sensor_read()                               [independent of MQTT]
  → if connected AND sensor_ok: publish
  → ota_confirm_or_rollback(sensor_ok)          [returns a verdict, never reboots]
  → ota_check_and_update()                      [may download a newer image]
  → mqtt_stop() → wifi_stop()                   [ALWAYS, before any reset path]
  → rollback / restart / deep sleep             [each never returns]
```

In steady state that's about **3.8 s awake**, then `WAKEUP_TIME` (currently 3 minutes) asleep.

### Modules

| Module           | Responsibility                                                       |
| ---------------- | -------------------------------------------------------------------- |
| `src/wifi/`      | Station mode, blocking first connect, non-blocking reconnect backoff |
| `src/sensor/`    | HTU21D over I2C, CRC-checked measurements                            |
| `src/mqtt/`      | TLS MQTT client, single JSON publish                                 |
| `src/ota/`       | Version-gated updates, rollback confirmation, bad-version blacklist  |
| `src/time_sync/` | SNTP, only when the clock is actually unset                          |
| `src/certs/`     | Public CA certificate, embedded into the binary                      |

Each module is a folder with a header (the interface) and a `.c` (the implementation), registered in `src/CMakeLists.txt` via `GLOB_RECURSE` + `INCLUDE_DIRS`.

---

## How the peripherals work

### WiFi

- `wifi_init_sta()` **blocks** until the first successful connection. Everything downstream needs the network, so there's nothing useful to do before then.
- Reconnect uses an **`esp_timer` one-shot with exponential backoff** (1 → 2 → … → 32 s) instead of a delay, because the handler runs in the event-loop task and must never block.
- There's no "give up" state. The retry timer just runs forever.
- **Modem sleep is off** (`WIFI_PS_NONE`). Power save can drop unicast **UDP** replies that land while the radio naps between beacons. TCP survives that via retransmission, UDP doesn't, and SNTP is UDP.

### HTU21D sensor

- No-hold-master commands (`0xF3` temperature, `0xF5` humidity), 50 ms conversion delay.
- Every reading carries a **CRC-8** byte (polynomial `0x131`) computed by the sensor and re-checked on the ESP32. Without it, a single flipped bit would get published as a plausible but wrong temperature.
- A soft reset (`0xFE`) at init puts the sensor in a known state. Deep sleep resets the MCU but **not** the sensor, which keeps its own configuration across cycles.
- **Post-deep-sleep I2C fix:** when the GPIOs come out of isolation, the pull-ups need a moment to charge the bus back to idle-high. A 5 ms settle delay plus **one retry** on the first transaction cleared up every hard failure I saw on hardware.

### MQTT

- Single topic `esp32/sensor`, JSON payload `{"t":26.30,"h":35.54}`, **QoS 0, no retain**.
- **`mqtt_wait_for_connection()` exists because deep sleep gives you exactly one publish attempt.** The client connects asynchronously, so without an explicit wait the publish fires before the connection is up and gets silently dropped.
- The event handler only updates state and drives the status LED. No blocking calls in there.

### Time synchronisation

- Needed **only** so TLS certificate date validation can pass. The ESP32 has no battery-backed RTC, so a cold boot starts at the 1970 epoch and every certificate looks "not yet valid".
- **Synced once, not every wake.** The RTC domain stays powered through deep sleep, so the module compares `time(NULL)` against a sanity threshold and returns immediately on every boot except the first one after a real power loss. I measured 230 ms on a cold boot, then an instant skip afterwards.
- Time comes from the **LAN**, not the internet. The dev PC is already the broker and OTA host, so making it the NTP server too adds no new dependency and gives a round trip of about 1 ms.

---

## OTA — three independent safety nets

This is the part I spent the most time on. Each mechanism handles a different failure mode, and they stack.

### 1. Version gate (so it doesn't re-flash on every wake)

`esp_https_ota_begin()` fetches only the **image header**, which is enough to read the new version string. If it matches the running version, the transfer aborts before any real download starts.

Without this, every wake-up would re-flash the same image and flatten the battery. It also means the OTA server is safe to leave running all the time.

### 2. Bootloader rollback (so a bad image can't brick the device)

With `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, an OTA image boots in a `PENDING_VERIFY` state. The app has to confirm it's healthy or the bootloader reverts to the previous image. This firmware goes a step further and rolls back right away on failure instead of waiting for some future crash.

- The health verdict is `sensor_ok`, computed from `sensor_read()` on its own, and deliberately checked **before** MQTT. A broker outage must never trigger a false rollback of otherwise healthy firmware.
- One non-obvious detail: `PENDING_VERIFY` is only set for **genuinely OTA-delivered** images. A USB flash never writes `otadata`, so the confirmation step correctly no-ops on it.

### 3. NVS blacklist (so it can't loop on the same broken build)

A firmware bug doesn't fix itself with time. Without a blacklist, a good baseline would re-download and re-fail the _same_ broken version on every single wake, forever.

- The failed version string goes into **NVS** (namespace `ota`, key `bad_ver`). I chose that over a global or RTC memory because it has to survive both deep sleep **and** a full power loss.
- The comparison is an exact string match. Publish a genuinely new version number and it gets a fresh chance; re-publish the same broken one and it stays skipped.

### The rule that ties it together

`esp_restart()`, `esp_ota_mark_app_invalid_rollback_and_reboot()` and `esp_deep_sleep_start()` **never return**. So neither OTA function reboots on its own. Both return an enum, and `main.c` decides _when_ to reset, always **after** `mqtt_stop()` and `wifi_stop()`. Resetting with live connections floods the next boot log with transport errors. I learned this twice: the same mistake showed up in the update path, got fixed, and then reappeared in the newly added rollback path.

---

## TLS / local PKI

A public CA needs a real public domain, and this broker lives on a private LAN IP, so the project runs its own CA. Both endpoints are mine, which makes it a closed two-party trust chain that's cryptographically no weaker than a public one.

- **One-way TLS.** The ESP32 verifies the broker by certificate; the broker identifies the client by username and password. Two independent layers.
- The CA certificate is **compiled into the firmware** (`board_build.embed_txtfiles` in `platformio.ini` and `EMBED_TXTFILES` in `src/CMakeLists.txt`, both required).
- `subjectAltName` has to carry the **IP** the device actually dials. Modern TLS stacks check SAN, not CN.
- The broker exposes **only** port 8883. I removed the plaintext `1883` and websocket `9001` listeners once the device moved to `mqtts://`, since an open plaintext port makes the encryption trivial to bypass. `CONFIG_OTA_ALLOW_HTTP` is left out for the same reason.

Generating the PKI (Git-for-Windows OpenSSL):

```bash
# Own CA — self-signed root, 10 years. ca.key never leaves the PC
MSYS_NO_PATHCONV=1 openssl req -x509 -new -nodes -newkey rsa:2048 -sha256 -days 3650 \
  -keyout ca.key -out ca.crt -subj "/CN=ESP32-Home-CA"

# Broker key + CSR (a separate key from the CA's, on purpose)
MSYS_NO_PATHCONV=1 openssl req -new -nodes -newkey rsa:2048 \
  -keyout server.key -out server.csr -subj "/CN=192.168.1.222"

# CA signs it, with the dialled IP in SAN
echo "subjectAltName=IP:192.168.1.222" > server_ext.cnf
MSYS_NO_PATHCONV=1 openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key \
  -CAcreateserial -out server.crt -days 825 -sha256 -extfile server_ext.cnf
```

`certs/` at the repo root is fully git-ignored (it holds `ca.key`). Only the public `src/certs/ca.crt` is tracked, because the build needs it.

---

## OTA test workflow

1. Flash a baseline over USB and note its `App version:` from the serial log.
2. Bump `CONFIG_APP_PROJECT_VER` in `sdkconfig.defaults`, then **clean-rebuild without flashing**. `firmware.bin` is now the newer image.
3. Serve it: `python tools/serve_ota.py` (HTTPS, reuses the broker certificate).
4. Reset the board or wait for the next wake.

Expected log: `running=1.2.0 available=1.2.1` → `New version, downloading...` → reboot into the other slot → `Diagnostics completed successfully!` on the first boot of the new image.

> `esp_https_ota: Starting OTA... Writing to <ota_N>` shows up **even on skipped updates**. It comes from `esp_https_ota_begin` preparing the write before the version gate aborts. Trust the serial log, not the server log.

---

## How the project came together

Roughly one subsystem per branch, each merged into `master` once it worked on hardware.

**1. WiFi** — partition table and `sdkconfig`, station mode, credentials moved out into `secrets.h`. I reworked the reconnect logic early: swapped `vTaskDelay` for a non-blocking `esp_timer` and dropped the "give up" bit so the board just retries forever.

**2. HTU21D** — split the code into per-module folders, pulled the pin map into `config.h`, wrote the I2C driver with CRC validation, then added a soft reset once measurements turned out unreliable without it. One commit here fixes SDA/SCL comments that had been swapped.

**3. MQTT** — publishing to a local Mosquitto broker, plus a second status LED for broker connectivity.

**4. OTA + deep sleep** — started with a minimal HTTP update just to prove the mechanism, then rebuilt the whole flow around deep sleep. This is where `app_main` went linear and the version check became mandatory.

**5. Bug fixes** — refactored the update path after finding that restarting before closing MQTT/WiFi produced transport errors on the next boot. Also added the I2C settle delay for post-deep-sleep wakes.

**6. Rollback** — bootloader-level rollback plus the NVS blacklist, verified by deliberately flashing firmware with the wrong I2C pins and watching the device recover on its own.

**7. Security** — broker password, static IP for the dev PC, own CA embedded into the firmware, SNTP time sync, and finally `mqtts://` and `https://` for MQTT and OTA.

**8. Documentation** — a comment pass across the whole codebase.

---

## Known limitations

- Addresses (`MQTT_URI`, `NTP_SERVER`, `OTA_FIRMWARE_URL`) are hardcoded. No mDNS or discovery yet.
- Publish-only. The device doesn't subscribe, so there's no runtime configuration.
- PSRAM is present but unused.
- No battery voltage monitoring yet, pending a hardware decision.
