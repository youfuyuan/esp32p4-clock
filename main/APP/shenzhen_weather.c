#include "shenzhen_weather.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/task.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "shenzhen_weather";
static const char *const forecast_url =
    "https://api.open-meteo.com/v1/forecast?latitude=22.55&longitude=114.06"
    "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,"
    "wind_speed_10m,wind_direction_10m"
    "&daily=temperature_2m_max,temperature_2m_min&timezone=Asia%2FShanghai&forecast_days=1";

#define RESPONSE_LIMIT 8192
typedef struct {
    char *data;
    size_t length;
    bool overflow;
} response_t;

static portMUX_TYPE s_weather_lock = portMUX_INITIALIZER_UNLOCKED;
static shenzhen_weather_t s_weather;
static EventGroupHandle_t s_events;
static EventBits_t s_connected_bit;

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

static bool read_first_number(const cJSON *object, const char *key, float *out)
{
    const cJSON *array = cJSON_GetObjectItemCaseSensitive(object, key);
    const cJSON *value = cJSON_GetArrayItem(array, 0);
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
    float code, direction;
    bool ok = read_number(current, "temperature_2m", &result->temperature)
        && read_number(current, "apparent_temperature", &result->apparent_temperature)
        && read_number(current, "relative_humidity_2m", &result->humidity)
        && read_number(current, "wind_speed_10m", &result->wind_speed)
        && read_number(current, "wind_direction_10m", &direction)
        && read_number(current, "weather_code", &code)
        && read_first_number(daily, "temperature_2m_max", &result->high)
        && read_first_number(daily, "temperature_2m_min", &result->low);
    if (ok && direction >= 0 && direction <= 360 && code >= 0 && code <= 99
        && result->humidity >= 0 && result->humidity <= 100 && result->wind_speed >= 0) {
        result->wind_direction = (int)direction;
        result->weather_code = (int)code;
        result->updated_at = time(NULL);
        result->valid = true;
        result->request_failed = false;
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
    esp_http_client_config_t config = {
        .url = forecast_url,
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
        shenzhen_weather_t next = {0};
        bool ok = fetch_forecast(&next);
        portENTER_CRITICAL(&s_weather_lock);
        if (ok) s_weather = next;
        else s_weather.request_failed = true;
        portEXIT_CRITICAL(&s_weather_lock);
        uint32_t delay_ms = ok ? CONFIG_CLOCK_WEATHER_REFRESH_MINUTES * 60000U : 60000U;
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
    }
}

esp_err_t shenzhen_weather_start(EventGroupHandle_t events, EventBits_t connected_bit)
{
    s_events = events;
    s_connected_bit = connected_bit;
    return xTaskCreate(weather_task, "shenzhen_weather", 12288, NULL, 4, NULL) == pdPASS
        ? ESP_OK : ESP_ERR_NO_MEM;
}

void shenzhen_weather_get(shenzhen_weather_t *out)
{
    portENTER_CRITICAL(&s_weather_lock);
    *out = s_weather;
    portEXIT_CRITICAL(&s_weather_lock);
}
