#pragma once
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include <stddef.h>

esp_err_t wifi_scan(void);
esp_err_t wifi_connect_init(void);
esp_err_t wifi_credentials_save(const char *ssid, const char *password);
esp_err_t wifi_credentials_load(char *ssid, size_t ssid_size,
                                char *password, size_t password_size);
esp_err_t wifi_credentials_delete(void);
bool wifi_operation_lock(TickType_t timeout);
void wifi_operation_unlock(void);
bool wifi_scan_in_progress(void);
