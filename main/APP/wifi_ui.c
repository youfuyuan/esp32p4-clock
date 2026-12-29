#include "wifi_ui.h"
#include "desktop_home.h"
#include "wifi_connect.h"
#include "esp_lvgl_port.h"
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
#define WIFI_UI_MAX_SAVED 16
static char s_saved_names[WIFI_UI_MAX_SAVED][33];
static size_t s_saved_count;
typedef struct {
    wifi_ui_network_t network;
    bool saved;
    bool available;
} wifi_ui_row_t;
static wifi_ui_row_t s_rows[WIFI_UI_MAX_NETWORKS + WIFI_UI_MAX_SAVED];
static size_t s_row_count;

static lv_obj_t *s_root, *s_password, *s_feedback, *s_visibility, *s_submit;
static const lv_font_t *s_font;
static int s_width, s_height, s_margin, s_unit;
static wifi_ui_network_t s_current;
static bool s_visible, s_list_page;
static bool s_boot_mode, s_boot_ready;
static lv_obj_t *s_boot_label;
static lv_obj_t *s_refresh_button;
static bool s_refreshing;
static wifi_ui_refresh_cb_t s_refresh_cb;
static wifi_ui_saved_submit_cb_t s_saved_submit_cb;
static wifi_ui_forget_cb_t s_forget_cb;
static void *s_refresh_data, *s_saved_submit_data, *s_forget_data;
static char s_boot_message[128] = "请选择网络以继续";
static wifi_ui_submit_cb_t s_submit_cb;
static void *s_submit_data;
static uint32_t s_next_request, s_active_request;
static TaskHandle_t s_wifi_scan_task;

static void refresh_saved_networks(void)
{
    char ssid[33] = {0};
    char password[65] = {0};
    const char *names[1];
    size_t count = 0;

    if (wifi_credentials_load(ssid, sizeof(ssid),
                              password, sizeof(password)) == ESP_OK &&
        ssid[0] != '\0') {
        names[0] = ssid;
        count = 1;
    }

    bool list_page = s_list_page;
    s_list_page = false;
    wifi_ui_set_saved_networks(names, count);
    s_list_page = list_page;
    for (size_t i = 0; i < sizeof(password); i++) password[i] = '\0';
}

static void wifi_scan_task(void *arg)
{
    (void)arg;
    esp_err_t err = wifi_scan();
    if (lvgl_port_lock(1000)) {
        wifi_ui_set_refreshing(false);
        if (err != ESP_OK && s_boot_mode) {
            wifi_ui_set_boot_status(WIFI_UI_ERROR, "刷新失败，请重试");
        }
        lvgl_port_unlock();
    }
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
    s_submit = NULL;
    s_boot_label = NULL;
    s_refresh_button = NULL;
    s_boot_mode = false;
    s_active_request = 0;
    s_list_page = false;
    if (root) lv_obj_del(root);
}

static void back_to_list(lv_event_t *event)
{
    (void)event;
    show_list();
}

static void forget_credentials(lv_event_t *event)
{
    (void)event;
    char saved_ssid[33] = {0};
    char saved_password[65] = {0};
    esp_err_t err = wifi_credentials_load(saved_ssid, sizeof(saved_ssid),
                                          saved_password, sizeof(saved_password));
    bool matches = err == ESP_OK && strcmp(saved_ssid, s_current.name) == 0;
    if (matches) err = wifi_credentials_delete();
    else err = ESP_ERR_NOT_FOUND;

    if (s_feedback) {
        lv_label_set_text(s_feedback, err == ESP_OK ? "已删除保存的凭据" : "没有保存该网络的凭据");
        lv_obj_set_style_text_color(s_feedback,
            lv_color_hex(err == ESP_OK ? 0x62DDB2 : 0xFF8585), 0);
    }
    for (size_t i = 0; i < sizeof(saved_password); i++) saved_password[i] = '\0';
}

static void toggle_visibility(lv_event_t *event)
{
    (void)event;
    s_visible = !s_visible;
    lv_textarea_set_password_mode(s_password, !s_visible);
    lv_label_set_text(s_visibility, s_visible ? "隐藏" : "显示");
    lv_obj_center(s_visibility);
}

void wifi_ui_set_submit_callback(wifi_ui_submit_cb_t callback, void *user_data)
{
    s_submit_cb = callback;
    s_submit_data = user_data;
}

void wifi_ui_set_status(uint32_t request_id, wifi_ui_status_t status, const char *message)
{
    if (!request_id || request_id != s_active_request || !s_root || s_list_page || !s_feedback) return;
    const char *defaults[] = {"等待输入", "正在连接", "连接成功", "连接失败，请重试"};
    const uint32_t colors[] = {0x91A6BE, 0x22C7C1, 0x62DDB2, 0xFF8585};
    if ((unsigned)status > WIFI_UI_ERROR) return;
    if (status == WIFI_UI_SUCCESS && s_boot_mode) {
        s_boot_ready = true;
        close_ui(NULL);
        return;
    }
    lv_label_set_text(s_feedback, message ? message : defaults[status]);
    lv_obj_set_style_text_color(s_feedback, lv_color_hex(colors[status]), 0);
    if (status == WIFI_UI_WORKING || status == WIFI_UI_SUCCESS)
        lv_obj_add_state(s_submit, LV_STATE_DISABLED);
    else
        lv_obj_clear_state(s_submit, LV_STATE_DISABLED);
}

static void submit_password(lv_event_t *event)
{
    (void)event;
    if (s_current.secured && !lv_textarea_get_text(s_password)[0]) {
        lv_label_set_text(s_feedback, "请先输入密码");
        lv_obj_set_style_text_color(s_feedback, lv_color_hex(0xFF8585), 0);
        return;
    }
    if (!s_submit_cb) {
        lv_label_set_text(s_feedback, "尚未设置提交处理");
        lv_obj_set_style_text_color(s_feedback, lv_color_hex(0xFF8585), 0);
        return;
    }
    char name[sizeof(s_current.name)];
    char password[257];
    const char *input = lv_textarea_get_text(s_password);
    if (strlen(input) >= sizeof(password)) return;
    memcpy(name, s_current.name, sizeof(name));
    strcpy(password, input);
    lv_textarea_set_text(s_password, "");
    if (++s_next_request == 0) ++s_next_request;
    s_active_request = s_next_request;
    wifi_ui_set_status(s_active_request, WIFI_UI_WORKING, NULL);
    s_submit_cb(s_active_request, name, password, s_submit_data);
    /* Erase the temporary copy after the callback returns. */
    volatile char *wipe = password;
    for (size_t i = 0; i < sizeof(password); i++) wipe[i] = 0;
}

/* Each entry is one key. Newlines separate rows in an LVGL button matrix. */
static const char *s_keys_lower[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\n",
    "Shift", "z", "x", "c", "v", "b", "n", "m", "Del", "\n",
    "123", ",", "Space", ".", "Done", ""
};
static const char *s_keys_upper[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\n",
    "Shift", "Z", "X", "C", "V", "B", "N", "M", "Del", "\n",
    "123", ",", "Space", ".", "Done", ""
};
static const char *s_keys_symbols[] = {
    "!", "@", "#", "$", "%", "^", "&", "*", "(", ")", "\n",
    "-", "_", "=", "+", "[", "]", "{", "}", "\\", "|", "\n",
    ";", ":", "'", "\"", ",", ".", "/", "?", "`", "~", "\n",
    "<", ">", "Del", "\n", "abc", "Space", "Done", ""
};
static unsigned s_key_mode;

static void keyboard_map(lv_obj_t *keyboard, unsigned mode)
{
    s_key_mode = mode;
    const char **map = mode == 1 ? s_keys_upper : mode == 2 ? s_keys_symbols : s_keys_lower;
    lv_btnmatrix_set_map(keyboard, map);
    uint16_t id = 0;
    for (size_t i = 0; map[i][0]; i++) {
        if (!strcmp(map[i], "\n")) continue;
        lv_btnmatrix_set_btn_width(keyboard, id, 1);
        lv_btnmatrix_clear_btn_ctrl(keyboard, id, LV_BTNMATRIX_CTRL_NO_REPEAT);
        if (!strcmp(map[i], "Space")) lv_btnmatrix_set_btn_width(keyboard, id, 5);
        else if (!strcmp(map[i], "Shift") || !strcmp(map[i], "Del") ||
                 !strcmp(map[i], "Done") || !strcmp(map[i], "123") || !strcmp(map[i], "abc"))
            lv_btnmatrix_set_btn_width(keyboard, id, 2);
        if (strcmp(map[i], "Del")) lv_btnmatrix_set_btn_ctrl(keyboard, id, LV_BTNMATRIX_CTRL_NO_REPEAT);
        id++;
    }
}

static void keyboard_input(lv_event_t *event)
{
    lv_obj_t *keyboard = lv_event_get_target(event);
    lv_obj_t *textarea = lv_event_get_user_data(event);
    uint16_t id = lv_btnmatrix_get_selected_btn(keyboard);
    if (id == LV_BTNMATRIX_BTN_NONE) return;
    const char *key = lv_btnmatrix_get_btn_text(keyboard, id);
    if (!key) return;
    if (!strcmp(key, "Shift")) keyboard_map(keyboard, s_key_mode == 1 ? 0 : 1);
    else if (!strcmp(key, "123")) keyboard_map(keyboard, 2);
    else if (!strcmp(key, "abc")) keyboard_map(keyboard, 0);
    else if (!strcmp(key, "Done")) lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    else if (!strcmp(key, "Del")) lv_textarea_del_char(textarea);
    else {
        lv_textarea_add_text(textarea, !strcmp(key, "Space") ? " " : key);
        if (s_key_mode == 1 && key[0] >= 'A' && key[0] <= 'Z') keyboard_map(keyboard, 0);
    }
}

static void show_keyboard(lv_event_t *event)
{
    lv_obj_t *keyboard = lv_event_get_user_data(event);
    lv_obj_clear_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

static void show_password(void)
{
    lv_obj_clean(s_root);
    s_boot_label = s_refresh_button = NULL;
    s_list_page = false;
    s_active_request = 0;
    s_visible = false;
    int bar_h = s_height * 10 / 100;
    int top = s_height * 3 / 100;
    action(s_root, s_margin, top, s_unit * 3, bar_h, "返回", false, back_to_list, NULL);
    lv_obj_t *title = label(s_root, s_current.name, 0xF1F6FF);
    lv_obj_set_width(title, s_width - 2 * s_margin - s_unit * 3 - s_unit / 2);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(title, s_margin + s_unit * 3 + s_unit / 2, top + bar_h / 5);

    lv_obj_t *field_title = label(s_root, s_current.secured ? "密码" : "无需密码", 0x91A6BE);
    lv_obj_set_pos(field_title, s_margin, s_height * 15 / 100);
    int field_y = s_height * 22 / 100;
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
    char saved_ssid[33] = {0};
    char saved_password[65] = {0};
    if (wifi_credentials_load(saved_ssid, sizeof(saved_ssid),
                              saved_password, sizeof(saved_password)) == ESP_OK &&
        strcmp(saved_ssid, s_current.name) == 0) {
        lv_textarea_set_text(s_password, saved_password);
    }
    for (size_t i = 0; i < sizeof(saved_password); i++) saved_password[i] = '\0';
    lv_obj_t *visibility = action(s_root, s_width - s_margin - s_unit * 5 / 2,
        field_y, s_unit * 5 / 2, bar_h, "显示", false, toggle_visibility, NULL);
    s_visibility = lv_obj_get_child(visibility, 0);
    if (!s_current.secured) {
        lv_obj_add_state(s_password, LV_STATE_DISABLED);
        lv_obj_add_flag(visibility, LV_OBJ_FLAG_HIDDEN);
    }

    int keyboard_y = s_height * 50 / 100;
    int keyboard_h = s_height * 47 / 100;
    int button_y = s_height * 37 / 100;
    action(s_root, s_margin, button_y, s_unit * 3, bar_h,
           "忘记", false, forget_credentials, NULL);
    s_submit = action(s_root, s_width - s_margin - s_unit * 3, button_y,
           s_unit * 3, bar_h, "连接", true, submit_password, NULL);
    s_feedback = label(s_root, s_current.secured ? "请输入密码" : "无需密码", 0x91A6BE);
    lv_obj_set_width(s_feedback, s_width - 2 * s_margin - s_unit * 7);
    lv_obj_set_height(s_feedback, bar_h);
    lv_label_set_long_mode(s_feedback, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s_feedback, s_margin + s_unit * 3 + s_unit / 4, button_y + bar_h / 5);
    lv_obj_t *keyboard = lv_btnmatrix_create(s_root);
    lv_obj_set_pos(keyboard, s_margin, keyboard_y);
    lv_obj_set_size(keyboard, s_width - 2 * s_margin, keyboard_h);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x1B2638), 0);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x30435A), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(keyboard, lv_color_hex(0x22C7C1), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(keyboard, lv_color_hex(0x102130), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_radius(keyboard, s_unit / 8, LV_PART_ITEMS);
    lv_obj_set_style_pad_all(keyboard, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_row(keyboard, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_column(keyboard, 5, LV_PART_MAIN);
    lv_obj_set_style_text_font(keyboard, s_height >= 700 ? &lv_font_montserrat_28 : &lv_font_montserrat_20, LV_PART_ITEMS);
    lv_obj_set_style_text_color(keyboard, lv_color_hex(0xF1F6FF), LV_PART_ITEMS);
    keyboard_map(keyboard, 0);
    lv_obj_add_event_cb(keyboard, keyboard_input, LV_EVENT_VALUE_CHANGED, s_password);
    lv_obj_add_event_cb(s_password, show_keyboard, LV_EVENT_CLICKED, keyboard);
    if (!s_current.secured) lv_obj_add_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
}

static bool row_has_name(const char *name)
{
    for (size_t i = 0; i < s_row_count; i++)
        if (!strcmp(s_rows[i].network.name, name)) return true;
    return false;
}

static void make_display_rows(void)
{
    s_row_count = 0;
    for (size_t i = 0; i < s_saved_count; i++) {
        if (row_has_name(s_saved_names[i])) continue;
        wifi_ui_row_t *row = &s_rows[s_row_count++];
        memset(row, 0, sizeof(*row));
        strcpy(row->network.name, s_saved_names[i]);
        row->network.secured = true;
        row->saved = true;
        for (size_t j = 0; j < s_network_count; j++) {
            if (!strcmp(s_saved_names[i], s_networks[j].name)) {
                row->network = s_networks[j];
                row->available = true;
                break;
            }
        }
    }
    for (size_t i = 0; i < s_network_count; i++) {
        if (row_has_name(s_networks[i].name)) continue;
        wifi_ui_row_t *row = &s_rows[s_row_count++];
        row->network = s_networks[i];
        row->saved = false;
        row->available = true;
    }
}

static void submit_saved(lv_event_t *event)
{
    (void)event;
    if (!s_saved_submit_cb) return;
    if (++s_next_request == 0) ++s_next_request;
    s_active_request = s_next_request;
    wifi_ui_set_status(s_active_request, WIFI_UI_WORKING, NULL);
    char name[sizeof(s_current.name)];
    memcpy(name, s_current.name, sizeof(name));
    s_saved_submit_cb(s_active_request, name, s_saved_submit_data);
}

static void edit_saved_password(lv_event_t *event)
{
    (void)event;
    show_password();
}

static void show_saved_network(void);

static void back_to_saved(lv_event_t *event)
{
    (void)event;
    show_saved_network();
}

static void confirm_forget(lv_event_t *event)
{
    (void)event;
    if (!s_forget_cb) return;
    char name[sizeof(s_current.name)];
    memcpy(name, s_current.name, sizeof(name));
    s_forget_cb(name, s_forget_data);
    if (s_root && !s_list_page) show_list();
}

static void show_forget_confirmation(lv_event_t *event)
{
    (void)event;
    lv_obj_clean(s_root);
    s_submit = s_feedback = NULL;
    s_active_request = 0;
    int bar_h = s_height * 10 / 100;
    lv_obj_t *title = label(s_root, "忽略此网络？", 0xF1F6FF);
    lv_obj_set_pos(title, s_margin, s_height * 10 / 100);
    lv_obj_t *name = label(s_root, s_current.name, 0x91A6BE);
    lv_obj_set_width(name, s_width - 2 * s_margin);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(name, s_margin, s_height * 21 / 100);
    action(s_root, s_margin, s_height * 35 / 100, s_unit * 4, bar_h, "取消", false, back_to_saved, NULL);
    action(s_root, s_margin + s_unit * 4 + s_unit / 2, s_height * 35 / 100,
           s_unit * 4, bar_h, "确认忽略", true, confirm_forget, NULL);
}

static void show_saved_network(void)
{
    lv_obj_clean(s_root);
    s_boot_label = s_refresh_button = NULL;
    s_list_page = false;
    s_active_request = 0;
    s_password = s_visibility = NULL;
    int bar_h = s_height * 10 / 100;
    action(s_root, s_margin, s_height * 3 / 100, s_unit * 3, bar_h, "返回", false, back_to_list, NULL);
    lv_obj_t *title = label(s_root, s_current.name, 0xF1F6FF);
    lv_obj_set_width(title, s_width - 2 * s_margin - s_unit * 4);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(title, s_margin + s_unit * 3 + s_unit / 2, s_height * 5 / 100);
    lv_obj_t *note = label(s_root, "已保存的网络", 0x91A6BE);
    lv_obj_set_pos(note, s_margin, s_height * 19 / 100);
    s_submit = action(s_root, s_width - s_margin - s_unit * 3, s_height * 32 / 100,
                      s_unit * 3, bar_h, "连接", true, submit_saved, NULL);
    s_feedback = label(s_root, "使用已保存的网络", 0x91A6BE);
    lv_obj_set_width(s_feedback, s_width - 2 * s_margin - s_unit * 4);
    lv_label_set_long_mode(s_feedback, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(s_feedback, s_margin, s_height * 34 / 100);
    if (s_current.secured) {
        action(s_root, s_margin, s_height * 50 / 100, s_unit * 5, bar_h,
               "重新输入密码", false, edit_saved_password, NULL);
    }
    if (s_forget_cb) {
        action(s_root, s_margin, s_height * 64 / 100, s_unit * 5, bar_h,
               "忽略此网络", false, show_forget_confirmation, NULL);
    }
}

static void select_network(lv_event_t *event)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (index >= s_row_count) return;
    s_current = s_rows[index].network;
    if (s_rows[index].saved && s_saved_submit_cb) {
        show_saved_network();
        return;
    }
    show_password();
}

static void request_refresh(lv_event_t *event)
{
    (void)event;
    if (s_refreshing) return;
    wifi_ui_set_refreshing(true);
    wifi_ui_set_networks(NULL, 0);
    if (s_refresh_cb) {
        s_refresh_cb(s_refresh_data);
    } else {
        start_wifi_scan();
    }
}

static void refresh_list(lv_event_t *event)
{
    (void)event;
    wifi_ui_set_networks(NULL, 0);
    show_list();
    wifi_ui_set_refreshing(true);
    start_wifi_scan();
}

static void show_list(void)
{
    lv_obj_clean(s_root);
    s_boot_label = s_refresh_button = NULL;
    s_list_page = true;
    s_active_request = 0;
    s_submit = s_feedback = NULL;
    s_password = s_visibility = NULL;
    refresh_saved_networks();
    make_display_rows();
    int row_y;
    if (s_boot_mode) {
        panel(s_root, s_margin, s_height * 3 / 100, s_unit, 5, 0x22C7C1, 2);
        lv_obj_t *brand = lv_label_create(s_root);
        lv_obj_set_style_text_font(brand, &lv_font_montserrat_20, 0);
        lv_obj_set_style_text_color(brand, lv_color_hex(0x91A6BE), 0);
        lv_label_set_text(brand, "DESKTOP CLOCK");
        lv_obj_set_pos(brand, s_margin + s_unit * 2, s_height * 3 / 100);
        lv_obj_t *title = label(s_root, "连接 Wi-Fi", 0xF1F6FF);
        lv_obj_set_pos(title, s_margin, s_height * 8 / 100);
        s_boot_label = label(s_root, s_refreshing ? "正在刷新" : s_boot_message, 0x62DDB2);
        lv_obj_set_width(s_boot_label, s_width - 2 * s_margin);
        lv_label_set_long_mode(s_boot_label, LV_LABEL_LONG_DOT);
        lv_obj_set_pos(s_boot_label, s_margin, s_height * 18 / 100);
        lv_obj_t *heading = label(s_root, "已保存与可用网络", 0x91A6BE);
        lv_obj_set_pos(heading, s_margin, s_height * 27 / 100);
        s_refresh_button = action(s_root, s_width - s_margin - s_unit * 3, s_height * 25 / 100,
                                  s_unit * 3, s_height * 9 / 100, "刷新", true, request_refresh, NULL);
        if (s_refreshing) lv_obj_add_state(s_refresh_button, LV_STATE_DISABLED);
        row_y = s_height * 35 / 100;
    } else {
        int bar_h = s_unit * 2;
        action(s_root, s_margin, s_margin, s_unit * 3, bar_h, "返回", false, close_ui, NULL);
        lv_obj_t *title = label(s_root, "Wi-Fi 设置", 0xF1F6FF);
        lv_obj_set_pos(title, s_margin + s_unit * 3 + s_margin, s_margin + s_unit / 3);
        int heading_y = s_margin + bar_h + s_unit / 2;
        lv_obj_t *heading = label(s_root, "可用网络", 0x91A6BE);
        lv_obj_set_pos(heading, s_margin, heading_y + s_unit / 3);
        action(s_root, s_width - s_margin - s_unit * 3, heading_y,
               s_unit * 3, bar_h, "刷新", true, refresh_list, NULL);
        row_y = heading_y + bar_h + s_unit / 3;
    }
    int row_h = s_unit * 2;
    if (!s_row_count) {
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
    for (size_t i = 0; i < s_row_count; i++) {
        lv_obj_t *row = lv_btn_create(list);
        lv_obj_set_pos(row, 0, (int)i * (row_h + s_unit / 4));
        lv_obj_set_size(row, s_width - 2 * s_margin - 8, row_h);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1B2638), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x30435A), LV_STATE_PRESSED);
        lv_obj_set_style_radius(row, s_unit / 4, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 0, 0);
        lv_obj_add_event_cb(row, select_network, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        int dbm = s_rows[i].network.signal_dbm;
        int strength = !s_rows[i].available ? 0 : dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1;
        for (int j = 0; j < 4; j++) {
            int height = s_unit * (j + 2) / 9;
            panel(row, s_unit / 2 + j * s_unit / 5, row_h / 2 + s_unit / 3 - height,
                  s_unit / 7, height, j < strength ? 0x22C7C1 : 0x405971, 2);
        }
        lv_obj_t *name = label(row, s_rows[i].network.name, 0xF1F6FF);
        lv_obj_set_width(name, s_width - 2 * s_margin - 8 - s_unit * (s_rows[i].saved ? 7 : 5));
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, s_unit * 3 / 2, 0);
        const char *badge = s_rows[i].saved
            ? (s_rows[i].available ? "已保存" : "已保存 / 未发现")
            : (s_rows[i].network.secured ? "加密" : "开放");
        lv_obj_t *type = label(row, badge, s_rows[i].saved ? 0x62DDB2 : 0x91A6BE);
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

void wifi_ui_set_saved_networks(const char *const *names, size_t count)
{
    s_saved_count = 0;
    if (names) {
        for (size_t i = 0; i < count && s_saved_count < WIFI_UI_MAX_SAVED; i++) {
            if (!names[i] || !names[i][0] || strlen(names[i]) > 32) continue;
            strcpy(s_saved_names[s_saved_count++], names[i]);
        }
    }
    if (s_root && s_list_page) show_list();
}

void wifi_ui_set_refresh_callback(wifi_ui_refresh_cb_t callback, void *user_data)
{
    s_refresh_cb = callback;
    s_refresh_data = user_data;
}

void wifi_ui_set_saved_submit_callback(wifi_ui_saved_submit_cb_t callback, void *user_data)
{
    s_saved_submit_cb = callback;
    s_saved_submit_data = user_data;
}

void wifi_ui_set_forget_callback(wifi_ui_forget_cb_t callback, void *user_data)
{
    s_forget_cb = callback;
    s_forget_data = user_data;
}

void wifi_ui_set_refreshing(bool refreshing)
{
    s_refreshing = refreshing;
    if (s_refresh_button) {
        if (refreshing) lv_obj_add_state(s_refresh_button, LV_STATE_DISABLED);
        else lv_obj_clear_state(s_refresh_button, LV_STATE_DISABLED);
    }
    if (s_boot_label) lv_label_set_text(s_boot_label, refreshing ? "正在刷新" : s_boot_message);
}

void wifi_ui_set_boot_status(wifi_ui_status_t status, const char *message)
{
    if ((unsigned)status > WIFI_UI_ERROR) return;
    if (status == WIFI_UI_SUCCESS) {
        s_boot_ready = true;
        if (s_boot_mode && s_root) close_ui(NULL);
        return;
    }
    s_boot_ready = false;
    const char *defaults[] = {"请选择网络以继续", "正在连接", "连接成功", "连接失败，请重试"};
    const char *value = message ? message : defaults[status];
    strncpy(s_boot_message, value, sizeof(s_boot_message) - 1);
    s_boot_message[sizeof(s_boot_message) - 1] = '\0';
    if (s_boot_mode && s_boot_label) {
        lv_label_set_text(s_boot_label, s_boot_message);
        lv_obj_set_style_text_color(s_boot_label,
            lv_color_hex(status == WIFI_UI_ERROR ? 0xFF8585 : 0x62DDB2), 0);
    }
}

void wifi_ui_open_boot(void)
{
    if (s_boot_ready || s_root) return;
    lv_obj_t *screen = lv_scr_act();
    lv_obj_update_layout(screen);
    s_width = lv_obj_get_width(screen);
    s_height = lv_obj_get_height(screen);
    s_font = s_height >= 700 ? &weather_font_48 : &weather_font_32;
    s_unit = s_height >= 700 ? 64 : 44;
    s_margin = s_width * 4 / 100;
    s_boot_mode = true;
    s_root = panel(lv_layer_top(), 0, 0, s_width, s_height, 0x101827, 0);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
    show_list();
    start_wifi_scan();
}

void wifi_ui_open(void)
{
    if (s_root) return;
    lv_obj_t *screen = lv_scr_act();
    lv_obj_update_layout(screen);
    s_width = lv_obj_get_width(screen);
    int screen_height = lv_obj_get_height(screen);
    int nav_height = desktop_home_nav_height(screen_height);
    s_height = screen_height - nav_height;
    s_font = s_height >= 700 ? &weather_font_48 : &weather_font_32;
    s_unit = s_height >= 700 ? 64 : 44;
    s_margin = s_width * 4 / 100;
    s_root = panel(lv_layer_top(), 0, nav_height, s_width, s_height, 0x101827, 0);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
    show_list();
    start_wifi_scan();
}

bool wifi_ui_close_preview(void)
{
    if (!s_root || s_boot_mode) return false;
    close_ui(NULL);
    return true;
}
