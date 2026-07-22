#include "esp_log.h"
#include "nvs_flash.h"
#include "driver/gpio.h"

#include "config.h"     // Pins definitions 
#include "wifi.h"

static const char *TAG = "app";

// Configure the status LED as a push-pull output.
static void led_init(void) {
    gpio_reset_pin(LED_PIN);
    gpio_set_direction(LED_PIN, GPIO_MODE_OUTPUT);
}

void app_main(void) {
    
    led_init();

    // Initialize NVS (required by the WiFi driver).
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_LOGI(TAG, "ESP_WIFI_MODE_STA");
    wifi_init_sta();

   
}
