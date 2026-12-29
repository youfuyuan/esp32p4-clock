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

/* Supply saved network names for display. No passwords are needed here. */
void wifi_ui_set_saved_networks(const char *const *names, size_t count);

/* UI events. Register from the LVGL thread or while holding its lock. */
typedef void (*wifi_ui_refresh_cb_t)(void *user_data);
typedef void (*wifi_ui_saved_submit_cb_t)(uint32_t request_id, const char *name, void *user_data);
typedef void (*wifi_ui_forget_cb_t)(const char *name, void *user_data);
void wifi_ui_set_refresh_callback(wifi_ui_refresh_cb_t callback, void *user_data);
void wifi_ui_set_saved_submit_callback(wifi_ui_saved_submit_cb_t callback, void *user_data);
void wifi_ui_set_forget_callback(wifi_ui_forget_cb_t callback, void *user_data);
/* Clear the busy indicator when the refresh has finished. Call under the LVGL lock. */
void wifi_ui_set_refreshing(bool refreshing);

typedef enum {
    WIFI_UI_IDLE,
    WIFI_UI_WORKING,
    WIFI_UI_SUCCESS,
    WIFI_UI_ERROR
} wifi_ui_status_t;

/* Called on the LVGL thread when the user presses Connect. Strings are valid
 * only during the callback. Copy them if they are needed after returning. */
typedef void (*wifi_ui_submit_cb_t)(uint32_t request_id, const char *name,
                                    const char *password, void *user_data);
void wifi_ui_set_submit_callback(wifi_ui_submit_cb_t callback, void *user_data);

/* Update the password page for the given request from the LVGL thread or under its lock.
 * Updates for requests that are no longer visible are ignored.
 * message may be NULL for the default text. The text is copied by LVGL. */
void wifi_ui_set_status(uint32_t request_id, wifi_ui_status_t status, const char *message);

/* Open the Wi-Fi interface preview from the settings page. Call under the LVGL lock. */
void wifi_ui_open(void);
/* Close the settings preview when navigating away. The startup page is unaffected. */
bool wifi_ui_close_preview(void);

/* Show the startup page until the application reports success. Call UI APIs
 * from the LVGL thread or while holding the LVGL lock. */
void wifi_ui_open_boot(void);
void wifi_ui_set_boot_status(wifi_ui_status_t status, const char *message);
