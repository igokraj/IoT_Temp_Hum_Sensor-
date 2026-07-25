#pragma once  // include this file only once

#include "esp_err.h"

typedef enum {
OTA_RESULT_NO_UPDATE, // found no update avaliable
OTA_RESULT_UPDATE_READY, // found update avaliable
OTA_RESULT_ERROR, // there is an error 
} ota_result_t;

// Check the OTA server for a new update
ota_result_t ota_check_and_update(void);

