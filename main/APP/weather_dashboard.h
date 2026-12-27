#pragma once

#include "lvgl.h"
#include "shenzhen_weather.h"

void weather_dashboard_init(lv_obj_t *page, int width, int height);
void weather_dashboard_update(const shenzhen_weather_t *weather, bool connected);

const char *weather_condition(int code);
