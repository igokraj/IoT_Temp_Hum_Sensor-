#include <stdio.h>
#include <stdbool.h>
#include "config.h"     // Pins definitions
#include "driver/gpio.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esp_log.h"
#include "mqtt_client.h"

#include "mqtt.h"
#include "secrets.h"    // MQTT_URI

#define MQTT_TOPIC  "esp32/sensor"      // single topic, JSON payload

static const char *TAG = "mqtt";

/* CA certificate embedded via board_build.embed_txtfiles (platformio.ini)
   EMBED_TXTFILES NUL-terminates it, so no explicit length is needed */
extern const uint8_t ca_crt_start[] asm("_binary_ca_crt_start");

static esp_mqtt_client_handle_t s_client = NULL;
static volatile bool s_connected = false;   // written by MQTT task, read by app_main

/* Runs in the context of the MQTT client task
   Keep it short: update state, log — no blocking calls */
static void mqtt_event_handler(void *arg, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_connected = true;
        ESP_LOGI(TAG, "Connected to broker");
        gpio_set_level(MQTT_LED_PIN, 1);
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_connected = false;
        ESP_LOGW(TAG, "Disconnected, client will retry automatically");
        gpio_set_level(MQTT_LED_PIN, 0);
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT error");
        gpio_set_level(MQTT_LED_PIN, 0);
        break;
    default:
        break;
    }
}

/* Configure and start the client. Connecting happens asynchronously in the
   background, so this returns long before the broker is actually reachable
   mqtts:// in MQTT_URI selects TLS; the broker is verified against the embedded CA */
void mqtt_start(void)
{
    const esp_mqtt_client_config_t cfg = {
        .broker.address.uri = MQTT_URI,
        .broker.verification.certificate = (const char *)ca_crt_start,
        .credentials.username = MQTT_USER,
        .credentials.authentication.password = MQTT_PASS,
    };

    s_client = esp_mqtt_client_init(&cfg);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(
        s_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(s_client));
}

// Format the reading as a JSON payload and publish it
esp_err_t mqtt_publish_reading(float temperature, float humidity)
{
    if (s_client == NULL || !s_connected) {
        return ESP_ERR_INVALID_STATE;   // No broker: drop this reading
    }

    char json_payload[48];
    int len = snprintf(json_payload, sizeof(json_payload),
    "{\"t\":%.2f,\"h\":%.2f}", temperature, humidity);

    // len >= sizeof means the payload was truncated
    if (len < 0 || len >= (int)sizeof(json_payload)) {
        return ESP_FAIL;
    }

    // QoS 0, no retain: fire-and-forget, a fresh reading follows next wake anyway
    int msg_id = esp_mqtt_client_publish(s_client, MQTT_TOPIC, json_payload, len, 0, 0);
    return (msg_id < 0) ? ESP_FAIL : ESP_OK;
}

/* Poll until the broker is connected, or give up after timeout_ms
   Needed because mqtt_start() connects asynchronously while deep sleep gives
   only one shot at publishing — without this wait the publish would be skipped */
esp_err_t mqtt_wait_for_connection(uint32_t timeout_ms) {

const TickType_t step = pdMS_TO_TICKS(100);
const TickType_t limit = pdMS_TO_TICKS(timeout_ms);
TickType_t waited = 0;

while(!s_connected) {
    if (waited >= limit) {
    return ESP_ERR_TIMEOUT;
    }
    vTaskDelay(step);
    waited += step;
}
return ESP_OK;
}

/* Clean shutdown before deep sleep or a reboot. Closing the TLS/TCP connection
   politely keeps the broker from logging an abrupt drop, and keeps transport errors
   out of the next boot log */
void mqtt_stop(void)
{
    if (s_client) {
        esp_mqtt_client_stop(s_client);
    }
}
