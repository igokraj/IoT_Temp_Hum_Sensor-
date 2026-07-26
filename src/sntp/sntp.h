#pragma once

#include "esp_err.h"
#include <stdint.h>

// Blocks until the system clock is synced via SNTP, or the timeout elapses.
// Required before any TLS handshake: certificate date validation needs a
// correct clock, and ESP32 has no battery-backed RTC (starts at 1970 on a
// full reset). Deep sleep keeps the RTC domain powered, so a synced clock
// survives across sleep cycles — it's only lost on a real power loss.
esp_err_t sntp_sync_time(uint32_t timeout_ms);
