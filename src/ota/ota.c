#include "esp_log.h"
#include "esp_system.h"        // esp_restart
#include "esp_http_client.h"
#include "esp_https_ota.h"

#include "ota.h"

static const char *TAG = "ota";

#define OTA_FIRMWARE_URL "http://192.168.1.107:8000/firmware.bin"

void ota_start(void) {
    esp_http_client_config_t http_config = {
        .url = OTA_FIRMWARE_URL,
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    ESP_LOGI(TAG, "Attempting to download update from %s", http_config.url);
    esp_err_t ret = esp_https_ota(&ota_config);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "OTA succeeded, updating...");
        esp_restart();
    } else {
        ESP_LOGE(TAG, "Firmware upgrade failed (%s)", esp_err_to_name(ret));
    }
}