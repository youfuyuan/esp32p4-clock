#include "desktop_home.h"
#include "clock_settings.h"
#include "weather_dashboard.h"
#include "wifi_ui.h"
#include "xiaozhi_app.h"
#include "xiaozhi_voice.h"
#include "server_monitor.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
extern const lv_font_t weather_font_112;

static const char *const names[DESKTOP_APP_COUNT] = {"时钟", "天气", "七日预报", "番茄钟", "计时器", "设置中心", "小智", "Server"};
static const uint32_t colors[DESKTOP_APP_COUNT] = {0x63C7FF, 0xFFC16B, 0x72D9C4, 0xFF8885, 0xF1A963, 0xB4A4FF, 0x62DDB2, 0x69BFFF};
static struct {
    lv_obj_t *pages[DESKTOP_APP_COUNT], *home, *recent, *nav;
    lv_obj_t *time, *date, *wifi, *weather_city, *temperature, *condition, *sky_icon;
    lv_obj_t *recent_empty, *recent_cards[DESKTOP_APP_COUNT];
    int current, recent_origin, order[DESKTOP_APP_COUNT], count;
    int width, height, sky_code, wifi_connected;
} s;

enum { HOME = -1, RECENT = -2 };

int desktop_home_nav_height(int screen_height) { return LV_MAX(48, screen_height * 8 / 100); }

static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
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

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, text);
    return obj;
}

typedef struct { lv_draw_ctx_t *ctx; lv_area_t a; int size; uint32_t color; } icon_draw_t;

static int ix(const icon_draw_t *d, int n) { return d->a.x1 + d->size * n / 100; }
static int iy(const icon_draw_t *d, int n) { return d->a.y1 + d->size * n / 100; }

static void shape(const icon_draw_t *d, int x1, int y1, int x2, int y2, int radius)
{
    lv_area_t a = {ix(d, x1), iy(d, y1), ix(d, x2), iy(d, y2)};
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_color_hex(d->color);
    r.bg_opa = LV_OPA_COVER;
    r.radius = radius == 100 ? LV_RADIUS_CIRCLE : d->size * radius / 100;
    lv_draw_rect(d->ctx, &r, &a);
}

static void line(const icon_draw_t *d, int x1, int y1, int x2, int y2, int width)
{
    lv_point_t a = {ix(d, x1), iy(d, y1)}, b = {ix(d, x2), iy(d, y2)};
    lv_draw_line_dsc_t r;
    lv_draw_line_dsc_init(&r);
    r.color = lv_color_hex(d->color);
    r.width = LV_MAX(2, d->size * width / 100);
    r.round_start = r.round_end = 1;
    lv_draw_line(d->ctx, &r, &a, &b);
}

static void ring(const icon_draw_t *d, int x, int y, int radius, int width)
{
    lv_draw_arc_dsc_t r;
    lv_draw_arc_dsc_init(&r);
    r.color = lv_color_hex(d->color);
    r.width = LV_MAX(2, d->size * width / 100);
    lv_point_t center = {ix(d, x), iy(d, y)};
    lv_draw_arc(d->ctx, &r, &center, d->size * radius / 100, 0, 360);
}

static void draw_icon(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    int app = (int)(intptr_t)lv_event_get_user_data(event);
    icon_draw_t d = {.ctx = lv_event_get_draw_ctx(event), .color = colors[app]};
    lv_obj_get_coords(obj, &d.a);
    d.size = lv_area_get_width(&d.a);
    if (app == DESKTOP_APP_CLOCK) {
        ring(&d, 50, 50, 29, 4);
        line(&d, 50, 50, 50, 32, 4);
        line(&d, 50, 50, 65, 57, 4);
    } else if (app == DESKTOP_APP_WEATHER) {
        shape(&d, 48, 19, 72, 43, 100);
        line(&d, 60, 13, 60, 16, 3);
        line(&d, 75, 24, 80, 20, 3);
        line(&d, 76, 34, 82, 34, 3);
        shape(&d, 23, 48, 76, 67, 100);
        shape(&d, 32, 38, 57, 62, 100);
        shape(&d, 48, 43, 68, 62, 100);
    } else if (app == DESKTOP_APP_FORECAST) {
        for (int i = 0; i < 3; i++) {
            int y = 29 + i * 16;
            shape(&d, 25, y, 31, y + 6, 100);
            line(&d, 40, y + 3, 74 - i * 4, y + 3, 4);
        }
    } else if (app == DESKTOP_APP_FOCUS) {
        ring(&d, 50, 54, 24, 4);
        line(&d, 44, 21, 56, 21, 4);
        line(&d, 50, 25, 50, 29, 4);
        line(&d, 50, 54, 60, 42, 4);
    } else if (app == DESKTOP_APP_TIMER) {
        line(&d, 32, 22, 68, 22, 4);
        line(&d, 32, 78, 68, 78, 4);
        line(&d, 36, 25, 62, 51, 4);
        line(&d, 64, 25, 38, 51, 4);
        line(&d, 38, 51, 64, 75, 4);
        line(&d, 62, 51, 36, 75, 4);
    } else if (app == DESKTOP_APP_SERVER) {
        for (int i = 0; i < 3; i++) {
            int y = 25 + i * 18;
            shape(&d, 23, y, 77, y + 13, 4);
            d.color = 0x223249;
            shape(&d, 29, y + 4, 35, y + 10, 100);
            line(&d, 45, y + 7, 68, y + 7, 3);
            d.color = colors[app];
        }
    } else if (app == DESKTOP_APP_XIAOZHI) {
        shape(&d, 23, 28, 77, 70, 18);
        d.color = 0x223249;
        shape(&d, 29, 34, 71, 64, 13);
        d.color = colors[app];
        shape(&d, 36, 42, 43, 51, 100);
        shape(&d, 57, 42, 64, 51, 100);
        line(&d, 44, 56, 56, 56, 3);
        line(&d, 50, 28, 50, 20, 3);
        shape(&d, 46, 14, 54, 22, 100);
    } else {
        ring(&d, 50, 50, 19, 5);
        line(&d, 50, 20, 50, 27, 5);
        line(&d, 50, 73, 50, 80, 5);
        line(&d, 20, 50, 27, 50, 5);
        line(&d, 73, 50, 80, 50, 5);
        line(&d, 29, 29, 34, 34, 5);
        line(&d, 66, 66, 71, 71, 5);
        line(&d, 29, 71, 34, 66, 5);
        line(&d, 66, 34, 71, 29, 5);
    }
}

static void show_page(int page)
{
    server_monitor_set_active(page == DESKTOP_APP_SERVER);
    if (s.current == DESKTOP_APP_XIAOZHI && page != DESKTOP_APP_XIAOZHI) xiaozhi_app_close();
    if (page == DESKTOP_APP_XIAOZHI && s.current != DESKTOP_APP_XIAOZHI) xiaozhi_voice_open();
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        if (i == page) lv_obj_clear_flag(s.pages[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s.pages[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (page == HOME) lv_obj_clear_flag(s.home, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s.home, LV_OBJ_FLAG_HIDDEN);
    if (page == RECENT) lv_obj_clear_flag(s.recent, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s.recent, LV_OBJ_FLAG_HIDDEN);
    s.current = page;
}

static void open_app(int app)
{
    int pos = 0;
    while (pos < s.count && s.order[pos] != app) pos++;
    if (pos == s.count && s.count < DESKTOP_APP_COUNT) s.count++;
    for (int i = pos; i > 0; i--) s.order[i] = s.order[i - 1];
    s.order[0] = app;
    show_page(app);
}

static void app_clicked(lv_event_t *event)
{
    open_app((int)(intptr_t)lv_event_get_user_data(event));
}

static lv_obj_t *app_card(lv_obj_t *parent, int app, int x, int y, int w, int h)
{
    lv_obj_t *card = lv_btn_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_radius(card, 20, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x25364B), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(card, app_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)app);
    int size = LV_MIN(w * 65 / 100, h * 62 / 100);
    lv_obj_t *icon = plain(card, (w - size) / 2, h * 5 / 100, size, size, 0x223249, size / 4);
    lv_obj_set_style_border_width(icon, 2, 0);
    lv_obj_set_style_border_color(icon, lv_color_hex(colors[app]), 0);
    lv_obj_add_event_cb(icon, draw_icon, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)app);
    lv_obj_t *title = label(card, names[app], &weather_font_32, 0xF0F5FC);
    lv_obj_set_width(title, w - 4);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align_to(title, icon, LV_ALIGN_OUT_BOTTOM_MID, 0, h * 5 / 100);
    return card;
}

static void nav_clicked(lv_event_t *event)
{
    int action = (int)(intptr_t)lv_event_get_user_data(event);
    bool closed_wifi = wifi_ui_close_preview();
    if (action == 0 && closed_wifi) return;
    if (action == 0) {
        show_page(s.current == RECENT ? s.recent_origin : HOME);
    } else if (action == 1) {
        show_page(HOME);
    } else if (s.current != RECENT) {
        s.recent_origin = s.current;
        if (s.count == 0) lv_obj_clear_flag(s.recent_empty, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s.recent_empty, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
            if (i < s.count) {
                /* Cards are created in app order and arranged by recent use. */
                lv_obj_t *card = s.recent_cards[s.order[i]];
                lv_obj_set_x(card, i * s.width / DESKTOP_APP_COUNT);
                lv_obj_clear_flag(card, LV_OBJ_FLAG_HIDDEN);
            }
        }
        for (int app = 0; app < DESKTOP_APP_COUNT; app++) {
            bool used = false;
            for (int i = 0; i < s.count; i++) if (s.order[i] == app) used = true;
            if (!used) lv_obj_add_flag(s.recent_cards[app], LV_OBJ_FLAG_HIDDEN);
        }
        show_page(RECENT);
    }
}

static void draw_home_weather(lv_event_t *event)
{
    icon_draw_t d = {.ctx = lv_event_get_draw_ctx(event), .color = 0xFFC16B};
    lv_obj_get_coords(lv_event_get_target(event), &d.a);
    d.size = lv_area_get_width(&d.a);
    int code = s.sky_code;
    if (code < 0) {
        ring(&d, 50, 50, 26, 4);
        line(&d, 42, 42, 57, 42, 4);
        line(&d, 50, 42, 50, 53, 4);
    } else if (code == 0 || code == 1) {
        shape(&d, 32, 32, 68, 68, 100);
        for (int i = 0; i < 4; i++) {
            if (i == 0) { line(&d, 50, 17, 50, 24, 4); line(&d, 50, 76, 50, 83, 4); }
            if (i == 1) { line(&d, 17, 50, 24, 50, 4); line(&d, 76, 50, 83, 50, 4); }
            if (i == 2) { line(&d, 27, 27, 32, 32, 4); line(&d, 68, 68, 73, 73, 4); }
            if (i == 3) { line(&d, 27, 73, 32, 68, 4); line(&d, 68, 32, 73, 27, 4); }
        }
    } else {
        d.color = 0xA9C9E4;
        shape(&d, 17, 42, 82, 63, 100);
        shape(&d, 28, 29, 59, 57, 100);
        shape(&d, 48, 34, 74, 59, 100);
        if ((code >= 71 && code <= 77) || code == 85 || code == 86) {
            for (int i = 0; i < 3; i++) shape(&d, 29 + i * 15, 72, 35 + i * 15, 78, 100);
        } else if (code >= 51 && code < 95) {
            for (int i = 0; i < 3; i++) line(&d, 32 + i * 15, 70, 27 + i * 15, 80, 4);
        } else if (code >= 95) {
            d.color = 0xFFC16B;
            line(&d, 52, 62, 44, 74, 4);
            line(&d, 44, 74, 56, 74, 4);
            line(&d, 56, 74, 46, 86, 4);
        } else if (code == 45 || code == 48) {
            line(&d, 23, 72, 76, 72, 4);
            line(&d, 30, 81, 70, 81, 4);
        }
    }
}

static void set_label(lv_obj_t *obj, const char *value)
{
    if (strcmp(lv_label_get_text(obj), value)) lv_label_set_text(obj, value);
}

void desktop_home_update(const shenzhen_weather_t *weather, bool connected, int rssi)
{
    if (!s.wifi) return;
    char value[64];
    if (connected && rssi < 0) snprintf(value, sizeof(value), "WiFi 已连接  %d dBm", rssi);
    else snprintf(value, sizeof(value), "WiFi %s", connected ? "已连接" : "未连接");
    set_label(s.wifi, value);
    if (s.wifi_connected != (int)connected) {
        s.wifi_connected = connected;
        lv_obj_set_style_text_color(s.wifi, lv_color_hex(connected ? 0x72D9C4 : 0xFFAB83), 0);
    }
    snprintf(value, sizeof(value), "%s天气", clock_city_get(clock_settings_get().city)->name);
    set_label(s.weather_city, value);
    int code = weather->valid ? weather->weather_code : -1;
    if (code != s.sky_code) {
        s.sky_code = code;
        lv_obj_invalidate(s.sky_icon);
    }
    if (weather->valid) {
        int temp = (int)(weather->temperature + (weather->temperature < 0 ? -0.5f : 0.5f));
        snprintf(value, sizeof(value), "%d°C", temp);
        set_label(s.temperature, value);
        set_label(s.condition, weather_condition(code));
    } else {
        set_label(s.temperature, "--°C");
        set_label(s.condition, weather->request_failed ? "更新失败" : "正在获取");
    }
}

static void update_home_time(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    struct tm local;
    char clock[12] = "--:--:--", date[48] = "等待时间同步";
    static const char *days[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
    if (now > 1700000000 && localtime_r(&now, &local)) {
        bool use_24 = clock_settings_get().use_24_hour;
        strftime(clock, sizeof(clock), use_24 ? "%H:%M:%S" : "%I:%M:%S", &local);
        snprintf(date, sizeof(date), "%04d-%02d-%02d  %s%s", local.tm_year + 1900,
                 local.tm_mon + 1, local.tm_mday, days[local.tm_wday],
                 use_24 ? "" : local.tm_hour < 12 ? " AM" : " PM");
    }
    if (strcmp(lv_label_get_text(s.time), clock)) lv_label_set_text(s.time, clock);
    if (strcmp(lv_label_get_text(s.date), date)) lv_label_set_text(s.date, date);
}

void desktop_home_init(lv_obj_t *screen, lv_obj_t *const pages[DESKTOP_APP_COUNT], int width, int height)
{
    int nav_h = desktop_home_nav_height(height);
    height -= nav_h;
    s.width = width;
    s.height = height;
    s.sky_code = -2;
    s.wifi_connected = -1;
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) s.pages[i] = pages[i];
    s.home = plain(screen, 0, nav_h, width, height, 0x101B2D, 0);
    lv_obj_set_style_bg_grad_color(s.home, lv_color_hex(0x172C42), 0);
    lv_obj_set_style_bg_grad_dir(s.home, LV_GRAD_DIR_VER, 0);
    lv_obj_t *heading = label(s.home, "桌面", &weather_font_48, 0xF0F5FC);
    lv_obj_set_pos(heading, width * 5 / 100, height * 3 / 100);
    lv_obj_t *brand = label(s.home, "DESKTOP", &lv_font_montserrat_16, 0x91A6BE);
    lv_obj_align_to(brand, heading, LV_ALIGN_OUT_RIGHT_MID, 16, 0);
    lv_obj_t *clock = plain(s.home, width * 5 / 100, height * 15 / 100,
                            width * 44 / 100, height * 34 / 100, 0x20334B, 26);
    lv_obj_add_flag(clock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(clock, app_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)DESKTOP_APP_CLOCK);
    s.time = label(clock, "--:--:--", height >= 700 ? &weather_font_112 : &lv_font_montserrat_48, 0xF3F8FF);
    int widget_h = height * 34 / 100;
    lv_obj_set_pos(s.time, width * 2 / 100, widget_h * 5 / 100);
    s.date = label(clock, "等待时间同步", &weather_font_32, 0xACBED4);
    lv_obj_set_pos(s.date, width * 2 / 100, widget_h * 48 / 100);
    s.wifi = label(clock, "WiFi 未连接", &weather_font_32, 0xFFAB83);
    lv_obj_set_pos(s.wifi, width * 2 / 100, widget_h * 72 / 100);
    lv_obj_t *weather = plain(s.home, width * 51 / 100, height * 15 / 100,
                              width * 44 / 100, height * 34 / 100, 0x20334B, 26);
    lv_obj_add_flag(weather, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(weather, app_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)DESKTOP_APP_WEATHER);
    int icon_size = LV_MIN(width * 13 / 100, height * 26 / 100);
    s.sky_icon = plain(weather, width * 2 / 100, (height * 34 / 100 - icon_size) / 2,
                       icon_size, icon_size, 0x263B53, icon_size / 4);
    lv_obj_add_event_cb(s.sky_icon, draw_home_weather, LV_EVENT_DRAW_MAIN_END, NULL);
    s.weather_city = label(weather, "天气", &weather_font_32, 0xACBED4);
    lv_obj_set_pos(s.weather_city, width * 16 / 100, height * 18 / 100);
    s.temperature = label(weather, "--°C", height >= 700 ? &weather_font_48 : &weather_font_32, 0xF3F8FF);
    lv_obj_set_pos(s.temperature, width * 16 / 100, height * 23 / 100);
    s.condition = label(weather, "正在获取", &weather_font_32, 0xACBED4);
    lv_obj_set_pos(s.condition, width * 16 / 100, height * 30 / 100);
    lv_obj_t *apps = label(s.home, "应用", &weather_font_32, 0xAFC2D8);
    lv_obj_set_pos(apps, width * 5 / 100, height * 52 / 100);
    int card_w = width * 90 / 100 / DESKTOP_APP_COUNT, card_h = height * 31 / 100;
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        app_card(s.home, i, width * 5 / 100 + i * card_w, height * 60 / 100, card_w, card_h);
    }

    s.recent = plain(screen, 0, nav_h, width, height, 0x101B2D, 0);
    lv_obj_t *recent_title = label(s.recent, "最近使用", &weather_font_48, 0xF0F5FC);
    lv_obj_set_pos(recent_title, width * 5 / 100, height * 4 / 100);
    s.recent_empty = label(s.recent, "暂无最近使用", &weather_font_32, 0x91A6BE);
    lv_obj_center(s.recent_empty);
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        s.recent_cards[i] = app_card(s.recent, i, 0, height * 30 / 100,
                                    width / DESKTOP_APP_COUNT, card_h);
        lv_obj_add_flag(s.recent_cards[i], LV_OBJ_FLAG_HIDDEN);
    }
    s.nav = plain(screen, 0, 0, width, nav_h, 0x19283B, 0);
    lv_obj_set_style_border_width(s.nav, 1, 0);
    lv_obj_set_style_border_color(s.nav, lv_color_hex(0x344960), 0);
    const char *symbols[] = {LV_SYMBOL_LEFT, LV_SYMBOL_HOME, LV_SYMBOL_LIST};
    const char *nav_names[] = {"返回", "主页", "最近"};
    int button_w = width * 15 / 100;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *btn = lv_btn_create(s.nav);
        lv_obj_remove_style_all(btn);
        lv_obj_set_pos(btn, (width - 3 * button_w) / 2 + i * button_w, 0);
        lv_obj_set_size(btn, button_w, nav_h);
        lv_obj_set_style_radius(btn, 14, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x30455D), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_event_cb(btn, nav_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *symbol = label(btn, symbols[i], &lv_font_montserrat_24, 0xA9C7E6);
        lv_obj_align(symbol, LV_ALIGN_LEFT_MID, button_w / 5, 0);
        lv_obj_t *caption = label(btn, nav_names[i], &weather_font_32, 0xE1ECF7);
        lv_obj_align(caption, LV_ALIGN_RIGHT_MID, -button_w / 5, 0);
    }
    lv_timer_create(update_home_time, 1000, NULL);
    update_home_time(NULL);
    show_page(HOME);
}
