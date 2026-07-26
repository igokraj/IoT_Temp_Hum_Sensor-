#pragma once

#include "esp_err.h"
#include <stdint.h>

// Sets the system clock over SNTP if it is not already set. Needed before any
// TLS handshake: certificate date checks fail on the 1970 epoch a cold boot
// starts from.
//
// Do NOT name anything here sntp_*: ESP-IDF's lwIP port exports a *weak*
// sntp_sync_time(), so an app function of that name silently replaces the
// stack's own clock-setting code.
esp_err_t time_sync_ensure(uint32_t timeout_ms);
