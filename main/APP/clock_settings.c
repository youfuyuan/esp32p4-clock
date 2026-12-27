#include "clock_settings.h"
#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"

static const clock_city_t cities[] = {
    {"深圳", "22.55", "114.06"}, {"北京", "39.90", "116.41"},
    {"上海", "31.23", "121.47"}, {"广州", "23.13", "113.26"},
    {"杭州", "30.27", "120.16"}, {"成都", "30.57", "104.07"}
};

unsigned clock_city_count(void) { return sizeof(cities) / sizeof(cities[0]); }

const clock_city_t *clock_city_get(unsigned index)
{
    return &cities[index < clock_city_count() ? index : 0];
}

static const char *TAG = "clock_settings";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static clock_settings_t s_settings = {
    .use_24_hour = 1, .night_enabled = 1, .night_start = 22, .night_end = 7,
    .refresh_minutes = CONFIG_CLOCK_WEATHER_REFRESH_MINUTES, .theme = 0,
    .city = 0, .alarm_enabled = 0, .alarm_hour = 7, .alarm_minute = 0
};

static bool valid(const clock_settings_t *s)
{
    return s->use_24_hour <= 1 && s->night_enabled <= 1 && s->night_start < 24
        && s->night_end < 24 && s->refresh_minutes >= 5 && s->refresh_minutes <= 180
        && s->theme < 3 && s->city < clock_city_count() && s->alarm_enabled <= 1
        && s->alarm_hour < 24 && s->alarm_minute < 60;
}

void clock_settings_init(void)
{
    nvs_handle_t handle;
    if (nvs_open("clock_ui", NVS_READONLY, &handle) != ESP_OK) return;
    clock_settings_t saved;
    size_t size = sizeof(saved);
    if (nvs_get_blob(handle, "settings_v2", &saved, &size) == ESP_OK
        && size == sizeof(saved) && valid(&saved)) {
        portENTER_CRITICAL(&s_lock);
        s_settings = saved;
        portEXIT_CRITICAL(&s_lock);
    } else {
        uint8_t legacy[6];
        size = sizeof(legacy);
        if (nvs_get_blob(handle, "settings_v1", legacy, &size) == ESP_OK && size == sizeof(legacy)) {
            saved = s_settings;
            saved.use_24_hour = legacy[0]; saved.night_enabled = legacy[1];
            saved.night_start = legacy[2]; saved.night_end = legacy[3];
            saved.refresh_minutes = legacy[4]; saved.theme = legacy[5];
            if (valid(&saved)) s_settings = saved;
        }
    }
    nvs_close(handle);
}

clock_settings_t clock_settings_get(void)
{
    clock_settings_t copy;
    portENTER_CRITICAL(&s_lock);
    copy = s_settings;
    portEXIT_CRITICAL(&s_lock);
    return copy;
}

void clock_settings_save(const clock_settings_t *settings)
{
    if (!settings || !valid(settings)) return;
    portENTER_CRITICAL(&s_lock);
    s_settings = *settings;
    portEXIT_CRITICAL(&s_lock);
    nvs_handle_t handle;
    esp_err_t err = nvs_open("clock_ui", NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, "settings_v2", settings, sizeof(*settings));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Could not save settings: %s", esp_err_to_name(err));
}
