#pragma once

#include "esp_err.h"
#include "lvgl.h"
#include <stdbool.h>

void server_monitor_ui_init(lv_obj_t *page, int width, int height);
void server_monitor_set_active(bool active);
esp_err_t server_monitor_start(void);
