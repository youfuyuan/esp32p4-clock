#include "weather_clock.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_sntp.h"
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
typedef struct {
    lv_obj_t *card;
    lv_obj_t *segments[7];
} flip_card_t;
static flip_card_t s_cards[6];
static lv_obj_t *s_status;
static lv_obj_t *s_date;
static int s_last_digits[6] = {-1, -1, -1, -1, -1, -1};

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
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
    vTaskDelete(NULL);
}

/* Segment order: top, upper right, lower right, bottom, lower left,
 * upper left, middle. */
static const unsigned char digit_masks[10] = {
    0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f
};

static void show_digit(int index, int digit)
{
    if (s_last_digits[index] == digit) return;
    s_last_digits[index] = digit;
    unsigned mask = digit < 0 ? 0 : digit_masks[digit];
    for (int i = 0; i < 7; i++) {
        lv_obj_t *seg = s_cards[index].segments[i];
        if (mask & (1U << i)) lv_obj_clear_flag(seg, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(seg, LV_OBJ_FLAG_HIDDEN);
    }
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

static void make_card(lv_obj_t *screen, int index, int x, int y, int w, int h)
{
    lv_obj_t *card = surface(screen, x, y, w, h, 0x22252A, w / 12);
    s_cards[index].card = card;
    /* A slightly lighter upper half and a fine seam suggest a split flap. */
    surface(card, 0, 0, w, h / 2, 0x292C32, w / 12);
    /* Draw at native pixel size so large digits do not require a
     * transformed text layer in LVGL. */
    int dw = w * 52 / 100;
    int dh = h * 64 / 100;
    int t = dw / 6;
    if (t < 2) t = 2;
    int dx = (w - dw) / 2;
    int dy = (h - dh) / 2;
    int mid = dh / 2;
    int side = mid - 2 * t;
    if (side < 1) side = 1;
    int rects[7][4] = {
        {dx+t, dy, dw-2*t, t},
        {dx+dw-t, dy+t, t, side},
        {dx+dw-t, dy+mid+t/2, t, side},
        {dx+t, dy+dh-t, dw-2*t, t},
        {dx, dy+mid+t/2, t, side},
        {dx, dy+t, t, side},
        {dx+t, dy+mid-t/2, dw-2*t, t}
    };
    for (int i = 0; i < 7; i++) {
        s_cards[index].segments[i] = surface(card, rects[i][0], rects[i][1],
            rects[i][2], rects[i][3], 0xF1EFE9, t / 2);
        lv_obj_add_flag(s_cards[index].segments[i], LV_OBJ_FLAG_HIDDEN);
    }
    surface(card, 0, h / 2, w, h > 200 ? 3 : 2, 0x101216, 0);
}

static void update_clock(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    struct tm local;
    bool valid = now > 1700000000 && localtime_r(&now, &local) != NULL;
    int digits[6] = {-1, -1, -1, -1, -1, -1};
    char date[64] = "Waiting for network time";
    if (valid) {
        digits[0] = local.tm_hour / 10;
        digits[1] = local.tm_hour % 10;
        digits[2] = local.tm_min / 10;
        digits[3] = local.tm_min % 10;
        digits[4] = local.tm_sec / 10;
        digits[5] = local.tm_sec % 10;
        strftime(date, sizeof(date), "%A   %Y-%m-%d", &local);
    }
    for (int i = 0; i < 6; i++) show_digit(i, digits[i]);
    if (strcmp(lv_label_get_text(s_date), date) != 0) lv_label_set_text(s_date, date);
    bool connected = s_events && (xEventGroupGetBits(s_events) & CONNECTED_BIT);
    const char *status = connected ? (valid ? "Wi-Fi connected   /   Time synced" :
                                               "Wi-Fi connected   /   Syncing time") :
                                      "Wi-Fi disconnected";
    if (strcmp(lv_label_get_text(s_status), status) != 0) {
        lv_label_set_text(s_status, status);
        lv_obj_set_style_text_color(s_status, lv_color_hex(connected ? 0xA4A7AC : 0x777B83), 0);
    }
}

static lv_obj_t *make_label(lv_obj_t *screen, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(screen);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

void weather_clock_ui_init(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101216), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_update_layout(screen);
    int sw = lv_obj_get_width(screen);
    int sh = lv_obj_get_height(screen);
    int w = sw * 12 / 100;
    int h = w * 14 / 10;
    if (h > sh * 55 / 100) {
        h = sh * 55 / 100;
        w = h * 10 / 14;
    }
    int gap = w / 10;
    int group_gap = w / 3;
    int total = 6 * w + 3 * gap + 2 * group_gap;
    int x = (sw - total) / 2;
    int y = (sh - h) / 2 - sh / 18;
    for (int i = 0; i < 6; i++) {
        make_card(screen, i, x, y, w, h);
        x += w;
        if (i == 1 || i == 3) x += group_gap;
        else if (i < 5) x += gap;
    }
    s_date = make_label(screen, &lv_font_montserrat_24, 0xB0B1B5);
    lv_obj_align(s_date, LV_ALIGN_CENTER, 0, y + h + sh / 12 - sh / 2);
    s_status = make_label(screen, &lv_font_montserrat_16, 0x777B83);
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_MID, 0, -sh / 20);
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
