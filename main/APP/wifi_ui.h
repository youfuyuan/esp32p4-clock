#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Display data supplied by the application. Names are UTF-8, NUL-terminated. */
typedef struct {
    char name[33];
    int8_t signal_dbm;
    bool secured;
} wifi_ui_network_t;

/* Copy the supplied display data. Call from the LVGL thread or under its lock.
 * Passing NULL or zero entries clears the list. */
void wifi_ui_set_networks(const wifi_ui_network_t *networks, size_t count);

/* Open the Wi-Fi interface preview from the settings page. Call under the LVGL lock. */
void wifi_ui_open(void);
