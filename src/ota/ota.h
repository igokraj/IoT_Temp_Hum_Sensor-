#pragma once  // include this file only once

#include "esp_err.h"

// Check the OTA server for a newer firmware image. If a newer version is
// found, download + install it and reboot. Returns ESP_OK (does nothing)
// when the server is unreachable or the running version is already latest.
esp_err_t ota_check_and_update(void);
