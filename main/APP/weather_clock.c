#include "weather_clock.h"
#include "shenzhen_weather.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_sntp.h"
#include "eh_host_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include <time.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>


#define CONNECTED_BIT BIT0

static const char *TAG = "desktop_clock";
static EventGroupHandle_t s_events;
extern const lv_font_t clock_digits_font;
extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
static lv_obj_t *s_pairs[3];
static lv_obj_t *s_status;
static lv_obj_t *s_date;
static int s_previous[3] = {-1, -1, -1};
static lv_obj_t *s_weather_status;
static lv_obj_t *s_weather_temp;
static lv_obj_t *s_weather_condition;
static lv_obj_t *s_weather_range;
static lv_obj_t *s_weather_values[3];
static lv_obj_t *s_weather_icon;
static int s_icon_code = -2;

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "Wi-Fi got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_events, CONNECTED_BIT);
    }
}

static void network_task(void *arg)
{
    if (strlen(CONFIG_CLOCK_WIFI_SSID) == 0) {
        ESP_LOGW(TAG, "Set Wi-Fi SSID in menuconfig");
        vTaskDelete(NULL);
        return;
    }
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL));
    wifi_config_t config = {0};

    //memcpy(config.sta.ssid, CONFIG_CLOCK_WIFI_SSID,strnlen(CONFIG_CLOCK_WIFI_SSID, sizeof(config.sta.ssid)));
    //memcpy(config.sta.password, CONFIG_CLOCK_WIFI_PASSWORD,strnlen(CONFIG_CLOCK_WIFI_PASSWORD, sizeof(config.sta.password)));

    snprintf((char *)config.sta.ssid, sizeof(config.sta.ssid), "%s", CONFIG_CLOCK_WIFI_SSID);
    snprintf((char *)config.sta.password, sizeof(config.sta.password), "%s", CONFIG_CLOCK_WIFI_PASSWORD);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &config));
    ESP_ERROR_CHECK(esp_wifi_start());
    xEventGroupWaitBits(s_events, CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_init();
    if (shenzhen_weather_start(s_events, CONNECTED_BIT) != ESP_OK) {
        ESP_LOGE(TAG, "Could not start weather task");
    }
    eh_host_coprocessor_fwver_t fw = {0};
    esp_err_t version_err = eh_host_sys_get_cp_fw_version(&fw);
    if (version_err == ESP_OK) {
        ESP_LOGI(TAG, "C6 firmware: %u.%u.%u", (unsigned)fw.major1,
                 (unsigned)fw.minor1, (unsigned)fw.patch1);
    } else {
        ESP_LOGW(TAG, "C6 firmware version query failed: %s", esp_err_to_name(version_err));
    }
    vTaskDelete(NULL);
}

static lv_obj_t *surface(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

static const char *weather_description(int code)
{
    if (code == 0) return "晴";
    if (code == 1) return "晴间少云";
    if (code == 2) return "多云";
    if (code == 3) return "阴";
    if (code == 45 || code == 48) return "雾";
    if (code >= 51 && code <= 57) return "毛毛雨";
    if (code >= 61 && code <= 65) return code == 61 ? "小雨" : code == 63 ? "中雨" : "大雨";
    if (code == 66 || code == 67) return "冻雨";
    if (code >= 71 && code <= 77) return "雪";
    if (code >= 80 && code <= 82) return "阵雨";
    if (code == 85 || code == 86) return "阵雪";
    if (code >= 95 && code <= 99) return "雷雨";
    return "未知";
}

/* Draw a compact weather symbol using LVGL shapes. Coordinates use a 100-unit canvas. */
static void icon_shape(int x, int y, int w, int h, uint32_t color, int radius)
{
    int size = lv_obj_get_width(s_weather_icon);
    int scaled_radius = radius < 0 ? LV_RADIUS_CIRCLE : radius * size / 100;
    surface(s_weather_icon, x * size / 100, y * size / 100,
            w * size / 100, h * size / 100, color, scaled_radius);
}

static void draw_weather_icon(int code)
{
    if (s_icon_code == code) return;
    s_icon_code = code;
    lv_obj_clean(s_weather_icon);
    bool sun = code >= 0 && code <= 2;
    bool cloud = code != 0;
    if (sun) {
        int cx = code == 0 ? 50 : 38;
        int cy = code == 0 ? 50 : 35;
        const int rays[8][2] = {{0,-32},{23,-23},{32,0},{23,23},{0,32},{-23,23},{-32,0},{-23,-23}};
        for (int i = 0; i < 8; i++)
            icon_shape(cx + rays[i][0] - 3, cy + rays[i][1] - 3, 6, 6, 0xF6BD52, -1);
        icon_shape(cx - 22, cy - 22, 44, 44, 0xFFD16B, -1);
    }
    if (cloud) {
        uint32_t color = code >= 51 ? 0xA8BACA : 0xD3E1EC;
        icon_shape(16, 49, 66, 22, color, 11);
        icon_shape(25, 39, 31, 31, color, -1);
        icon_shape(44, 31, 36, 36, color, -1);
        icon_shape(65, 44, 24, 24, color, -1);
    }
    if (code >= 51 && code <= 99) {
        uint32_t color = (code >= 71 && code <= 77) || code == 85 || code == 86 ? 0xE5F2FF : 0x61B9EF;
        for (int i = 0; i < 3; i++) icon_shape(29 + i * 18, 77, 6, 10, color, -1);
    }
}

static int rounded_value(float value)
{
    return (int)(value + (value < 0 ? -0.5f : 0.5f));
}

static void update_weather(lv_timer_t *timer)
{
    (void)timer;
    shenzhen_weather_t weather;
    shenzhen_weather_get(&weather);
    bool connected = s_events && (xEventGroupGetBits(s_events) & CONNECTED_BIT);
    char text[80];
    if (!weather.valid) {
        set_label_if_changed(s_weather_status, !connected ? "网络未连接" :
                             weather.request_failed ? "更新失败" : "正在获取");
        draw_weather_icon(-1);
        return;
    }
    struct tm local;
    char stamp[12] = "--:--";
    if (localtime_r(&weather.updated_at, &local)) strftime(stamp, sizeof(stamp), "%H:%M", &local);
    if (!connected) snprintf(text, sizeof(text), "网络未连接 %s", stamp);
    else if (weather.request_failed) snprintf(text, sizeof(text), "更新失败 %s", stamp);
    else snprintf(text, sizeof(text), "更新 %s", stamp);
    set_label_if_changed(s_weather_status, text);
    snprintf(text, sizeof(text), "%d°C", rounded_value(weather.temperature));
    set_label_if_changed(s_weather_temp, text);
    set_label_if_changed(s_weather_condition, weather_description(weather.weather_code));
    snprintf(text, sizeof(text), "最高 %d°   最低 %d°", rounded_value(weather.high), rounded_value(weather.low));
    set_label_if_changed(s_weather_range, text);
    snprintf(text, sizeof(text), "%d°C", rounded_value(weather.apparent_temperature));
    set_label_if_changed(s_weather_values[0], text);
    snprintf(text, sizeof(text), "%d%%", rounded_value(weather.humidity));
    set_label_if_changed(s_weather_values[1], text);
    static const char *directions[] = {"北", "东北", "东", "东南", "南", "西南", "西", "西北"};
    int direction = ((weather.wind_direction + 22) / 45) % 8;
    snprintf(text, sizeof(text), "%s %d km/h", directions[direction], rounded_value(weather.wind_speed));
    set_label_if_changed(s_weather_values[2], text);
    draw_weather_icon(weather.weather_code);
}

static void style_page(lv_obj_t *page)
{
    lv_obj_set_style_bg_color(page, lv_color_hex(0x090909), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_set_style_radius(page, 0, 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
}

static void weather_page_init(lv_obj_t *page, int sw, int sh)
{
    int margin = sw * 4 / 100;
    int width = sw - 2 * margin;
    lv_obj_t *title = make_label(page, &weather_font_48, 0xFAFAFA);
    lv_label_set_text(title, "深圳天气");
    lv_obj_set_pos(title, margin, sh * 3 / 100);
    s_weather_status = make_label(page, &weather_font_32, 0xAAAAAA);
    lv_label_set_text(s_weather_status, "网络未连接");
    lv_obj_align(s_weather_status, LV_ALIGN_TOP_RIGHT, -margin, sh * 4 / 100);

    int hero_h = sh * 43 / 100;
    lv_obj_t *hero = surface(page, margin, sh * 18 / 100, width, hero_h, 0x162632, 22);
    int icon_size = hero_h * 75 / 100;
    if (icon_size > width * 29 / 100) icon_size = width * 29 / 100;
    s_weather_icon = surface(hero, width * 6 / 100, (hero_h - icon_size) / 2,
                             icon_size, icon_size, 0x162632, 0);
    int text_x = width * 40 / 100;
    s_weather_temp = make_label(hero, &weather_font_48, 0xFFFFFF);
    lv_label_set_text(s_weather_temp, "--°C");
    lv_obj_set_pos(s_weather_temp, text_x, hero_h * 8 / 100);
    s_weather_condition = make_label(hero, &weather_font_32, 0xD3E1EC);
    lv_label_set_text(s_weather_condition, "--");
    lv_obj_set_pos(s_weather_condition, text_x, hero_h * 42 / 100);
    s_weather_range = make_label(hero, &weather_font_32, 0xA8BACA);
    lv_label_set_text(s_weather_range, "最高 --°   最低 --°");
    lv_obj_set_pos(s_weather_range, text_x, hero_h * 68 / 100);

    int gap = sw * 2 / 100;
    int card_w = (width - 2 * gap) / 3;
    int card_h = sh * 23 / 100;
    const char *names[] = {"体感", "湿度", "风速"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *card = surface(page, margin + i * (card_w + gap), sh * 64 / 100,
                                 card_w, card_h, 0x222222, 18);
        lv_obj_t *name = make_label(card, &weather_font_32, 0xAAAAAA);
        lv_label_set_text(name, names[i]);
        lv_obj_align(name, LV_ALIGN_TOP_MID, 0, card_h * 8 / 100);
        s_weather_values[i] = make_label(card, &weather_font_32, 0xFAFAFA);
        lv_label_set_text(s_weather_values[i], "--");
        lv_obj_align(s_weather_values[i], LV_ALIGN_BOTTOM_MID, 0, -card_h * 12 / 100);
    }
    lv_obj_t *source = make_label(page, &weather_font_32, 0x777777);
    lv_label_set_text(source, "数据来自 Open-Meteo");
    lv_obj_align(source, LV_ALIGN_BOTTOM_LEFT, margin, -sh * 3 / 100);
    lv_obj_t *hint = make_label(page, &weather_font_32, 0x777777);
    lv_label_set_text(hint, "右滑返回时钟");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, -margin, -sh * 3 / 100);
    update_weather(NULL);
    lv_timer_create(update_weather, 1000, NULL);
}

static void update_clock(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    struct tm local;
    bool valid = now > 1700000000 && localtime_r(&now, &local) != NULL;
    int values[3] = {-1, -1, -1};
    char date[64] = "Waiting for network time";
    if (valid) {
        values[0] = local.tm_hour;
        values[1] = local.tm_min;
        values[2] = local.tm_sec;
        strftime(date, sizeof(date), "%Y-%m-%d   %A", &local);
    }
    for (int i = 0; i < 3; i++) {
        if (values[i] == s_previous[i]) continue;
        s_previous[i] = values[i];
        char text[12];
        if (values[i] < 0) {
            lv_obj_add_flag(s_pairs[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            snprintf(text, sizeof(text), "%02d", values[i]);
            lv_label_set_text(s_pairs[i], text);
            lv_obj_center(s_pairs[i]);
            lv_obj_clear_flag(s_pairs[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (strcmp(lv_label_get_text(s_date), date) != 0) lv_label_set_text(s_date, date);
    bool connected = s_events && (xEventGroupGetBits(s_events) & CONNECTED_BIT);
    const char *status = connected ? (valid ? "Wi-Fi connected" : "Syncing time") : "Wi-Fi disconnected";
    if (strcmp(lv_label_get_text(s_status), status) != 0) lv_label_set_text(s_status, status);
}

void weather_clock_ui_init(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x090909), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_update_layout(screen);
    int sw = lv_obj_get_width(screen);
    int sh = lv_obj_get_height(screen);

    /* The weather tile sits to the right of the clock. */
    lv_obj_t *pages = lv_tileview_create(screen);
    style_page(pages);
    lv_obj_add_flag(pages, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(pages, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollbar_mode(pages, LV_SCROLLBAR_MODE_OFF);
    lv_obj_t *clock_page = lv_tileview_add_tile(pages, 0, 0, LV_DIR_RIGHT);
    lv_obj_t *weather_page = lv_tileview_add_tile(pages, 1, 0, LV_DIR_LEFT);
    style_page(weather_page);
    style_page(clock_page);
    weather_page_init(weather_page, sw, sh);
    lv_obj_update_layout(pages);
    lv_obj_set_tile(pages, clock_page, LV_ANIM_OFF);

    int margin = sw * 3 / 100;
    int gap = sw * 2 / 100;
    int w = (sw - 2 * margin - 2 * gap) / 3;
    int h = sh * 73 / 100;
    int y = sh * 13 / 100;

    s_date = make_label(clock_page, &lv_font_montserrat_28, 0xA0A0A0);
    lv_label_set_text(s_date, "Waiting for network time");
    lv_obj_set_pos(s_date, margin, sh * 4 / 100);
    const char *units[3] = {"HH", "MM", "SS"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *card = surface(clock_page, margin + i * (w + gap), y, w, h, 0x222222, 22);
        s_pairs[i] = make_label(card, &clock_digits_font, 0xFAFAFA);
        lv_label_set_text(s_pairs[i], "00");
        lv_obj_center(s_pairs[i]);
        lv_obj_t *unit = make_label(card, &lv_font_montserrat_24, 0xAAAAAA);
        lv_label_set_text(unit, units[i]);
        lv_obj_set_pos(unit, 20, 16);
        /* The hinge is drawn last, across the digits as in a flip display. */
        surface(card, 0, h / 2, w, 5, 0x090909, 0);
    }
    lv_obj_t *hint = make_label(clock_page, &weather_font_32, 0x777777);
    lv_label_set_text(hint, "左滑查看天气");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, margin, -sh / 25);
    s_status = make_label(clock_page, &lv_font_montserrat_16, 0x777777);
    lv_label_set_text(s_status, "Wi-Fi disconnected");
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_RIGHT, -margin, -sh / 25);
    update_clock(NULL);
    lv_timer_create(update_clock, 250, NULL);
}

esp_err_t weather_clock_start(void)
{
    setenv("TZ", "CST-8", 1);
    tzset();
    s_events = xEventGroupCreate();
    if (!s_events) return ESP_ERR_NO_MEM;
    return xTaskCreate(network_task, "clock_network", 6144, NULL, 5, NULL) == pdPASS
        ? ESP_OK : ESP_ERR_NO_MEM;
}
