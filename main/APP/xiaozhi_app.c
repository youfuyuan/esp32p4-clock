#include "xiaozhi_app.h"
#include "xiaozhi_voice.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
extern const lv_font_t xiaozhi_subtitle_font;

static lv_obj_t *s_status, *s_action, *s_face, *s_bars[7], *s_code_label;
static lv_obj_t *s_button;
static lv_obj_t *s_subtitle_panel, *s_user_text, *s_assistant_text, *s_subtitle_placeholder;
static xiaozhi_subtitles_t s_subtitle_snapshot;
static uint32_t s_subtitle_revision = UINT32_MAX;
static char s_user_line[sizeof(s_subtitle_snapshot.user) + 16];
static char s_assistant_line[sizeof(s_subtitle_snapshot.assistant) + 16];
static char s_last_code[32];
static xiaozhi_state_t s_last = (xiaozhi_state_t)-1;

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

static lv_obj_t *caption(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, text);
    return label;
}

static void action_clicked(lv_event_t *event)
{
    (void)event;
    xiaozhi_state_t state = xiaozhi_voice_state();
    if (state == XIAOZHI_NETWORK_ERROR || state == XIAOZHI_MEMORY_ERROR || state == XIAOZHI_AUDIO_ERROR)
        xiaozhi_voice_open();
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    xiaozhi_state_t state = xiaozhi_voice_state();
    xiaozhi_voice_subtitles(&s_subtitle_snapshot);
    if (s_subtitle_revision != s_subtitle_snapshot.revision) {
        s_subtitle_revision = s_subtitle_snapshot.revision;
        snprintf(s_user_line, sizeof(s_user_line), "%s%s", s_subtitle_snapshot.user[0] ? "你：" : "", s_subtitle_snapshot.user);
        snprintf(s_assistant_line, sizeof(s_assistant_line), "%s%s", s_subtitle_snapshot.assistant[0] ? "小智：" : "", s_subtitle_snapshot.assistant);
        lv_label_set_text(s_user_text, s_user_line);
        lv_label_set_text(s_assistant_text, s_assistant_line);
        if (s_subtitle_snapshot.user[0]) lv_obj_clear_flag(s_user_text, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_user_text, LV_OBJ_FLAG_HIDDEN);
        if (s_subtitle_snapshot.assistant[0]) lv_obj_clear_flag(s_assistant_text, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_assistant_text, LV_OBJ_FLAG_HIDDEN);
        if (s_subtitle_snapshot.user[0] || s_subtitle_snapshot.assistant[0])
            lv_obj_add_flag(s_subtitle_placeholder, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s_subtitle_placeholder, LV_OBJ_FLAG_HIDDEN);
        lv_obj_update_layout(s_user_text);
        lv_obj_set_y(s_assistant_text, s_subtitle_snapshot.user[0] ? lv_obj_get_height(s_user_text) + 16 : 8);
        lv_obj_update_layout(s_subtitle_panel);
        lv_obj_scroll_to_y(s_subtitle_panel, lv_obj_get_scroll_y(s_subtitle_panel) + lv_obj_get_scroll_bottom(s_subtitle_panel), LV_ANIM_OFF);
    }
    if (state != s_last) {
        s_last = state;
        const char *status = "正在聆听，请说话";
        const char *action = "重试";
        uint32_t color = 0x62DDB2;
        switch (state) {
        case XIAOZHI_NEEDS_CONFIG:
            status = "请在编译配置中设置音频";
            action = "等待配置";
            color = 0x91A6BE;
            break;
        case XIAOZHI_CONNECTING:
            status = "正在连接小智云服务";
            action = "连接中";
            color = 0xFFC16B;
            break;
        case XIAOZHI_ACTIVATING:
            status = "请在 xiaozhi.me 输入设备码";
            action = "等待确认";
            color = 0xFFC16B;
            break;
        case XIAOZHI_LISTENING:
            status = "正在聆听，请说话";
            break;
        case XIAOZHI_WAITING:
            status = "正在等待回复";
            color = 0xFFC16B;
            break;
        case XIAOZHI_SPEAKING:
            status = "小智正在说话";
            color = 0x63C7FF;
            break;
        case XIAOZHI_NETWORK_ERROR:
            status = "连接失败，请检查网络和设备";
            action = "重试";
            color = 0xFF8885;
            break;
        case XIAOZHI_AUDIO_ERROR:
            status = "音频初始化或读写失败";
            action = "重试";
            color = 0xFF8885;
            break;
        case XIAOZHI_MEMORY_ERROR:
            status = "RAM 分配失败";
            action = "重试";
            color = 0xFF8885;
            break;
        default: break;
        }
        lv_label_set_text(s_status, status);
        lv_label_set_text(s_action, action);
        bool retry = state == XIAOZHI_NETWORK_ERROR || state == XIAOZHI_AUDIO_ERROR || state == XIAOZHI_MEMORY_ERROR;
        if (retry) lv_obj_clear_flag(s_button, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_button, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_border_color(s_face, lv_color_hex(color), 0);
        lv_obj_set_style_bg_color(lv_obj_get_parent(s_action), lv_color_hex(color), 0);
        for (int i = 0; i < 7; i++) lv_obj_set_style_bg_color(s_bars[i], lv_color_hex(color), 0);
    }
    char code[32];
    xiaozhi_voice_activation_code(code, sizeof(code));
    bool show_code = state == XIAOZHI_ACTIVATING && code[0];
    if (strcmp(code, s_last_code) != 0) {
        strcpy(s_last_code, code);
        lv_label_set_text(s_code_label, code);
    }
    if (show_code) lv_obj_clear_flag(s_code_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_code_label, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 7; i++) {
        if (show_code) lv_obj_add_flag(s_bars[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(s_bars[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (state == XIAOZHI_LISTENING || state == XIAOZHI_SPEAKING) {
        static unsigned phase;
        phase++;
        static const unsigned heights[] = {22, 38, 56, 72, 56, 38, 22, 30};
        for (int i = 0; i < 7; i++) {
            int h = heights[(phase + i) % (sizeof(heights) / sizeof(heights[0]))];
            lv_obj_set_height(s_bars[i], h);
            lv_obj_align(s_bars[i], LV_ALIGN_CENTER, (i - 3) * (lv_obj_get_width(s_face) / 9), 0);
        }
    } else {
        for (int i = 0; i < 7; i++) {
            lv_obj_set_height(s_bars[i], 18);
            lv_obj_align(s_bars[i], LV_ALIGN_CENTER, (i - 3) * (lv_obj_get_width(s_face) / 9), 0);
        }
    }
}

void xiaozhi_app_init(lv_obj_t *page, int width, int height)
{
    lv_obj_t *title = caption(page, "小智", &weather_font_48, 0xF0F5FC);
    lv_obj_set_pos(title, width * 5 / 100, height * 3 / 100);
    lv_obj_t *brand = caption(page, "XIAOZHI  /  VOICE", &lv_font_montserrat_16, 0x91A6BE);
    lv_obj_align_to(brand, title, LV_ALIGN_OUT_RIGHT_MID, 16, 0);
    int size = LV_MIN(width * 19 / 100, height * 21 / 100);
    s_face = panel(page, (width - size) / 2, height * 10 / 100, size, size, 0x20334B, size / 4);
    lv_obj_set_style_border_width(s_face, 3, 0);
    for (int i = 0; i < 7; i++) {
        s_bars[i] = panel(s_face, 0, 0, 10, 18, 0x62DDB2, 5);
        lv_obj_align(s_bars[i], LV_ALIGN_CENTER, (i - 3) * (size / 9), 0);
    }
    s_code_label = caption(s_face, "", &lv_font_montserrat_24, 0xF0F5FC);
    lv_obj_center(s_code_label);
    lv_obj_add_flag(s_code_label, LV_OBJ_FLAG_HIDDEN);
    s_status = caption(page, "", &weather_font_32, 0xD9E7F4);
    lv_obj_set_width(s_status, width * 90 / 100);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_status, LV_ALIGN_TOP_MID, 0, height * 32 / 100);
    s_subtitle_panel = panel(page, width * 4 / 100, height * 44 / 100,
                             width * 92 / 100, height * 53 / 100, 0x20334B, 16);
    lv_obj_add_flag(s_subtitle_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_subtitle_panel, LV_DIR_VER);
    lv_obj_set_style_pad_all(s_subtitle_panel, 8, 0);
    s_subtitle_placeholder = caption(s_subtitle_panel, "等待字幕", &xiaozhi_subtitle_font, 0x91A6BE);
    lv_obj_center(s_subtitle_placeholder);
    s_user_text = caption(s_subtitle_panel, "", &xiaozhi_subtitle_font, 0x91A6BE);
    s_assistant_text = caption(s_subtitle_panel, "", &xiaozhi_subtitle_font, 0xD9E7F4);
    lv_obj_set_width(s_user_text, LV_PCT(100));
    lv_obj_set_width(s_assistant_text, LV_PCT(100));
    lv_label_set_long_mode(s_user_text, LV_LABEL_LONG_WRAP);
    lv_label_set_long_mode(s_assistant_text, LV_LABEL_LONG_WRAP);
    lv_obj_set_pos(s_user_text, 0, 0);
    lv_obj_set_pos(s_assistant_text, 0, 8);
    s_button = lv_btn_create(page);
    lv_obj_set_size(s_button, LV_MAX(100, width * 15 / 100), LV_MAX(36, height * 10 / 100));
    lv_obj_align(s_button, LV_ALIGN_TOP_RIGHT, -(width * 4 / 100), height * 32 / 100);
    lv_obj_set_style_radius(s_button, 12, 0);
    lv_obj_set_style_shadow_width(s_button, 0, 0);
    lv_obj_add_event_cb(s_button, action_clicked, LV_EVENT_CLICKED, NULL);
    s_action = caption(s_button, "", &weather_font_32, 0x101B2D);
    lv_obj_center(s_action);
    refresh(NULL);
    lv_timer_create(refresh, 200, NULL);
}

void xiaozhi_app_close(void)
{
    xiaozhi_voice_close();
}
