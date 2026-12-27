#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#define WEATHER_FORECAST_DAYS 7

typedef struct {
    char date[11];
    float high;
    float low;
    int weather_code;
} weather_day_t;

typedef struct {
    bool valid;
    bool request_failed;
    float temperature;
    float apparent_temperature;
    float humidity;
    float wind_speed;
    int wind_direction;
    int weather_code;
    float high;
    float low;
    time_t updated_at;
    int day_count;
    weather_day_t days[WEATHER_FORECAST_DAYS];
} shenzhen_weather_t;

esp_err_t shenzhen_weather_start(EventGroupHandle_t events, EventBits_t connected_bit);
void shenzhen_weather_get(shenzhen_weather_t *out);

void shenzhen_weather_refresh_interval_changed(void);
void shenzhen_weather_city_changed(void);
