#include "esp_netif_sntp.h"
#include "esp_log.h"
#include <time.h>

#include "sntp.h"

static const char *TAG = "sntp";

esp_err_t sntp_sync_time(uint32_t timeout_ms)
{
    // Raw IP first: it is the only entry that works if DNS itself is the
    // problem. The hostnames are fallbacks for when that IP goes stale.
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(3,
            ESP_SNTP_SERVER_LIST("162.159.200.123", "pool.ntp.org", "time.google.com"));

    // Defensive: a prior cycle that timed out while still inside
    // esp_netif_tcpip_exec() could in theory leave s_storage set. Clearing
    // it first makes this call idempotent regardless of prior state.
    esp_netif_sntp_deinit();

    esp_err_t err = esp_netif_sntp_init(&config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SNTP init failed (%s)", esp_err_to_name(err));
        return err;
    }

    err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(timeout_ms));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Time sync failed (%s)", esp_err_to_name(err));
    } else {
        time_t now = time(NULL);
        ESP_LOGI(TAG, "Time synced: %s", asctime(gmtime(&now)));
    }

    esp_netif_sntp_deinit();
    return err;
}
