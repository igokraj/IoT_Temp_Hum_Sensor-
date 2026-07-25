#include "esp_log.h"
#include "esp_system.h"        // esp_restart
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_app_desc.h"      // esp_app_get_description, esp_app_desc_t
#include <string.h>

#include "ota.h"

static const char *TAG = "ota";

#define OTA_FIRMWARE_URL "http://192.168.1.101:8000/firmware.bin"

ota_result_t ota_check_and_update(void)
{
    esp_http_client_config_t http_config = {
        .url = OTA_FIRMWARE_URL,
    };
    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    // 1. Open the connection and fetch just the image header.
    esp_https_ota_handle_t handle = NULL;
    esp_err_t err = esp_https_ota_begin(&ota_config, &handle);
    if (err != ESP_OK) {
        // Server down / unreachable 
        ESP_LOGW(TAG, "No OTA server (%s)", esp_err_to_name(err));
        return OTA_RESULT_NO_UPDATE;
    }

    // 2. Read the version string out of the downloaded header.
    esp_app_desc_t new_app;
    err = esp_https_ota_get_img_desc(handle, &new_app);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Cannot read image description");
        esp_https_ota_abort(handle);
        return OTA_RESULT_ERROR;
    }

    // 3. Compare with the version we are currently running.
    const esp_app_desc_t *running = esp_app_get_description();
    ESP_LOGI(TAG, "running=%s  available=%s", running->version, new_app.version);
    if (strcmp(new_app.version, running->version) == 0) {
        ESP_LOGI(TAG, "Already up to date — skipping");
        esp_https_ota_abort(handle);       // stop the download
        return OTA_RESULT_NO_UPDATE;
    }

    // 4. Different version — download the rest of the image, block by block.
    ESP_LOGI(TAG, "New version, downloading...");
    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
    
    }

    // 5. Did the whole image actually arrive?
    if (!esp_https_ota_is_complete_data_received(handle)) {
        ESP_LOGE(TAG, "Incomplete image");
        esp_https_ota_abort(handle);
        return OTA_RESULT_ERROR;
    }

    // 6. Validate the image + mark the new slot as the one to boot next.
    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA finish failed (%s)", esp_err_to_name(err));
        return OTA_RESULT_ERROR;
    }

    ESP_LOGI(TAG, "Update installed, rebooting");     
    return OTA_RESULT_UPDATE_READY;     
}
