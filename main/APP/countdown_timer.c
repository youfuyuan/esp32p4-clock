#include "countdown_timer.h"
#include "esp_timer.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
extern const lv_font_t weather_font_112;

enum { MAX_SECONDS = 99 * 60 + 59 };
static struct {
    lv_obj_t *arc, *value, *status, *start_label;
    lv_obj_t *adjust[8];
    lv_obj_t *notice;
    lv_timer_t *notice_timer;
    int duration, last_seconds, last_state;
    int64_t remaining_us, deadline_us;
    bool running, paused, done;
} s;

static void dismiss_notice(lv_event_t *event)
{
    (void)event;
    if (s.notice_timer) {
        lv_timer_del(s.notice_timer);
        s.notice_timer = NULL;
    }
    if (s.notice) {
        lv_obj_del(s.notice);
        s.notice = NULL;
    }
}

static void notice_timeout(lv_timer_t *timer)
{
    (void)timer;
    s.notice_timer = NULL;
    dismiss_notice(NULL);
}

static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius)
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

static void set_text(lv_obj_t *obj, const char *text)
{
    if (strcmp(lv_label_get_text(obj), text)) lv_label_set_text(obj, text);
}

static void show_notice(void)
{
    dismiss_notice(NULL);
    lv_obj_t *screen = lv_scr_act();
    int w = lv_obj_get_width(screen), h = lv_obj_get_height(screen);
    int nw = w * 38 / 100, nh = LV_MAX(52, h * 10 / 100);
    s.notice = panel(lv_layer_top(), w - nw - w * 3 / 100, h * 11 / 100,
                     nw, nh, 0x30455D, 18);
    lv_obj_t *message = label(s.notice, "计时完成", &weather_font_32, 0xFFC080);
    lv_obj_align(message, LV_ALIGN_LEFT_MID, nw * 6 / 100, 0);
    lv_obj_t *button = lv_btn_create(s.notice);
    lv_obj_set_size(button, nw * 26 / 100, nh * 75 / 100);
    lv_obj_align(button, LV_ALIGN_RIGHT_MID, -nw * 4 / 100, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x405971), 0);
    lv_obj_add_event_cb(button, dismiss_notice, LV_EVENT_CLICKED, NULL);
    lv_obj_t *caption = label(button, "关闭", &weather_font_32, 0xF3F8FF);
    lv_obj_center(caption);
    s.notice_timer = lv_timer_create(notice_timeout, 6000, NULL);
    lv_timer_set_repeat_count(s.notice_timer, 1);
}

static void refresh(void)
{
    if (s.running) {
        s.remaining_us = s.deadline_us - esp_timer_get_time();
        if (s.remaining_us <= 0) {
            s.remaining_us = 0;
            s.running = false;
            s.paused = false;
            s.done = true;
            show_notice();
        }
    }
    int seconds = (int)((s.remaining_us + 999999) / 1000000);
    int state = s.running ? 1 : s.done ? 2 : s.paused ? 3 : 0;
    if (seconds == s.last_seconds && state == s.last_state) return;
    s.last_seconds = seconds;
    s.last_state = state;
    char text[16];
    snprintf(text, sizeof(text), "%02d:%02d", seconds / 60, seconds % 60);
    set_text(s.value, text);
    lv_obj_align_to(s.value, s.arc, LV_ALIGN_CENTER, 0, 0);
    lv_arc_set_range(s.arc, 0, s.duration);
    lv_arc_set_value(s.arc, seconds);
    set_text(s.status, state == 1 ? "倒计时中" : state == 2 ? "计时完成" :
                       state == 3 ? "已暂停" : "准备开始");
    set_text(s.start_label, state == 1 ? "暂停" : state == 3 ? "继续" : "开始");
    for (int i = 0; i < 8; i++) {
        if (state == 1) lv_obj_add_state(s.adjust[i], LV_STATE_DISABLED);
        else lv_obj_clear_state(s.adjust[i], LV_STATE_DISABLED);
    }
}

static void tick(lv_timer_t *timer) { (void)timer; refresh(); }

static void set_duration(int seconds)
{
    if (seconds < 1) seconds = 1;
    if (seconds > MAX_SECONDS) seconds = MAX_SECONDS;
    s.duration = seconds;
    s.remaining_us = (int64_t)seconds * 1000000;
    s.running = s.paused = s.done = false;
    s.last_seconds = -1;
    refresh();
}

static void clicked(lv_event_t *event)
{
    int action = (int)(intptr_t)lv_event_get_user_data(event);
    static const int presets[] = {60, 180, 300, 600};
    static const int steps[] = {-60, 60, -10, 10};
    if (action < 4) {
        if (!s.running) set_duration(presets[action]);
    } else if (action < 8) {
        if (!s.running) set_duration(s.duration + steps[action - 4]);
    } else if (action == 8) {
        if (s.running) {
            s.remaining_us = s.deadline_us - esp_timer_get_time();
            if (s.remaining_us <= 0) { s.remaining_us = 0; s.done = true; }
            s.running = false;
            s.paused = !s.done;
        } else {
            if (s.done || s.remaining_us <= 0) set_duration(s.duration);
            s.deadline_us = esp_timer_get_time() + s.remaining_us;
            s.paused = false;
            s.running = true;
        }
        refresh();
    } else {
        set_duration(s.duration);
    }
}

static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h,
                        const char *text, int action, bool primary)
{
    lv_obj_t *btn = lv_btn_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, 16, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(primary ? 0xEFA65F : 0x30455D), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(primary ? 0xFFC080 : 0x405971), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x26364A), LV_STATE_DISABLED);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, clicked, LV_EVENT_CLICKED, (void *)(intptr_t)action);
    lv_obj_t *caption = label(btn, text, &weather_font_32, primary ? 0x172536 : 0xE5EEF8);
    lv_obj_center(caption);
    return caption;
}

void countdown_timer_init(lv_obj_t *page, int width, int height)
{
    lv_obj_t *heading = label(page, "计时器", &weather_font_48, 0xF1F6FF);
    lv_obj_set_pos(heading, width * 4 / 100, height * 2 / 100);
    lv_obj_t *sub = label(page, "COUNTDOWN TIMER", &lv_font_montserrat_16, 0x91A6BE);
    lv_obj_align_to(sub, heading, LV_ALIGN_OUT_RIGHT_MID, 18, 0);
    int panel_h = height * 80 / 100, panel_w = width * 46 / 100;
    lv_obj_t *left = panel(page, width * 3 / 100, height * 15 / 100,
                           panel_w, panel_h, 0x20334B, 26);
    lv_obj_t *right = panel(page, width * 51 / 100, height * 15 / 100,
                            panel_w, panel_h, 0x1B2A3E, 26);
    int diameter = LV_MIN(panel_w * 82 / 100, panel_h * 78 / 100);
    s.arc = lv_arc_create(left);
    lv_obj_set_size(s.arc, diameter, diameter);
    lv_obj_set_pos(s.arc, (panel_w - diameter) / 2, panel_h * 6 / 100);
    lv_arc_set_bg_angles(s.arc, 135, 45);
    lv_obj_clear_flag(s.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_color(s.arc, lv_color_hex(0x354B63), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s.arc, lv_color_hex(0xEFA65F), LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s.arc, LV_MAX(6, diameter / 35), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s.arc, LV_MAX(6, diameter / 35), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s.arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s.arc, LV_OPA_TRANSP, LV_PART_KNOB);
    s.value = label(left, "01:00", height >= 700 ? &weather_font_112 : &lv_font_montserrat_48, 0xF3F8FF);
    lv_obj_align_to(s.value, s.arc, LV_ALIGN_CENTER, 0, 0);
    s.status = label(left, "准备开始", &weather_font_32, 0xACBED4);
    lv_obj_align(s.status, LV_ALIGN_BOTTOM_MID, 0, -panel_h * 5 / 100);
    lv_obj_t *presets = label(right, "快捷时长", &weather_font_32, 0xACBED4);
    lv_obj_set_pos(presets, panel_w * 5 / 100, panel_h * 5 / 100);
    int gap = panel_w * 2 / 100, bw = (panel_w * 90 / 100 - 3 * gap) / 4;
    int bh = panel_h * 14 / 100, x = panel_w * 5 / 100;
    const char *preset_names[] = {"1分", "3分", "5分", "10分"};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *caption = button(right, x + i * (bw + gap), panel_h * 19 / 100,
                                  bw, bh, preset_names[i], i, false);
        s.adjust[i] = lv_obj_get_parent(caption);
    }
    lv_obj_t *adjust = label(right, "调整时长", &weather_font_32, 0xACBED4);
    lv_obj_set_pos(adjust, x, panel_h * 39 / 100);
    const char *step_names[] = {"-1分", "+1分", "-10秒", "+10秒"};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *caption = button(right, x + i * (bw + gap), panel_h * 52 / 100,
                                  bw, bh, step_names[i], i + 4, false);
        s.adjust[i + 4] = lv_obj_get_parent(caption);
    }
    s.start_label = button(right, x, panel_h * 75 / 100, panel_w * 43 / 100,
                           bh, "开始", 8, true);
    button(right, panel_w * 52 / 100, panel_h * 75 / 100, panel_w * 43 / 100,
           bh, "重置", 9, false);
    s.last_seconds = s.last_state = -1;
    set_duration(60);
    lv_timer_create(tick, 100, NULL);
}
