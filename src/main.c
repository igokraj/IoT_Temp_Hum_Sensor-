#include "esp_log.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "config.h"     // Pins definitions 
#include "wifi/wifi.h"
#include "sensor/sensor.h"
#include "mqtt/mqtt.h"
#include "ota/ota.h"
#include "time_sync/time_sync.h"
#include "esp_sleep.h"
#include "esp_wifi.h"

#define WAKEUP_TIME (15ULL * 1000000) 

static const char *TAG = "app";

// Configure the status LED as a push-pull output.
static void led_init(void) {
    gpio_reset_pin(WIFI_LED_PIN);
    gpio_set_direction(WIFI_LED_PIN, GPIO_MODE_OUTPUT);
    gpio_reset_pin(MQTT_LED_PIN);
    gpio_set_direction(MQTT_LED_PIN, GPIO_MODE_OUTPUT);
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
    time_sync_ensure(10000);
    mqtt_start();
    sensor_init();
    
    
    float t, h;
    bool sensor_ok = (sensor_read(&t, &h) == ESP_OK);

    if (mqtt_wait_for_connection(5000) == ESP_OK && sensor_ok) {
        ESP_LOGI(TAG, "Temperature is: %.2f C, Humidity is: %.2f %%", t, h);
        mqtt_publish_reading(t, h);
    }

    ota_diagnostic_result_t diag = ota_confirm_or_rollback(sensor_ok);
    ota_result_t ota_result = ota_check_and_update();

    mqtt_stop();
    wifi_stop();

    if (diag == OTA_DIAGNOSTIC_FAILED) {
        ota_rollback_and_reboot();
    }
    if (ota_result == OTA_RESULT_UPDATE_READY) {
        esp_restart();
    }

    esp_sleep_enable_timer_wakeup(WAKEUP_TIME);
        ESP_LOGI(TAG, "Deep sleep for %llu s", WAKEUP_TIME / 1000000);
        esp_deep_sleep_start();

}

