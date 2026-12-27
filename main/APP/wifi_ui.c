#include "wifi_ui.h"
#include "wifi_connect.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;

/* This module only renders the data supplied by the application. */
#define WIFI_UI_MAX_NETWORKS 32
static wifi_ui_network_t s_networks[WIFI_UI_MAX_NETWORKS];
static size_t s_network_count;

static lv_obj_t *s_root, *s_password, *s_feedback, *s_visibility;
static const lv_font_t *s_font;
static int s_width, s_height, s_margin, s_unit;
static wifi_ui_network_t s_current;
static bool s_visible, s_list_page;
static TaskHandle_t s_wifi_scan_task;

static void wifi_scan_task(void *arg)
{
    (void)arg;
    wifi_scan();
    s_wifi_scan_task = NULL;
    vTaskDelete(NULL);
}

static void start_wifi_scan(void)
{
    if (s_wifi_scan_task) return;

    BaseType_t result = xTaskCreate(
        wifi_scan_task,
        "wifi_scan",
        6144,
        NULL,
        4,
        &s_wifi_scan_task);
    if (result != pdPASS) s_wifi_scan_task = NULL;
}

static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h,
                       uint32_t color, int radius)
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

static lv_obj_t *label(lv_obj_t *parent, const char *value, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, s_font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_label_set_text(obj, value);
    return obj;
}

static lv_obj_t *action(lv_obj_t *parent, int x, int y, int w, int h,
                        const char *value, bool primary, lv_event_cb_t cb, void *data)
{
    lv_obj_t *obj = lv_btn_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, s_unit / 4, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(primary ? 0x22C7C1 : 0x30435A), 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(0x405971), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_t *caption = label(obj, value, primary ? 0x102130 : 0xF1F6FF);
    lv_obj_center(caption);
    if (cb) lv_obj_add_event_cb(obj, cb, LV_EVENT_CLICKED, data);
    return obj;
}

static void show_list(void);

static void close_ui(lv_event_t *event)
{
    (void)event;
    lv_obj_t *root = s_root;
    s_root = NULL;
    s_password = s_feedback = s_visibility = NULL;
    s_list_page = false;
    if (root) lv_obj_del(root);
}

static void back_to_list(lv_event_t *event)
{
    (void)event;
    show_list();
}

static void toggle_visibility(lv_event_t *event)
{
    (void)event;
    s_visible = !s_visible;
    lv_textarea_set_password_mode(s_password, !s_visible);
    lv_label_set_text(s_visibility, s_visible ? "隐藏" : "显示");
    lv_obj_center(s_visibility);
}

static void preview_connect(lv_event_t *event)
{
    (void)event;
    if (s_current.secured && !lv_textarea_get_text(s_password)[0]) {
        lv_label_set_text(s_feedback, "请先输入密码");
    } else {
        lv_label_set_text(s_feedback, "界面演示，尚未连接");
        lv_textarea_set_text(s_password, "");
    }
}

static void keyboard_ready(lv_event_t *event)
{
    lv_obj_t *keyboard = lv_event_get_target(event);
    lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void show_keyboard(lv_event_t *event)
{
    lv_obj_t *keyboard = lv_event_get_user_data(event);
    lv_obj_clear_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void show_password(void)
{
    lv_obj_clean(s_root);
    s_list_page = false;
    s_visible = false;
    int bar_h = s_unit * 2;
    action(s_root, s_margin, s_margin, s_unit * 3, bar_h, "返回", false, back_to_list, NULL);
    lv_obj_t *title = label(s_root, s_current.name, 0xF1F6FF);
    lv_obj_set_pos(title, s_margin + s_unit * 3 + s_margin, s_margin + s_unit / 3);

    int field_y = s_margin + bar_h + s_unit / 2;
    lv_obj_t *field_title = label(s_root, "密码", 0x91A6BE);
    lv_obj_set_pos(field_title, s_margin, field_y);
    field_y += s_unit;
    s_password = lv_textarea_create(s_root);
    lv_obj_set_pos(s_password, s_margin, field_y);
    lv_obj_set_size(s_password, s_width - 2 * s_margin - s_unit * 3, bar_h);
    lv_textarea_set_one_line(s_password, true);
    lv_textarea_set_password_mode(s_password, true);
    lv_textarea_set_max_length(s_password, 64);
    lv_textarea_set_placeholder_text(s_password, "");
    lv_obj_set_style_text_font(s_password, s_font, 0);
    lv_obj_set_style_bg_color(s_password, lv_color_hex(0x1B2638), 0);
    lv_obj_set_style_text_color(s_password, lv_color_hex(0xF1F6FF), 0);
    lv_obj_t *visibility = action(s_root, s_width - s_margin - s_unit * 5 / 2,
        field_y, s_unit * 5 / 2, bar_h, "显示", false, toggle_visibility, NULL);
    s_visibility = lv_obj_get_child(visibility, 0);

    int keyboard_h = s_height * 43 / 100;
    int keyboard_y = s_height - keyboard_h - s_margin;
    int button_y = field_y + bar_h + s_unit / 3;
    action(s_root, s_width - s_margin - s_unit * 3, button_y,
           s_unit * 3, bar_h, "连接", true, preview_connect, NULL);
    s_feedback = label(s_root, "界面演示", 0x62DDB2);
    lv_obj_set_width(s_feedback, s_width - 2 * s_margin - s_unit * 4);
    lv_obj_set_pos(s_feedback, s_margin, button_y + s_unit / 3);
    lv_obj_t *keyboard = lv_keyboard_create(s_root);
    lv_obj_set_pos(keyboard, s_margin, keyboard_y);
    lv_obj_set_size(keyboard, s_width - 2 * s_margin, keyboard_h);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x1B2638), 0);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x30435A), LV_PART_ITEMS);
    lv_obj_set_style_text_font(keyboard, s_height >= 700 ? &lv_font_montserrat_28 : &lv_font_montserrat_20, LV_PART_ITEMS);
    lv_obj_set_style_text_color(keyboard, lv_color_hex(0xF1F6FF), LV_PART_ITEMS);
    lv_keyboard_set_textarea(keyboard, s_password);
    lv_obj_add_event_cb(s_password, show_keyboard, LV_EVENT_CLICKED, keyboard);
    lv_obj_add_event_cb(keyboard, keyboard_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, keyboard_ready, LV_EVENT_CANCEL, NULL);
}

static void select_network(lv_event_t *event)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (index >= s_network_count) return;
    s_current = s_networks[index];
    show_password();
}

static void refresh_list(lv_event_t *event)
{
    (void)event;
    wifi_ui_set_networks(NULL, 0);
    show_list();
    start_wifi_scan();
}

static void show_list(void)
{
    lv_obj_clean(s_root);
    s_list_page = true;
    s_password = s_visibility = NULL;
    int bar_h = s_unit * 2;
    action(s_root, s_margin, s_margin, s_unit * 3, bar_h, "返回", false, close_ui, NULL);
    lv_obj_t *title = label(s_root, "Wi-Fi 设置", 0xF1F6FF);
    lv_obj_set_pos(title, s_margin + s_unit * 3 + s_margin, s_margin + s_unit / 3);
    int heading_y = s_margin + bar_h + s_unit / 2;
    lv_obj_t *heading = label(s_root, "可用网络", 0x91A6BE);
    lv_obj_set_pos(heading, s_margin, heading_y + s_unit / 3);
    action(s_root, s_width - s_margin - s_unit * 3, heading_y,
           s_unit * 3, bar_h, "刷新", true, refresh_list, NULL);
    int row_y = heading_y + bar_h + s_unit / 3;
    int row_h = s_unit * 2;
    if (!s_network_count) {
        s_feedback = label(s_root, "暂无网络", 0x91A6BE);
        lv_obj_set_pos(s_feedback, s_margin, row_y + s_unit / 2);
        return;
    }
    lv_obj_t *list = lv_obj_create(s_root);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, s_margin, row_y);
    lv_obj_set_size(list, s_width - 2 * s_margin, s_height - row_y - s_margin);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    for (size_t i = 0; i < s_network_count; i++) {
        lv_obj_t *row = lv_btn_create(list);
        lv_obj_set_pos(row, 0, (int)i * (row_h + s_unit / 4));
        lv_obj_set_size(row, s_width - 2 * s_margin - 8, row_h);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1B2638), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x30435A), LV_STATE_PRESSED);
        lv_obj_set_style_radius(row, s_unit / 4, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_add_event_cb(row, select_network, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        int dbm = s_networks[i].signal_dbm;
        int strength = dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1;
        for (int j = 0; j < 4; j++) {
            int height = s_unit * (j + 2) / 9;
            panel(row, s_unit / 2 + j * s_unit / 5, row_h / 2 + s_unit / 3 - height,
                  s_unit / 7, height, j < strength ? 0x22C7C1 : 0x405971, 2);
        }
        lv_obj_t *name = label(row, s_networks[i].name, 0xF1F6FF);
        lv_obj_set_width(name, s_width - 2 * s_margin - 8 - s_unit * 5);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, s_unit * 3 / 2, 0);
        lv_obj_t *type = label(row, s_networks[i].secured ? "加密" : "开放", 0x91A6BE);
        lv_obj_align(type, LV_ALIGN_RIGHT_MID, -s_unit / 2, 0);
    }
}

void wifi_ui_set_networks(const wifi_ui_network_t *networks, size_t count)
{
    s_network_count = networks ? (count < WIFI_UI_MAX_NETWORKS ? count : WIFI_UI_MAX_NETWORKS) : 0;
    for (size_t i = 0; i < s_network_count; i++) {
        s_networks[i] = networks[i];
        s_networks[i].name[sizeof(s_networks[i].name) - 1] = '\0';
        if (!s_networks[i].name[0]) strcpy(s_networks[i].name, "未命名网络");
    }
    if (s_root && s_list_page) show_list();
}

void wifi_ui_open(void)
{
    if (s_root) return;
    lv_obj_t *screen = lv_scr_act();
    lv_obj_update_layout(screen);
    s_width = lv_obj_get_width(screen);
    s_height = lv_obj_get_height(screen);
    s_font = s_height >= 700 ? &weather_font_48 : &weather_font_32;
    s_unit = s_height >= 700 ? 64 : 44;
    s_margin = s_width * 4 / 100;
    s_root = panel(lv_layer_top(), 0, 0, s_width, s_height, 0x101827, 0);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
    show_list();
    start_wifi_scan();
}
