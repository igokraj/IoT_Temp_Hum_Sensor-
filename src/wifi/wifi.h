#pragma once    // add this file only once

/* Initialize WiFi in station mode and block until the first successful connection
   Credentials come from secrets.h (WIFI_SSID / WIFI_PASS) */
void wifi_init_sta(void);

/* Clean shutdown before deep sleep or a reboot. Releasing the association makes
   the next wake-up reconnect cleaner than simply cutting power to the radio */
void wifi_stop(void);
