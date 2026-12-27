#include "shenzhen_weather.h"
#include "clock_settings.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/task.h"
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static const char *TAG = "shenzhen_weather";
static const char *const forecast_query =
    "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,"
    "wind_speed_10m,wind_direction_10m"
    "&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=Asia%2FShanghai&forecast_days=7";

#define RESPONSE_LIMIT 16384
typedef struct {
    char *data;
    size_t length;
    bool overflow;
} response_t;

static portMUX_TYPE s_weather_lock = portMUX_INITIALIZER_UNLOCKED;
static shenzhen_weather_t s_weather;
static EventGroupHandle_t s_events;
static EventBits_t s_connected_bit;
static TaskHandle_t s_task;
static unsigned s_generation;

static esp_err_t receive_data(esp_http_client_event_t *event)
{
    response_t *response = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
        size_t count = (size_t)event->data_len;
        if (count > RESPONSE_LIMIT - response->length) {
            response->overflow = true;
            return ESP_FAIL;
        }
        memcpy(response->data + response->length, event->data, count);
        response->length += count;
        response->data[response->length] = '\0';
    }
    return ESP_OK;
}

static bool read_number(const cJSON *object, const char *key, float *out)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(value) || !isfinite(value->valuedouble)) return false;
    *out = (float)value->valuedouble;
    return isfinite(*out);
}

static bool read_array_number(const cJSON *array, int index, float *out)
{
    const cJSON *value = cJSON_GetArrayItem(array, index);
    if (!cJSON_IsNumber(value) || !isfinite(value->valuedouble)) return false;
    *out = (float)value->valuedouble;
    return isfinite(*out);
}

static bool parse_forecast(const char *data, shenzhen_weather_t *result)
{
    cJSON *root = cJSON_Parse(data);
    if (!root) return false;
    const cJSON *current = cJSON_GetObjectItemCaseSensitive(root, "current");
    const cJSON *daily = cJSON_GetObjectItemCaseSensitive(root, "daily");
    const cJSON *dates = cJSON_GetObjectItemCaseSensitive(daily, "time");
    const cJSON *highs = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_max");
    const cJSON *lows = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_min");
    const cJSON *codes = cJSON_GetObjectItemCaseSensitive(daily, "weather_code");
    float code, direction;
    bool ok = read_number(current, "temperature_2m", &result->temperature)
        && read_number(current, "apparent_temperature", &result->apparent_temperature)
        && read_number(current, "relative_humidity_2m", &result->humidity)
        && read_number(current, "wind_speed_10m", &result->wind_speed)
        && read_number(current, "wind_direction_10m", &direction)
        && read_number(current, "weather_code", &code);
    if (ok && direction >= 0 && direction <= 360 && code >= 0 && code <= 99
        && result->humidity >= 0 && result->humidity <= 100 && result->wind_speed >= 0) {
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
            const cJSON *date = cJSON_GetArrayItem(dates, i);
            weather_day_t *day = &result->days[i];
            float day_code;
            if (!cJSON_IsString(date) || !date->valuestring || strlen(date->valuestring) != 10
                || !read_array_number(highs, i, &day->high)
                || !read_array_number(lows, i, &day->low)
                || !read_array_number(codes, i, &day_code)
                || day_code < 0 || day_code > 99 || day->high < day->low) break;
            memcpy(day->date, date->valuestring, 10);
            day->date[10] = '\0';
            day->weather_code = (int)day_code;
            result->day_count++;
        }
        ok = result->day_count > 0;
        if (ok) {
            result->high = result->days[0].high;
            result->low = result->days[0].low;
            result->wind_direction = (int)direction;
            result->weather_code = (int)code;
            result->updated_at = time(NULL);
            result->valid = true;
            result->request_failed = false;
        }
    } else {
        ok = false;
    }
    cJSON_Delete(root);
    return ok;
}

static bool fetch_forecast(shenzhen_weather_t *result)
{
    response_t response = {.data = calloc(RESPONSE_LIMIT + 1, 1)};
    if (!response.data) return false;
    const clock_city_t *city = clock_city_get(clock_settings_get().city);
    char url[512];
    int length = snprintf(url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s%s",
        city->latitude, city->longitude, forecast_query);
    if (length < 0 || length >= sizeof(url)) { free(response.data); return false; }
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = 12000,
        .event_handler = receive_data,
        .user_data = &response,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    bool ok = false;
    if (client) {
        esp_err_t err = esp_http_client_perform(client);
        int status = esp_http_client_get_status_code(client);
        if (err == ESP_OK && status == 200 && !response.overflow) {
            ok = parse_forecast(response.data, result);
        }
        if (!ok) ESP_LOGW(TAG, "Forecast request failed: %s, HTTP %d", esp_err_to_name(err), status);
        esp_http_client_cleanup(client);
    }
    free(response.data);
    return ok;
}

static void weather_task(void *arg)
{
    (void)arg;
    for (;;) {
        xEventGroupWaitBits(s_events, s_connected_bit, pdFALSE, pdTRUE, portMAX_DELAY);
        /* HTTPS certificate validation needs the clock to have synchronized. */
        if (time(NULL) < 1700000000) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        portENTER_CRITICAL(&s_weather_lock);
        unsigned generation = s_generation;
        portEXIT_CRITICAL(&s_weather_lock);
        shenzhen_weather_t next = {0};
        bool ok = fetch_forecast(&next);
        portENTER_CRITICAL(&s_weather_lock);
        if (generation == s_generation) {
            if (ok) s_weather = next;
            else s_weather.request_failed = true;
        }
        portEXIT_CRITICAL(&s_weather_lock);
        uint32_t delay_ms = ok ? clock_settings_get().refresh_minutes * 60000U : 60000U;
        /* A settings change wakes the task to apply the new interval. */
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(delay_ms));
    }
}

esp_err_t shenzhen_weather_start(EventGroupHandle_t events, EventBits_t connected_bit)
{
    s_events = events;
    s_connected_bit = connected_bit;
    return xTaskCreate(weather_task, "shenzhen_weather", 12288, NULL, 4, &s_task) == pdPASS
        ? ESP_OK : ESP_ERR_NO_MEM;
}

void shenzhen_weather_get(shenzhen_weather_t *out)
{
    portENTER_CRITICAL(&s_weather_lock);
    *out = s_weather;
    portEXIT_CRITICAL(&s_weather_lock);
}

void shenzhen_weather_refresh_interval_changed(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

void shenzhen_weather_city_changed(void)
{
    portENTER_CRITICAL(&s_weather_lock);
    ++s_generation;
    memset(&s_weather, 0, sizeof(s_weather));
    portEXIT_CRITICAL(&s_weather_lock);
    if (s_task) xTaskNotifyGive(s_task);
}
