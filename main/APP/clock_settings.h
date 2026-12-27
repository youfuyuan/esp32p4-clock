#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t use_24_hour;
    uint8_t night_enabled;
    uint8_t night_start;
    uint8_t night_end;
    uint8_t refresh_minutes;
    uint8_t theme;
    uint8_t city;
    uint8_t alarm_enabled;
    uint8_t alarm_hour;
    uint8_t alarm_minute;
} clock_settings_t;

typedef struct {
    const char *name;
    const char *latitude;
    const char *longitude;
} clock_city_t;

unsigned clock_city_count(void);
const clock_city_t *clock_city_get(unsigned index);
void clock_settings_init(void);
clock_settings_t clock_settings_get(void);
void clock_settings_save(const clock_settings_t *settings);
