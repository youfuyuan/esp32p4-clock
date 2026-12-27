#pragma once

#include "lvgl.h"
#include "shenzhen_weather.h"

void desktop_tools_init(lv_obj_t *forecast, lv_obj_t *focus, lv_obj_t *settings, int w, int h);
void desktop_tools_weather_update(const shenzhen_weather_t *weather);
void desktop_tools_apply_settings(void);
/* Called by the clock page after a setting changes. */
void clock_ui_apply_settings(void);
uint32_t desktop_theme_color(void);
