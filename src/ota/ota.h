#pragma once  // include this file only once

#include "esp_err.h"

typedef enum {
OTA_RESULT_NO_UPDATE, // found no update avaliable
OTA_RESULT_UPDATE_READY, // found update avaliable
OTA_RESULT_ERROR, // there is an error 
} ota_result_t;

// Check the OTA server for a new update
ota_result_t ota_check_and_update(void);


// *************************************************** //

typedef enum {
    OTA_DIAGNOSTIC_OK,       // healthy, or nothing to confirm
    OTA_DIAGNOSTIC_FAILED,   // caller must shut down cleanly, then call ota_rollback_and_reboot()
} ota_diagnostic_result_t;

ota_diagnostic_result_t ota_confirm_or_rollback(bool diagnostic_is_ok);

void ota_rollback_and_reboot(void);   // never returns