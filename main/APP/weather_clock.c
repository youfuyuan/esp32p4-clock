#include "weather_clock.h"
#include "clock_settings.h"
#include "desktop_tools.h"
#include "desktop_home.h"
#include "countdown_timer.h"
#include "shenzhen_weather.h"
#include "weather_dashboard.h"
#include "wifi_ui.h"
#include "wifi_connect.h"
#include "xiaozhi_app.h"
#include "server_monitor.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_sntp.h"
#include "esp_timer.h"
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
static lv_obj_t *s_pairs[3];
static lv_obj_t *s_cards[3];
static lv_obj_t *s_hour_unit;
static lv_obj_t *s_status;
static lv_obj_t *s_date;
static int s_previous[3] = {-1, -1, -1};
static int s_wifi_rssi = 0;

static void wifi_status_task(void *arg)
{
    (void)arg;
    for (;;) {
        xEventGroupWaitBits(s_events, CONNECTED_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
        int rssi = 0;
        if (esp_wifi_sta_get_rssi(&rssi) == ESP_OK) __atomic_store_n(&s_wifi_rssi, rssi, __ATOMIC_RELAXED);
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}

static void wifi_boot_status(wifi_ui_status_t status, const char *message)
{
    if (!lvgl_port_lock(1000)) return;
    wifi_ui_set_boot_status(status, message);
    lvgl_port_unlock();
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        __atomic_store_n(&s_wifi_rssi, 0, __ATOMIC_RELAXED);
        char ssid[33] = {0};
        char password[65] = {0};
        bool has_credentials = wifi_credentials_load(ssid, sizeof(ssid),
                                                      password, sizeof(password)) == ESP_OK
                               && ssid[0] != '\0';
        if (has_credentials && !wifi_scan_in_progress()) {
            wifi_boot_status(WIFI_UI_WORKING, "正在重连已保存的网络");
            esp_wifi_connect();
        } else {
            wifi_boot_status(WIFI_UI_IDLE, "请选择网络以继续");
        }
        for (size_t i = 0; i < sizeof(password); i++) password[i] = '\0';
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        ESP_LOGI(TAG, "Wi-Fi got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_events, CONNECTED_BIT);
        wifi_boot_status(WIFI_UI_SUCCESS, "连接成功");
    }
}

static void network_task(void *arg)
{
    char ssid[33] = {0};
    char password[65] = {0};
    esp_err_t credentials_err = wifi_credentials_load(ssid, sizeof(ssid),
                                                       password, sizeof(password));
    bool s_boot_credentials_loaded = credentials_err == ESP_OK && ssid[0] != '\0';

    if (wifi_operation_lock(pdMS_TO_TICKS(30000))) {
        esp_err_t wifi_ret = ESP_OK;
        if (s_boot_credentials_loaded) {
            wifi_config_t config = {0};
            size_t ssid_len = strnlen(ssid, sizeof(ssid));
            size_t password_len = strnlen(password, sizeof(password));
            memcpy(config.sta.ssid, ssid,
                   ssid_len < sizeof(config.sta.ssid) ? ssid_len : sizeof(config.sta.ssid) - 1);
            memcpy(config.sta.password, password,
                   password_len < sizeof(config.sta.password) ? password_len : sizeof(config.sta.password) - 1);
            config.sta.threshold.authmode = WIFI_AUTH_OPEN;
            esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(300));
            wifi_ret = esp_wifi_set_config(WIFI_IF_STA, &config);
            if (wifi_ret != ESP_OK) {
                ESP_LOGE(TAG, "设置Wi-Fi配置失败: %s", esp_err_to_name(wifi_ret));
            }
        }
        if (wifi_ret == ESP_OK) {
            wifi_ret = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
            if (wifi_ret != ESP_OK) {
                ESP_LOGE(TAG, "注册WIFI事件失败: %s", esp_err_to_name(wifi_ret));
            }
        }
        if (wifi_ret == ESP_OK) {
            wifi_ret = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
            if (wifi_ret != ESP_OK) {
                ESP_LOGE(TAG, "注册IP事件失败: %s", esp_err_to_name(wifi_ret));
            }
        }
        if (wifi_ret == ESP_OK) {
            wifi_ret = esp_wifi_set_mode(WIFI_MODE_STA);
            if (wifi_ret != ESP_OK) {
                ESP_LOGE(TAG, "设置STA模式失败: %s", esp_err_to_name(wifi_ret));
            }
        }
        if (wifi_ret == ESP_OK) {
            if (s_boot_credentials_loaded) {
                wifi_boot_status(WIFI_UI_WORKING, "正在连接已保存的网络");
            } else {
                wifi_boot_status(WIFI_UI_IDLE, "请选择网络以继续");
            }
            wifi_ret = esp_wifi_start();
            if (wifi_ret != ESP_OK && wifi_ret != ESP_ERR_WIFI_CONN) {
                ESP_LOGE(TAG, "启动WIFI失败: %s", esp_err_to_name(wifi_ret));
            }
        }
        if (wifi_ret == ESP_OK || wifi_ret == ESP_ERR_WIFI_CONN) {
            if (s_boot_credentials_loaded) {
                wifi_ret = esp_wifi_connect();
                if (wifi_ret == ESP_ERR_WIFI_CONN) {
                    ESP_LOGW(TAG, "WIFI状态忙，正在重置连接状态");
                    esp_wifi_disconnect();
                    vTaskDelay(pdMS_TO_TICKS(300));
                    wifi_ret = esp_wifi_connect();
                }
                if (wifi_ret != ESP_OK) {
                    ESP_LOGE(TAG, "发起WIFI连接失败: %s", esp_err_to_name(wifi_ret));
                    wifi_boot_status(WIFI_UI_ERROR, "无法连接已保存的网络");
                }
            }
        }
        wifi_operation_unlock();
    } else {
        ESP_LOGE(TAG, "等待Wi-Fi操作锁超时");
    }
    for (size_t i = 0; i < sizeof(ssid); i++) ssid[i] = '\0';
    for (size_t i = 0; i < sizeof(password); i++) password[i] = '\0';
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

static void style_page(lv_obj_t *page)
{
    lv_obj_set_style_bg_color(page, lv_color_hex(0x101827), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_set_style_radius(page, 0, 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
}

static void update_weather(lv_timer_t *timer)
{
    (void)timer;
    shenzhen_weather_t weather;
    shenzhen_weather_get(&weather);
    bool connected = s_events && (xEventGroupGetBits(s_events) & CONNECTED_BIT);
    weather_dashboard_update(&weather, connected);
    desktop_tools_weather_update(&weather);
    desktop_home_update(&weather, connected, __atomic_load_n(&s_wifi_rssi, __ATOMIC_RELAXED));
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
        clock_settings_t cfg = clock_settings_get();
        values[0] = cfg.use_24_hour ? local.tm_hour : (local.tm_hour % 12 ? local.tm_hour % 12 : 12);
        if (s_hour_unit) {
            const char *unit = cfg.use_24_hour ? "HH" : local.tm_hour < 12 ? "AM" : "PM";
            if (strcmp(lv_label_get_text(s_hour_unit), unit)) lv_label_set_text(s_hour_unit, unit);
        }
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

void clock_ui_apply_settings(void)
{
    for (int i = 0; i < 3; i++) {
        if (s_cards[i]) {
            lv_obj_set_style_border_width(s_cards[i], 2, 0);
            lv_obj_set_style_border_color(s_cards[i], lv_color_hex(desktop_theme_color()), 0);
        }
        s_previous[i] = -1;
    }
    if (s_date) update_clock(NULL);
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
    int screen_h = lv_obj_get_height(screen);
    int nav_h = desktop_home_nav_height(screen_h);
    int sh = screen_h - nav_h;

    /* Each application owns a full-screen page. The launcher controls visibility. */
    lv_obj_t *pages[DESKTOP_APP_COUNT];
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        pages[i] = lv_obj_create(screen);
        lv_obj_set_pos(pages[i], 0, nav_h);
        lv_obj_set_size(pages[i], sw, sh);
        style_page(pages[i]);
    }
    lv_obj_t *clock_page = pages[DESKTOP_APP_CLOCK];
    lv_obj_t *weather_page = pages[DESKTOP_APP_WEATHER];
    lv_obj_t *forecast_page = pages[DESKTOP_APP_FORECAST];
    lv_obj_t *focus_page = pages[DESKTOP_APP_FOCUS];
    lv_obj_t *settings_page = pages[DESKTOP_APP_SETTINGS];
    weather_dashboard_init(weather_page, sw, sh);
    update_weather(NULL);
    lv_timer_create(update_weather, 1000, NULL);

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
        s_cards[i] = card;
        s_pairs[i] = make_label(card, &clock_digits_font, 0xFAFAFA);
        lv_label_set_text(s_pairs[i], "00");
        lv_obj_center(s_pairs[i]);
        lv_obj_t *unit = make_label(card, &lv_font_montserrat_24, 0xAAAAAA);
        if (i == 0) s_hour_unit = unit;
        lv_label_set_text(unit, units[i]);
        lv_obj_set_pos(unit, 20, 16);
        /* The hinge is drawn last, across the digits as in a flip display. */
        surface(card, 0, h / 2, w, 5, 0x090909, 0);
    }
    lv_obj_t *hint = make_label(clock_page, &weather_font_32, 0x777777);
    lv_label_set_text(hint, "顶部导航返回桌面");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, margin, -sh / 25);
    s_status = make_label(clock_page, &lv_font_montserrat_16, 0x777777);
    lv_label_set_text(s_status, "Wi-Fi disconnected");
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_RIGHT, -margin, -sh / 25);
    desktop_tools_init(forecast_page, focus_page, settings_page, sw, sh);
    countdown_timer_init(pages[DESKTOP_APP_TIMER], sw, sh);
    xiaozhi_app_init(pages[DESKTOP_APP_XIAOZHI], sw, sh);
    server_monitor_ui_init(pages[DESKTOP_APP_SERVER], sw, sh);
    clock_ui_apply_settings();
    lv_timer_create(update_clock, 250, NULL);
    desktop_home_init(screen, pages, sw, screen_h);
    wifi_ui_open_boot();
}

esp_err_t weather_clock_start(void)
{
    setenv("TZ", "CST-8", 1);
    tzset();
    s_events = xEventGroupCreate();
    if (!s_events) return ESP_ERR_NO_MEM;
    if (server_monitor_start() != ESP_OK) {
        ESP_LOGW(TAG, "Server monitor task unavailable");
    }
    if (xTaskCreate(wifi_status_task, "wifi_status", 4096, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Wi-Fi signal display task unavailable");
    }
    return xTaskCreate(network_task, "clock_network", 6144, NULL, 5, NULL) == pdPASS
        ? ESP_OK : ESP_ERR_NO_MEM;
}
