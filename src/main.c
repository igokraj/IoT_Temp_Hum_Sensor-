#include "esp_log.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"      // Must be set before "freertos/task.h"!
#include "freertos/task.h"

#include "config.h"                 // Pins definitions
#include "wifi/wifi.h"
#include "sensor/sensor.h"          // HTU21D functions
#include "mqtt/mqtt.h"              // MQTT functions
#include "ota/ota.h"                // OTA functions
#include "time_sync/time_sync.h"    // Time synchronization for TLS
#include "esp_sleep.h"              // Deep sleep
#include "esp_wifi.h"

#define WAKEUP_TIME (180 * 1000000)  // Deep sleep interval, in microseconds

static const char *TAG = "app";

// Configure the status LEDs (WiFi and MQTT connection) as outputs
static void led_init(void) {
    gpio_reset_pin(WIFI_LED_PIN);
    gpio_set_direction(WIFI_LED_PIN, GPIO_MODE_OUTPUT);
    gpio_reset_pin(MQTT_LED_PIN);
    gpio_set_direction(MQTT_LED_PIN, GPIO_MODE_OUTPUT);
}

void app_main(void) {

    led_init();                     // Status LEDs configuration

    /* Initialize NVS: required by the WiFi driver (radio calibration data),
       and used by ota.c to store the black-listed firmware version */
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_LOGI(TAG, "starting WiFi... (STA mode)");
    wifi_init_sta();                // Connect to WiFi (blocks until connected)
    time_sync_ensure(10000);        // Set the clock for TLS; no-op if already set
    mqtt_start();                   // Start the MQTT client (connects asynchronously)
    sensor_init();                  // Initialize the HTU21D temp/hum sensor

    float t, h;                                         // Temperature and humidity variables
    bool sensor_ok = (sensor_read(&t, &h) == ESP_OK);   // Health verdict for OTA diagnostics

    // Publish only if the broker is reachable and the sensor gave a valid reading
    if (mqtt_wait_for_connection(5000) == ESP_OK && sensor_ok) {
        ESP_LOGI(TAG, "Temperature is: %.2f C, Humidity is: %.2f %%", t, h);
        mqtt_publish_reading(t, h);
    }

    // Both OTA calls only report back; neither reboots on its own
    ota_diagnostic_result_t diag = ota_confirm_or_rollback(sensor_ok);
    ota_result_t ota_result = ota_check_and_update();

    /* Shut down cleanly before any of the paths below: they never return, so a
       reset here would tear down the connections mid-flight and flood the next
       boot log with transport errors */
    mqtt_stop();
    wifi_stop();

    /* Both conditions are false in a normal cycle, and execution falls through
       to deep sleep. Order matters: a broken running image must be rolled back
       rather than built upon by installing yet another update */
    if (diag == OTA_DIAGNOSTIC_FAILED) {
        ota_rollback_and_reboot();  // Boot back into the previous working version
    }
    if (ota_result == OTA_RESULT_UPDATE_READY) {
        esp_restart();              // Already written to the other slot; just boot into it
    }

    esp_sleep_enable_timer_wakeup(WAKEUP_TIME);                     // Start the wakeup timer
    ESP_LOGI(TAG, "Deep sleep for %llu s", WAKEUP_TIME / 1000000);  // us -> s
    esp_deep_sleep_start();
}
