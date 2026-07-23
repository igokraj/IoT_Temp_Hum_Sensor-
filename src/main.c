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

static const char *TAG = "app";

#define BLINK_MS 100


// Configure the status LED as a push-pull output.
static void led_init(void) {
    gpio_reset_pin(WIFI_LED_PIN);
    gpio_set_direction(WIFI_LED_PIN, GPIO_MODE_OUTPUT);
    gpio_reset_pin(MQTT_LED_PIN);
    gpio_set_direction(MQTT_LED_PIN, GPIO_MODE_OUTPUT);
    gpio_reset_pin(SENSOR_LED); 
    gpio_set_direction(SENSOR_LED, GPIO_MODE_OUTPUT); 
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
    mqtt_start();

    ESP_ERROR_CHECK(sensor_init());

    ota_start();

    bool led_on = false;

    while (1) {
        float t;
        float h;

        if (sensor_read(&t, &h) == ESP_OK) {
            ESP_LOGI(TAG, "Temperature is: %.2f C, Humidity is: %.2f %%", t, h);
            if (mqtt_publish_reading(t, h) != ESP_OK) {
                ESP_LOGW(TAG, "MQTT publish skipped!");
            }
        } else {
            ESP_LOGI(TAG, "sensor_read failed!");
        }
        led_on = !led_on;
        gpio_set_level(SENSOR_LED, led_on);
        vTaskDelay(pdMS_TO_TICKS(BLINK_MS));

            
        // vTaskDelay(pdMS_TO_TICKS(2000));
    }
}