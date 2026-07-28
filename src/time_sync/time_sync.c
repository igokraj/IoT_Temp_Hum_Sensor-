#include "esp_netif_sntp.h"
#include "esp_log.h"
#include <time.h>

#include "time_sync.h"
#include "secrets.h"    // NTP_SERVER

static const char *TAG = "time";

// Tells "clock was never set" (1970) apart from "clock survived deep sleep"
#define CLOCK_VALID_AFTER  1735689600   // 2025-01-01 00:00:00 UTC

// Check whether time synchronization is needed, and do it if so
esp_err_t time_sync_ensure(uint32_t timeout_ms)
{
    /* The RTC domain stays powered through deep sleep, so the clock only needs
       setting after a real power loss */
    if (time(NULL) > CLOCK_VALID_AFTER) {
        ESP_LOGI(TAG, "Clock already set, skipping sync");
        return ESP_OK;
    }

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(NTP_SERVER);

    // Set up and start the client (NTP)
    esp_err_t err = esp_netif_sntp_init(&config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SNTP init failed (%s)", esp_err_to_name(err));
        return err;
    }

    // Wait for the synchronization
    err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(timeout_ms));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Time sync failed (%s)", esp_err_to_name(err));
    } else {
        time_t now = time(NULL);
        struct tm timeinfo;
        char buf[32];
        gmtime_r(&now, &timeinfo);
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S UTC", &timeinfo);
        ESP_LOGI(TAG, "Time synced: %s", buf);
    }

    /* No esp_netif_sntp_deinit(): deep sleep is a full reset, so there is
       nothing to free — and that call can block forever on an lwIP IPC */
    return err;
}
