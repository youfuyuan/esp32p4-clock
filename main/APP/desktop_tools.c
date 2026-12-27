#include "desktop_tools.h"
#include "clock_settings.h"
#include "weather_dashboard.h"
#include "wifi_ui.h"
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
extern const lv_font_t weather_font_112;

static const uint32_t accents[] = {0x72C8FF, 0x62DDB2, 0xFFBE69};
static const char *theme_names[] = {"天空蓝", "薄荷绿", "琥珀色"};
static const uint8_t intervals[] = {5, 15, 30, 60, 120, 180};
static const lv_font_t *s_font;
static int s_w, s_h;
#define SETTINGS_ROWS 10
static lv_obj_t *s_overlay, *s_buttons[SETTINGS_ROWS], *s_values[SETTINGS_ROWS], *s_focus_arc, *s_focus_time;
static lv_obj_t *s_forecast_title, *s_alarm_popup;
static int s_alarm_day = -1;
static lv_obj_t *s_focus_mode, *s_focus_state, *s_start_label;
static lv_obj_t *s_forecast_status, *s_day_rows[WEATHER_FORECAST_DAYS];
static lv_obj_t *s_day_date[WEATHER_FORECAST_DAYS], *s_day_condition[WEATHER_FORECAST_DAYS];
static lv_obj_t *s_day_range[WEATHER_FORECAST_DAYS], *s_day_bar[WEATHER_FORECAST_DAYS];
static time_t s_forecast_stamp;
static bool s_forecast_valid;
static bool s_break, s_running, s_done;
static int64_t s_remaining_us, s_deadline_us;
static int s_sessions;

uint32_t desktop_theme_color(void)
{
    return accents[clock_settings_get().theme];
}

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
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

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *value)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, value);
    return obj;
}

static void set_text(lv_obj_t *obj, const char *value)
{
    if (strcmp(lv_label_get_text(obj), value)) lv_label_set_text(obj, value);
}

static lv_obj_t *page_header(lv_obj_t *page, const char *title, const char *subtitle)
{
    lv_obj_t *heading = text(page, s_font, 0xF1F6FF, title);
    lv_obj_set_pos(heading, s_w * 4 / 100, s_h * 2 / 100);
    lv_obj_t *sub = text(page, &lv_font_montserrat_16, 0x91A6BE, subtitle);
    lv_obj_set_pos(sub, s_w * 4 / 100, s_h * 2 / 100 + (s_h >= 700 ? 60 : 40));
    return heading;
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h,
                         const char *caption, lv_event_cb_t callback, void *data)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, 14, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x30435A), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x405971), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_pad_all(btn, 0, 0);
    lv_obj_add_event_cb(btn, callback, LV_EVENT_CLICKED, data);
    lv_obj_t *label = text(btn, s_font, 0xF1F6FF, caption);
    lv_obj_center(label);
    return btn;
}

static void settings_labels(void)
{
    clock_settings_t cfg = clock_settings_get();
    char value[32];
    set_text(s_values[0], cfg.use_24_hour ? "24 小时" : "12 小时");
    set_text(s_values[1], cfg.night_enabled ? "已开启" : "已关闭");
    snprintf(value, sizeof(value), "%02d:00", cfg.night_start);
    set_text(s_values[2], value);
    snprintf(value, sizeof(value), "%02d:00", cfg.night_end);
    set_text(s_values[3], value);
    snprintf(value, sizeof(value), "%d 分钟", cfg.refresh_minutes);
    set_text(s_values[4], value);
    set_text(s_values[5], theme_names[cfg.theme]);
    set_text(s_values[6], clock_city_get(cfg.city)->name);
    set_text(s_values[7], cfg.alarm_enabled ? "已开启" : "已关闭");
    snprintf(value, sizeof(value), "%02d:00", cfg.alarm_hour);
    set_text(s_values[8], value);
    snprintf(value, sizeof(value), "00:%02d", cfg.alarm_minute);
    set_text(s_values[9], value);
    for (int i = 0; i < SETTINGS_ROWS; i++) {
        lv_obj_t *btn = s_buttons[i];
        lv_obj_t *label = s_values[i];
        lv_obj_center(label);
        lv_obj_set_style_border_width(btn, i == 5 ? 2 : 0, 0);
        lv_obj_set_style_border_color(btn, lv_color_hex(desktop_theme_color()), 0);
    }
}

static void settings_clicked(lv_event_t *event)
{
    int item = (int)(intptr_t)lv_event_get_user_data(event);
    clock_settings_t cfg = clock_settings_get();
    switch (item) {
    case 0: cfg.use_24_hour = !cfg.use_24_hour; break;
    case 1: cfg.night_enabled = !cfg.night_enabled; break;
    case 2: cfg.night_start = (cfg.night_start + 1) % 24; break;
    case 3: cfg.night_end = (cfg.night_end + 1) % 24; break;
    case 4: {
        unsigned i = 0;
        while (i < sizeof(intervals) && intervals[i] != cfg.refresh_minutes) i++;
        cfg.refresh_minutes = intervals[(i + 1) % sizeof(intervals)];
        break;
    }
    case 5: cfg.theme = (cfg.theme + 1) % 3; break;
    case 6: cfg.city = (cfg.city + 1) % clock_city_count(); break;
    case 7: cfg.alarm_enabled = !cfg.alarm_enabled; break;
    case 8: cfg.alarm_hour = (cfg.alarm_hour + 1) % 24; break;
    case 9: cfg.alarm_minute = (cfg.alarm_minute + 5) % 60; break;
    default: return;
    }
    clock_settings_t old = clock_settings_get();
    clock_settings_save(&cfg);
    if (old.city != cfg.city) {
        shenzhen_weather_city_changed();
        s_forecast_valid = false;
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) lv_obj_add_flag(s_day_rows[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_forecast_status, LV_OBJ_FLAG_HIDDEN);
        set_text(s_forecast_status, "正在获取预报");
    } else if (old.refresh_minutes != cfg.refresh_minutes) shenzhen_weather_refresh_interval_changed();
    settings_labels();
    desktop_tools_apply_settings();
    clock_ui_apply_settings();
}

static void open_wifi_preview(lv_event_t *event)
{
    (void)event;
    wifi_ui_open();
}

static void settings_init(lv_obj_t *page)
{
    page_header(page, "设置中心", "SETTINGS  /  TAP A VALUE TO CHANGE");
    const char *names[] = {"时间格式", "自动夜间模式", "夜间开始", "夜间结束", "天气刷新",
                           "主题颜色", "天气城市", "每日闹钟", "闹钟小时", "闹钟分钟"};
    int margin = s_w * 4 / 100, top = s_h * 15 / 100;
    int width = s_w - 2 * margin, row_h = s_h * 13 / 100;
    lv_obj_t *body = lv_obj_create(page);
    lv_obj_remove_style_all(body);
    lv_obj_set_pos(body, margin, top);
    lv_obj_set_size(body, width, s_h * 81 / 100);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_AUTO);
    for (int i = 0; i < SETTINGS_ROWS; i++) {
        lv_obj_t *row = box(body, 0, i * row_h, width - 8, row_h - 5, 0x1B2638, 14);
        lv_obj_t *name = text(row, s_font, 0xD9E7F4, names[i]);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, width * 3 / 100, 0);
        int bw = width * 29 / 100, bh = (row_h - 5) * 82 / 100;
        s_buttons[i] = button(row, width - 8 - bw - width * 2 / 100, (row_h - 5 - bh) / 2,
                              bw, bh, "", settings_clicked, (void *)(intptr_t)i);
        s_values[i] = lv_obj_get_child(s_buttons[i], 0);
    }
    lv_obj_t *wifi_row = box(body, 0, SETTINGS_ROWS * row_h, width - 8, row_h - 5, 0x1B2638, 14);
    lv_obj_t *wifi_name = text(wifi_row, s_font, 0xD9E7F4, "Wi-Fi 设置");
    lv_obj_align(wifi_name, LV_ALIGN_LEFT_MID, width * 3 / 100, 0);
    int bw = width * 29 / 100, bh = (row_h - 5) * 82 / 100;
    button(wifi_row, width - 8 - bw - width * 2 / 100, (row_h - 5 - bh) / 2,
           bw, bh, "打开", open_wifi_preview, NULL);
    settings_labels();
}

static int round_temp(float value) { return (int)(value + (value < 0 ? -0.5f : 0.5f)); }

static void forecast_init(lv_obj_t *page)
{
    s_forecast_title = page_header(page, "七日预报", "DAILY  /  7-DAY FORECAST");
    int margin = s_w * 4 / 100, width = s_w - 2 * margin;
    int top = s_h * 15 / 100, row_h = (s_h * 78 / 100) / 7;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        lv_obj_t *row = box(page, margin, top + i * row_h, width, row_h - 4, 0x1B2638, 12);
        s_day_rows[i] = row;
        s_day_date[i] = text(row, &lv_font_montserrat_24, 0xD9E7F4, "--/--");
        lv_obj_align(s_day_date[i], LV_ALIGN_LEFT_MID, width * 3 / 100, 0);
        s_day_condition[i] = text(row, &weather_font_32, 0xB5CBE1, "--");
        lv_obj_align(s_day_condition[i], LV_ALIGN_LEFT_MID, width * 20 / 100, 0);
        lv_obj_t *track = box(row, width * 43 / 100, (row_h - 4) / 2 - 4,
                              width * 29 / 100, 8, 0x34465B, LV_RADIUS_CIRCLE);
        s_day_bar[i] = box(track, 0, 0, 2, 8, desktop_theme_color(), LV_RADIUS_CIRCLE);
        s_day_range[i] = text(row, &lv_font_montserrat_24, 0xF1F6FF, "--");
        lv_obj_align(s_day_range[i], LV_ALIGN_RIGHT_MID, -width * 3 / 100, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
    s_forecast_status = text(page, &weather_font_32, 0x91A6BE, "正在获取预报");
    lv_obj_center(s_forecast_status);
}

void desktop_tools_weather_update(const shenzhen_weather_t *weather)
{
    if (!s_forecast_status) return;
    char heading[32];
    snprintf(heading, sizeof(heading), "%s七日预报", clock_city_get(clock_settings_get().city)->name);
    set_text(s_forecast_title, heading);
    if (!weather->valid || weather->day_count <= 0) {
        set_text(s_forecast_status, weather->request_failed ? "预报更新失败" : "正在获取预报");
        return;
    }
    if (s_forecast_valid && s_forecast_stamp == weather->updated_at) return;
    s_forecast_valid = true;
    s_forecast_stamp = weather->updated_at;
    float low = weather->days[0].low, high = weather->days[0].high;
    for (int i = 1; i < weather->day_count; i++) {
        if (weather->days[i].low < low) low = weather->days[i].low;
        if (weather->days[i].high > high) high = weather->days[i].high;
    }
    float span = high - low;
    if (span < 1) span = 1;
    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        if (i >= weather->day_count) {
            lv_obj_add_flag(s_day_rows[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const weather_day_t *day = &weather->days[i];
        char date[8], range[32];
        snprintf(date, sizeof(date), "%.2s/%.2s", day->date + 5, day->date + 8);
        snprintf(range, sizeof(range), "%d / %d C", round_temp(day->low), round_temp(day->high));
        set_text(s_day_date[i], date);
        set_text(s_day_condition[i], weather_condition(day->weather_code));
        set_text(s_day_range[i], range);
        lv_obj_t *track = lv_obj_get_parent(s_day_bar[i]);
        int tw = lv_obj_get_width(track);
        int x = (int)((day->low - low) * (tw - 2) / span);
        int end = (int)((day->high - low) * (tw - 2) / span);
        lv_obj_set_pos(s_day_bar[i], x, 0);
        lv_obj_set_width(s_day_bar[i], end - x + 2);
        lv_obj_clear_flag(s_day_rows[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_forecast_status, LV_OBJ_FLAG_HIDDEN);
}

static int focus_seconds(void) { return s_break ? 5 * 60 : 25 * 60; }

static void focus_reset(void)
{
    s_running = false;
    s_done = false;
    s_remaining_us = (int64_t)focus_seconds() * 1000000;
}

static void focus_update(lv_timer_t *timer)
{
    (void)timer;
    if (s_running) {
        s_remaining_us = s_deadline_us - esp_timer_get_time();
        if (s_remaining_us <= 0) {
            s_remaining_us = 0;
            s_running = false;
            s_done = true;
            if (!s_break) s_sessions++;
        }
    }
    int seconds = (int)((s_remaining_us + 999999) / 1000000);
    static int last_seconds = -1, last_sessions = -1;
    static bool last_running, last_done, last_break;
    if (seconds == last_seconds && s_sessions == last_sessions && s_running == last_running
        && s_done == last_done && s_break == last_break) return;
    last_seconds = seconds; last_sessions = s_sessions;
    last_running = s_running; last_done = s_done; last_break = s_break;
    char value[32];
    snprintf(value, sizeof(value), "%02d:%02d", seconds / 60, seconds % 60);
    set_text(s_focus_time, value);
    lv_arc_set_range(s_focus_arc, 0, focus_seconds());
    lv_arc_set_value(s_focus_arc, seconds);
    lv_obj_align_to(s_focus_time, s_focus_arc, LV_ALIGN_CENTER, 0, 0);
    set_text(s_focus_mode, s_break ? "休息时间" : "专注时间");
    if (s_done) set_text(s_focus_state, s_break ? "休息完成" : "专注完成");
    else {
        snprintf(value, sizeof(value), "已完成 %d 轮专注", s_sessions);
        set_text(s_focus_state, value);
    }
    set_text(s_start_label, s_running ? "暂停" : s_done ? "下一轮" : "开始");
}

static void focus_clicked(lv_event_t *event)
{
    int action = (int)(intptr_t)lv_event_get_user_data(event);
    if (action == 0) {
        if (s_running) {
            s_remaining_us = s_deadline_us - esp_timer_get_time();
            if (s_remaining_us < 0) s_remaining_us = 0;
            s_running = false;
        } else {
            if (s_done) { s_break = !s_break; focus_reset(); }
            s_deadline_us = esp_timer_get_time() + s_remaining_us;
            s_running = true;
        }
    } else if (action == 1) {
        focus_reset();
    } else {
        s_break = !s_break;
        focus_reset();
    }
    focus_update(NULL);
}

static void focus_init(lv_obj_t *page)
{
    page_header(page, "番茄钟", "FOCUS  /  25 MIN + 5 MIN");
    int diameter = s_h * 52 / 100;
    if (diameter > s_w * 45 / 100) diameter = s_w * 45 / 100;
    int y = s_h * 18 / 100;
    s_focus_arc = lv_arc_create(page);
    lv_obj_set_size(s_focus_arc, diameter, diameter);
    lv_obj_set_pos(s_focus_arc, (s_w - diameter) / 2, y);
    lv_arc_set_bg_angles(s_focus_arc, 135, 45);
    lv_arc_set_rotation(s_focus_arc, 0);
    lv_obj_clear_flag(s_focus_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_color(s_focus_arc, lv_color_hex(0x34465B), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_focus_arc, lv_color_hex(desktop_theme_color()), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_focus_arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_focus_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_focus_arc, LV_OPA_TRANSP, LV_PART_KNOB);
    s_focus_time = text(page, s_h >= 700 ? &weather_font_112 : &lv_font_montserrat_48, 0xF1F6FF, "25:00");
    lv_obj_align_to(s_focus_time, s_focus_arc, LV_ALIGN_CENTER, 0, 0);
    s_focus_mode = text(page, s_font, 0xD9E7F4, "专注时间");
    lv_obj_align_to(s_focus_mode, s_focus_arc, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);
    s_focus_state = text(page, &weather_font_32, 0x91A6BE, "");
    lv_obj_align_to(s_focus_state, s_focus_mode, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);
    const char *captions[] = {"开始", "重置", "切换模式"};
    int bw = s_w * 22 / 100, gap = s_w * 2 / 100, bh = s_h * 10 / 100;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *btn = button(page, (s_w - 3 * bw - 2 * gap) / 2 + i * (bw + gap),
                               s_h * 84 / 100, bw, bh, captions[i], focus_clicked, (void *)(intptr_t)i);
        if (i == 0) s_start_label = lv_obj_get_child(btn, 0);
    }
    focus_reset();
    focus_update(NULL);
    lv_timer_create(focus_update, 200, NULL);
}

void desktop_tools_apply_settings(void)
{
    if (!s_overlay) return;
    clock_settings_t cfg = clock_settings_get();
    time_t now = time(NULL);
    struct tm local;
    bool dim = false;
    if (cfg.night_enabled && now > 1700000000 && localtime_r(&now, &local)
        && cfg.night_start != cfg.night_end) {
        int hour = local.tm_hour;
        dim = cfg.night_start < cfg.night_end
            ? hour >= cfg.night_start && hour < cfg.night_end
            : hour >= cfg.night_start || hour < cfg.night_end;
    }
    bool hidden = lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    if (dim && hidden) lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    else if (!dim && !hidden) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    static int last_theme = -1;
    if (last_theme != cfg.theme) {
        last_theme = cfg.theme;
        if (s_focus_arc) lv_obj_set_style_arc_color(s_focus_arc, lv_color_hex(desktop_theme_color()), LV_PART_INDICATOR);
        for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
            if (s_day_bar[i]) lv_obj_set_style_bg_color(s_day_bar[i], lv_color_hex(desktop_theme_color()), 0);
        }
    }
}

static void alarm_dismiss(lv_event_t *event)
{
    (void)event;
    if (s_alarm_popup) lv_obj_del(s_alarm_popup);
    s_alarm_popup = NULL;
}

static void alarm_check(void)
{
    clock_settings_t cfg = clock_settings_get();
    time_t now = time(NULL);
    struct tm local;
    if (!cfg.alarm_enabled || now <= 1700000000 || !localtime_r(&now, &local)) return;
    int day = (local.tm_year + 1900) * 1000 + local.tm_yday;
    if (local.tm_hour != cfg.alarm_hour || local.tm_min != cfg.alarm_minute || day == s_alarm_day) return;
    s_alarm_day = day;
    if (s_alarm_popup) lv_obj_del(s_alarm_popup);
    s_alarm_popup = box(lv_layer_top(), 0, 0, s_w * 55 / 100, s_h * 35 / 100, 0x24344A, 24);
    lv_obj_center(s_alarm_popup);
    lv_obj_add_flag(s_alarm_popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *title = text(s_alarm_popup, s_font, desktop_theme_color(), "闹钟提醒");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, s_h * 3 / 100);
    char time_text[16];
    snprintf(time_text, sizeof(time_text), "%02d:%02d", cfg.alarm_hour, cfg.alarm_minute);
    lv_obj_t *time_label = text(s_alarm_popup, &lv_font_montserrat_48, 0xF1F6FF, time_text);
    lv_obj_center(time_label);
    int bw = s_w * 20 / 100, bh = s_h * 8 / 100;
    button(s_alarm_popup, (s_w * 55 / 100 - bw) / 2, s_h * 35 / 100 - bh - s_h * 2 / 100,
           bw, bh, "关闭提醒", alarm_dismiss, NULL);
}

static void settings_tick(lv_timer_t *timer)
{
    (void)timer;
    desktop_tools_apply_settings();
    alarm_check();
}

void desktop_tools_init(lv_obj_t *forecast, lv_obj_t *focus, lv_obj_t *settings, int w, int h)
{
    s_w = w;
    s_h = h;
    s_font = h >= 700 ? &weather_font_48 : &weather_font_32;
    forecast_init(forecast);
    focus_init(focus);
    settings_init(settings);
    /* The top layer stays touch-transparent while dimming the rendered image. */
    s_overlay = box(lv_layer_top(), 0, 0, w, h, 0x000000, 0);
    lv_obj_set_style_bg_opa(s_overlay, 150, 0);
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    desktop_tools_apply_settings();
    lv_timer_create(settings_tick, 1000, NULL);
}
