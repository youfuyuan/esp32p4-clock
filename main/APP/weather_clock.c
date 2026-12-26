#include "weather_clock.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_sntp.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "nvs_flash.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include <time.h>
#include <stdio.h>
#include <string.h>

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1
#define WEATHER_URL "https://api.open-meteo.com/v1/forecast?latitude=22.5431&longitude=114.0579&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max&timezone=Asia%2FShanghai&forecast_days=7"

static const char *TAG = "weather_clock";
static EventGroupHandle_t s_wifi_events;
static int s_retry_num;
static lv_obj_t *s_time_label, *s_date_label, *s_temp_label, *s_desc_label, *s_feel_label, *s_hum_label, *s_wind_label, *s_city_label, *s_net_label, *s_forecast_label, *s_update_label;
static portMUX_TYPE s_data_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_wifi_ok;
static bool s_weather_ok;
static float s_temp, s_feel, s_wind;
static int s_humidity, s_code;
static char s_forecast[512] = "正在获取天气预报…";
static char s_update_text[48] = "等待网络连接";

static const char *weather_desc(int code)
{
    if (code == 0) return "晴朗";
    if (code <= 3) return "多云";
    if (code == 45 || code == 48) return "雾";
    if (code >= 51 && code <= 57) return "毛毛雨";
    if (code >= 61 && code <= 67) return "降雨";
    if (code >= 71 && code <= 77) return "降雪";
    if (code >= 80 && code <= 82) return "阵雨";
    if (code >= 85 && code <= 86) return "阵雪";
    if (code >= 95) return "雷雨";
    return "天气状况未知";
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (s_retry_num++ < 10) esp_wifi_connect();
        else xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
        portENTER_CRITICAL(&s_data_mux); s_wifi_ok = false; portEXIT_CRITICAL(&s_data_mux);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_retry_num = 0;
        portENTER_CRITICAL(&s_data_mux); s_wifi_ok = true; portEXIT_CRITICAL(&s_data_mux);
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

static esp_err_t wifi_start(void)
{
#if !defined(CONFIG_CLOCK_WIFI_SSID)
    ESP_LOGE(TAG, "Wi-Fi SSID is not configured. Set it in idf.py menuconfig -> Smart Weather Clock.");
    return ESP_ERR_INVALID_STATE;
#else
    if (strlen(CONFIG_CLOCK_WIFI_SSID) == 0) { ESP_LOGE(TAG, "Wi-Fi SSID is empty. Set it in idf.py menuconfig -> Smart Weather Clock."); return ESP_ERR_INVALID_STATE; }
    s_wifi_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));
    wifi_config_t wifi_cfg = {0};
    strlcpy((char *)wifi_cfg.sta.ssid, CONFIG_CLOCK_WIFI_SSID, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, CONFIG_CLOCK_WIFI_PASSWORD, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(30000));
    return (bits & WIFI_CONNECTED_BIT) ? ESP_OK : ESP_FAIL;
#endif
}

typedef struct { char *buf; int len; int cap; } http_buf_t;
static esp_err_t http_event(esp_http_client_event_t *evt)
{
    http_buf_t *b = (http_buf_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data_len > 0 && b && b->len + evt->data_len < b->cap) {
        memcpy(b->buf + b->len, evt->data, evt->data_len); b->len += evt->data_len; b->buf[b->len] = 0;
    }
    return ESP_OK;
}

static void weather_fetch(void)
{
    char *body = calloc(1, 12288);
    if (!body) return;
    http_buf_t hb = {.buf = body, .len = 0, .cap = 12288};
    esp_http_client_config_t cfg = {.url = WEATHER_URL, .event_handler = http_event, .user_data = &hb, .timeout_ms = 15000, .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048, .buffer_size_tx = 1024};
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK || status != 200 || hb.len == 0) { ESP_LOGE(TAG, "Weather HTTP failed: %s status=%d", esp_err_to_name(err), status); free(body); return; }
    cJSON *root = cJSON_Parse(body); free(body);
    if (!root) return;
    cJSON *cur = cJSON_GetObjectItem(root, "current");
    cJSON *daily = cJSON_GetObjectItem(root, "daily");
    if (cur) {
        float temp = (float)cJSON_GetObjectItem(cur, "temperature_2m")->valuedouble;
        float feel = (float)cJSON_GetObjectItem(cur, "apparent_temperature")->valuedouble;
        float wind = (float)cJSON_GetObjectItem(cur, "wind_speed_10m")->valuedouble;
        int hum = cJSON_GetObjectItem(cur, "relative_humidity_2m")->valueint;
        int code = cJSON_GetObjectItem(cur, "weather_code")->valueint;
        char forecast[512] = {0};
        if (daily) {
            cJSON *dates=cJSON_GetObjectItem(daily,"time"), *codes=cJSON_GetObjectItem(daily,"weather_code"), *maxs=cJSON_GetObjectItem(daily,"temperature_2m_max"), *mins=cJSON_GetObjectItem(daily,"temperature_2m_min"), *rains=cJSON_GetObjectItem(daily,"precipitation_probability_max");
            int n = cJSON_GetArraySize(dates); int off = 0;
            for (int i=0; i<n && i<7; i++) {
                const char *date = cJSON_GetArrayItem(dates,i)->valuestring;
                int code_i = cJSON_GetArrayItem(codes,i)->valueint;
                double hi = cJSON_GetArrayItem(maxs,i)->valuedouble, lo = cJSON_GetArrayItem(mins,i)->valuedouble;
                int rain = cJSON_GetArrayItem(rains,i)->valueint;
                off += snprintf(forecast+off, sizeof(forecast)-off, "%s  %s  %.0f° / %.0f°  降雨%d%%\n", date+5, weather_desc(code_i), hi, lo, rain);
                if (off >= (int)sizeof(forecast)-80) break;
            }
        }
        portENTER_CRITICAL(&s_data_mux);
        s_temp=temp; s_feel=feel; s_wind=wind; s_humidity=hum; s_code=code; s_weather_ok=true;
        if (forecast[0]) strlcpy(s_forecast, forecast, sizeof(s_forecast));
        struct tm tm_now; time_t now=time(NULL); localtime_r(&now,&tm_now); strftime(s_update_text,sizeof(s_update_text),"更新于 %H:%M",&tm_now);
        portEXIT_CRITICAL(&s_data_mux);
    }
    cJSON_Delete(root);
}

static void clock_task(void *arg)
{
    setenv("TZ", "CST-8", 1); tzset();
    while (1) {
        esp_err_t wifi_ret = wifi_start();
        if (wifi_ret != ESP_OK) {
            ESP_LOGW(TAG, "Wi-Fi not connected yet; waiting for station event");
            xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
        }
        ESP_LOGI(TAG, "Wi-Fi connected; starting SNTP");
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, "ntp.aliyun.com");
        esp_sntp_init();
        for (int i=0; i<20 && time(NULL)<1700000000; i++) vTaskDelay(pdMS_TO_TICKS(500));
        while (1) { weather_fetch(); vTaskDelay(pdMS_TO_TICKS(CONFIG_CLOCK_WEATHER_REFRESH_MINUTES * 60000)); }
    }
}

static void clock_ui_timer(lv_timer_t *timer)
{
    (void)timer;
    time_t now=time(NULL); struct tm t; localtime_r(&now,&t);
    char tb[24], db[48];
    if (now > 1700000000) { strftime(tb,sizeof(tb),"%H:%M:%S",&t); strftime(db,sizeof(db),"%Y年%m月%d日  %A",&t); }
    else { snprintf(tb,sizeof(tb),"--:--:--"); snprintf(db,sizeof(db),"正在等待网络校时"); }
    lv_label_set_text(s_time_label,tb); lv_label_set_text(s_date_label,db);
    bool wifi, ok; float temp, feel, wind; int hum, code; char fc[512], upd[48];
    portENTER_CRITICAL(&s_data_mux); wifi=s_wifi_ok; ok=s_weather_ok; temp=s_temp; feel=s_feel; wind=s_wind; hum=s_humidity; code=s_code; strlcpy(fc,s_forecast,sizeof(fc)); strlcpy(upd,s_update_text,sizeof(upd)); portEXIT_CRITICAL(&s_data_mux);
    lv_label_set_text(s_net_label,wifi?"● Wi-Fi 已连接":"○ Wi-Fi 未连接");
    if (ok) { char b[32]; snprintf(b,sizeof(b),"%.1f°",temp); lv_label_set_text(s_temp_label,b); snprintf(b,sizeof(b),"体感 %.1f°",feel); lv_label_set_text(s_feel_label,b); snprintf(b,sizeof(b),"湿度 %d%%",hum); lv_label_set_text(s_hum_label,b); snprintf(b,sizeof(b),"风速 %.1f km/h",wind); lv_label_set_text(s_wind_label,b); lv_label_set_text(s_desc_label,weather_desc(code)); lv_label_set_text(s_forecast_label,fc); lv_label_set_text(s_update_label,upd); }
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *txt, uint32_t color, const lv_font_t *font)
{
    lv_obj_t *o=lv_label_create(parent); lv_label_set_text(o,txt); lv_obj_set_style_text_color(o,lv_color_hex(color),0); lv_obj_set_style_text_font(o,font,0); return o;
}

void weather_clock_ui_init(void)
{
    lv_obj_t *scr=lv_scr_act(); lv_obj_clean(scr); lv_obj_set_style_bg_color(scr,lv_color_hex(0x07111F),0); lv_obj_set_style_bg_opa(scr,LV_OPA_COVER,0);
    s_city_label=make_label(scr,"SHENZHEN  ·  深圳",0x8FB3D9,&lv_font_montserrat_24); lv_obj_align(s_city_label,LV_ALIGN_TOP_LEFT,58,38);
    s_net_label=make_label(scr,"○ Wi-Fi 未连接",0xF59E0B,&lv_font_montserrat_20); lv_obj_align(s_net_label,LV_ALIGN_TOP_RIGHT,-58,42);
    s_time_label=make_label(scr,"--:--:--",0xF8FAFC,&lv_font_montserrat_48); lv_obj_align(s_time_label,LV_ALIGN_TOP_LEFT,54,112);
    s_date_label=make_label(scr,"正在等待网络校时",0x94A3B8,&lv_font_montserrat_24); lv_obj_align(s_date_label,LV_ALIGN_TOP_LEFT,62,205);
    lv_obj_t *card=lv_obj_create(scr); lv_obj_set_size(card,590,440); lv_obj_align(card,LV_ALIGN_TOP_LEFT,58,300); lv_obj_set_style_bg_color(card,lv_color_hex(0x13243A),0); lv_obj_set_style_border_width(card,0,0); lv_obj_set_style_radius(card,28,0); lv_obj_set_style_pad_all(card,30,0);
    s_desc_label=make_label(card,"天气加载中",0xC7D9EE,&lv_font_montserrat_28); lv_obj_align(s_desc_label,LV_ALIGN_TOP_LEFT,0,0);
    s_temp_label=make_label(card,"--.-°",0xFFFFFF,&lv_font_montserrat_48); lv_obj_align(s_temp_label,LV_ALIGN_TOP_LEFT,0,62);
    s_feel_label=make_label(card,"体感 --.-°",0xA9C0D9,&lv_font_montserrat_24); lv_obj_align(s_feel_label,LV_ALIGN_TOP_LEFT,0,160);
    s_hum_label=make_label(card,"湿度 --%",0xA9C0D9,&lv_font_montserrat_24); lv_obj_align(s_hum_label,LV_ALIGN_TOP_LEFT,0,220);
    s_wind_label=make_label(card,"风速 -- km/h",0xA9C0D9,&lv_font_montserrat_24); lv_obj_align(s_wind_label,LV_ALIGN_TOP_LEFT,0,280);
    lv_obj_t *fc_card=lv_obj_create(scr); lv_obj_set_size(fc_card,1130,440); lv_obj_align(fc_card,LV_ALIGN_TOP_LEFT,690,300); lv_obj_set_style_bg_color(fc_card,lv_color_hex(0x13243A),0); lv_obj_set_style_border_width(fc_card,0,0); lv_obj_set_style_radius(fc_card,28,0); lv_obj_set_style_pad_all(fc_card,28,0);
    lv_obj_t *fct=make_label(fc_card,"未来 7 天预报",0xC7D9EE,&lv_font_montserrat_28); lv_obj_align(fct,LV_ALIGN_TOP_LEFT,0,0);
    s_forecast_label=make_label(fc_card,"等待天气数据…",0xDCE8F5,&lv_font_montserrat_20); lv_obj_set_width(s_forecast_label,1060); lv_label_set_long_mode(s_forecast_label,LV_LABEL_LONG_WRAP); lv_obj_align(s_forecast_label,LV_ALIGN_TOP_LEFT,0,65);
    s_update_label=make_label(scr,"数据来源 Open-Meteo",0x64748B,&lv_font_montserrat_16); lv_obj_align(s_update_label,LV_ALIGN_BOTTOM_RIGHT,-58,-32);
    lv_timer_create(clock_ui_timer,1000,NULL);
}

esp_err_t weather_clock_start(void)
{
    BaseType_t ok=xTaskCreate(clock_task,"clock_network",8192,NULL,5,NULL);
    return ok==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
}
