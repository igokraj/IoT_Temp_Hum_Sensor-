#pragma once

#include "esp_err.h"

// Start the MQTT client (call after WiFi is connected).
// The client manages reconnection on its own.
void mqtt_start(void);


// Publish one sensor reading as JSON: {"t":23.45,"h":48.20}
// Returns ESP_ERR_INVALID_STATE when not connected to the broker.
esp_err_t mqtt_publish_reading(float temperature, float humidity);


esp_err_t mqtt_wait_for_connection(uint32_t timeout_ms);


// Deep Sleep
void mqtt_stop(void);