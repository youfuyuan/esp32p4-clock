#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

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
} shenzhen_weather_t;

esp_err_t shenzhen_weather_start(EventGroupHandle_t events, EventBits_t connected_bit);
void shenzhen_weather_get(shenzhen_weather_t *out);
