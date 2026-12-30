#pragma once

#include "lvgl.h"
#include "shenzhen_weather.h"

enum {
    DESKTOP_APP_CLOCK,
    DESKTOP_APP_WEATHER,
    DESKTOP_APP_FORECAST,
    DESKTOP_APP_FOCUS,
    DESKTOP_APP_TIMER,
    DESKTOP_APP_SETTINGS,
    DESKTOP_APP_XIAOZHI,
    DESKTOP_APP_SERVER,
    DESKTOP_APP_COUNT
};

void desktop_home_init(lv_obj_t *screen, lv_obj_t *const pages[DESKTOP_APP_COUNT], int width, int height);
int desktop_home_nav_height(int screen_height);
void desktop_home_update(const shenzhen_weather_t *weather, bool connected, int rssi);
