#include "desktop_home.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
extern const lv_font_t weather_font_112;

static const char *const names[DESKTOP_APP_COUNT] = {"时钟", "天气", "七日预报", "番茄钟", "设置中心"};
static const uint32_t colors[DESKTOP_APP_COUNT] = {0x63C7FF, 0xFFC16B, 0x72D9C4, 0xFF8885, 0xB4A4FF};
static struct {
    lv_obj_t *pages[DESKTOP_APP_COUNT], *home, *recent, *nav, *edge;
    lv_obj_t *time, *date, *recent_empty, *recent_cards[DESKTOP_APP_COUNT];
    lv_timer_t *hide_timer;
    int current, recent_origin, order[DESKTOP_APP_COUNT], count;
    int width, height, press_y;
    bool tracking;
} s;

enum { HOME = -1, RECENT = -2 };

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

static void hide_navigation(lv_timer_t *timer)
{
    (void)timer;
    if (s.current < 0) return;
    lv_obj_add_flag(s.nav, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s.edge, LV_OBJ_FLAG_HIDDEN);
    lv_timer_pause(s.hide_timer);
}

static void show_navigation(void)
{
    lv_obj_add_flag(s.edge, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s.nav, LV_OBJ_FLAG_HIDDEN);
    lv_timer_reset(s.hide_timer);
    lv_timer_resume(s.hide_timer);
}

static void show_page(int page)
{
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        if (i == page) lv_obj_clear_flag(s.pages[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s.pages[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (page == HOME) lv_obj_clear_flag(s.home, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s.home, LV_OBJ_FLAG_HIDDEN);
    if (page == RECENT) lv_obj_clear_flag(s.recent, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s.recent, LV_OBJ_FLAG_HIDDEN);
    s.current = page;
    s.tracking = false;
    lv_timer_pause(s.hide_timer);
    lv_obj_add_flag(s.edge, LV_OBJ_FLAG_HIDDEN);
    if (page < 0) lv_obj_clear_flag(s.nav, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s.nav, LV_OBJ_FLAG_HIDDEN);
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
    lv_obj_align_to(title, icon, LV_ALIGN_OUT_BOTTOM_MID, 0, h * 5 / 100);
    return card;
}

static void nav_clicked(lv_event_t *event)
{
    int action = (int)(intptr_t)lv_event_get_user_data(event);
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

static void edge_event(lv_event_t *event)
{
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev) return;
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        s.press_y = point.y;
        s.tracking = true;
    } else if (code == LV_EVENT_PRESSING && s.tracking) {
        if (s.press_y - point.y >= LV_MAX(24, s.height * 6 / 100)) {
            s.tracking = false;
            show_navigation();
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s.tracking = false;
    }
}

static void update_home_time(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    struct tm local;
    char clock[8] = "--:--", date[48] = "等待时间同步";
    static const char *days[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
    if (now > 1700000000 && localtime_r(&now, &local)) {
        strftime(clock, sizeof(clock), "%H:%M", &local);
        snprintf(date, sizeof(date), "%04d-%02d-%02d  %s", local.tm_year + 1900,
                 local.tm_mon + 1, local.tm_mday, days[local.tm_wday]);
    }
    if (strcmp(lv_label_get_text(s.time), clock)) lv_label_set_text(s.time, clock);
    if (strcmp(lv_label_get_text(s.date), date)) lv_label_set_text(s.date, date);
}

void desktop_home_init(lv_obj_t *screen, lv_obj_t *const pages[DESKTOP_APP_COUNT], int width, int height)
{
    s.width = width;
    s.height = height;
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) s.pages[i] = pages[i];
    int nav_h = LV_MAX(48, height * 8 / 100);
    s.home = plain(screen, 0, 0, width, height, 0x101B2D, 0);
    lv_obj_set_style_bg_grad_color(s.home, lv_color_hex(0x172C42), 0);
    lv_obj_set_style_bg_grad_dir(s.home, LV_GRAD_DIR_VER, 0);
    lv_obj_t *heading = label(s.home, "桌面", &weather_font_48, 0xF0F5FC);
    lv_obj_set_pos(heading, width * 5 / 100, height * 3 / 100);
    lv_obj_t *brand = label(s.home, "DESKTOP", &lv_font_montserrat_16, 0x91A6BE);
    lv_obj_align_to(brand, heading, LV_ALIGN_OUT_RIGHT_MID, 16, 0);
    lv_obj_t *widget = plain(s.home, width * 5 / 100, height * 14 / 100,
                             width * 90 / 100, height * 30 / 100, 0x20334B, 26);
    s.time = label(widget, "--:--", height >= 700 ? &weather_font_112 : &lv_font_montserrat_48, 0xF3F8FF);
    lv_obj_align(s.time, LV_ALIGN_LEFT_MID, width * 3 / 100, 0);
    s.date = label(widget, "等待时间同步", &weather_font_32, 0xACBED4);
    lv_obj_align(s.date, LV_ALIGN_RIGHT_MID, -width * 3 / 100, 0);
    lv_obj_t *apps = label(s.home, "应用", &weather_font_32, 0xAFC2D8);
    lv_obj_set_pos(apps, width * 5 / 100, height * 49 / 100);
    int card_w = width * 18 / 100, card_h = height * 31 / 100;
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        app_card(s.home, i, width * 5 / 100 + i * card_w, height * 56 / 100, card_w, card_h);
    }

    s.recent = plain(screen, 0, 0, width, height, 0x101B2D, 0);
    lv_obj_t *recent_title = label(s.recent, "最近使用", &weather_font_48, 0xF0F5FC);
    lv_obj_set_pos(recent_title, width * 5 / 100, height * 4 / 100);
    s.recent_empty = label(s.recent, "暂无最近使用", &weather_font_32, 0x91A6BE);
    lv_obj_center(s.recent_empty);
    for (int i = 0; i < DESKTOP_APP_COUNT; i++) {
        s.recent_cards[i] = app_card(s.recent, i, 0, height * 30 / 100,
                                    width / DESKTOP_APP_COUNT, card_h);
        lv_obj_add_flag(s.recent_cards[i], LV_OBJ_FLAG_HIDDEN);
    }
    s.nav = plain(screen, 0, height - nav_h, width, nav_h, 0x19283B, 0);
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
    int edge_h = LV_MAX(18, LV_MIN(42, height * 4 / 100));
    s.edge = lv_obj_create(screen);
    lv_obj_remove_style_all(s.edge);
    lv_obj_set_pos(s.edge, 0, height - edge_h);
    lv_obj_set_size(s.edge, width, edge_h);
    lv_obj_clear_flag(s.edge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s.edge, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    int handle_w = LV_MAX(48, width * 6 / 100);
    plain(s.edge, (width - handle_w) / 2, edge_h - 7, handle_w, 4, 0x718297, 4);
    lv_obj_add_event_cb(s.edge, edge_event, LV_EVENT_ALL, NULL);
    s.hide_timer = lv_timer_create(hide_navigation, 4000, NULL);
    lv_timer_pause(s.hide_timer);
    lv_timer_create(update_home_time, 1000, NULL);
    update_home_time(NULL);
    show_page(HOME);
}
