#pragma once

#include "driver/gpio.h"

// ---- Board pin map ----
#define SENSOR_LED        GPIO_NUM_16     // SENSOR LED
#define WIFI_LED_PIN     GPIO_NUM_5      // status LED for WiFi connection
#define MQTT_LED_PIN     GPIO_NUM_4      // status LED for MQTT connection
#define I2C_MASTER_SCL_IO    GPIO_NUM_6  // SLC            
#define I2C_MASTER_SDA_IO    GPIO_NUM_7  // SDA     
