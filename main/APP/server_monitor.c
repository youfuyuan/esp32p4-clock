#include "server_monitor.h"
#include "sdkconfig.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROCESS_COUNT 8
#define CONTAINER_COUNT 10
#define RESPONSE_LIMIT 24576
#define PANEL 0x20334B
#define MUTED 0xA6BBD2
#define WHITE 0xF0F5FC
#define BLUE 0x69BFFF
#define GREEN 0x72D9C4

typedef struct {
    char name[49];
    int pid;
    double cpu, rss;
} process_t;

typedef struct {
    char name[49], state[25];
} container_t;

typedef struct {
    char host[49];
    double cpu, memory_percent, memory_used, memory_total;
    double disk_percent, disk_used, disk_total, load[3], rx, tx;
    process_t cpu_processes[PROCESS_COUNT], memory_processes[PROCESS_COUNT];
    int cpu_count, memory_count, running, total, container_count;
    bool docker_available;
    container_t containers[CONTAINER_COUNT];
} metrics_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static struct {
    metrics_t metrics;
    unsigned revision;
    bool active, valid, failed;
} s_data;

static struct {
    lv_obj_t *status, *title, *values[5], *details[5], *bars[3];
    lv_obj_t *cpu_rows[PROCESS_COUNT], *memory_rows[PROCESS_COUNT];
    lv_obj_t *cpu_values[PROCESS_COUNT], *memory_values[PROCESS_COUNT];
    lv_obj_t *docker_summary, *container_rows[CONTAINER_COUNT];
    unsigned revision;
} s_ui;

static void copy_text(char *dst, size_t size, const char *src)
{
    if (!src || !size) return;
    size_t n = strlen(src);
    if (n >= size) {
        n = size - 1;
        while (n && (((unsigned char)src[n] & 0xC0) == 0x80)) n--;
    }
    memcpy(dst, src, n);
    dst[n] = 0;
}

static const cJSON *field(const cJSON *obj, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(obj, key);
}

static bool number(const cJSON *obj, const char *key, double *out)
{
    const cJSON *v = field(obj, key);
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) ||
        v->valuedouble < 0 || v->valuedouble > 1e20) return false;
    *out = v->valuedouble;
    return true;
}

static int parse_processes(const cJSON *array, process_t *out)
{
    int count = 0;
    for (int i = 0; i < PROCESS_COUNT; i++) {
        const cJSON *item = cJSON_GetArrayItem(array, i);
        const cJSON *name = field(item, "name");
        double pid;
        if (!cJSON_IsString(name) || !number(item, "pid", &pid) || pid > 2147483647 ||
            !number(item, "cpu", &out[count].cpu) || !number(item, "rss", &out[count].rss)) continue;
        copy_text(out[count].name, sizeof(out[count].name), name->valuestring);
        out[count].pid = (int)pid;
        count++;
    }
    return count;
}

static bool parse_metrics(const char *body, metrics_t *m)
{
    cJSON *root = cJSON_Parse(body);
    if (!root) return false;
    const cJSON *host = field(root, "host"), *mem = field(root, "memory");
    const cJSON *disk = field(root, "disk"), *net = field(root, "network");
    const cJSON *load = field(root, "load"), *docker = field(root, "docker");
    double version;
    bool ok = number(root, "version", &version) && version == 1 && cJSON_IsString(host)
        && number(root, "cpu", &m->cpu) && m->cpu <= 100
        && number(mem, "percent", &m->memory_percent) && m->memory_percent <= 100
        && number(mem, "used", &m->memory_used) && number(mem, "total", &m->memory_total)
        && number(disk, "percent", &m->disk_percent) && m->disk_percent <= 100
        && number(disk, "used", &m->disk_used) && number(disk, "total", &m->disk_total)
        && number(net, "rx", &m->rx) && number(net, "tx", &m->tx);
    for (int i = 0; ok && i < 3; i++) {
        const cJSON *v = cJSON_GetArrayItem(load, i);
        ok = cJSON_IsNumber(v) && isfinite(v->valuedouble) && v->valuedouble >= 0;
        if (ok) m->load[i] = v->valuedouble;
    }
    if (ok) {
        copy_text(m->host, sizeof(m->host), host->valuestring);
        m->cpu_count = parse_processes(field(root, "process_cpu"), m->cpu_processes);
        m->memory_count = parse_processes(field(root, "process_memory"), m->memory_processes);
        m->docker_available = cJSON_IsTrue(field(docker, "available"));
        double running = 0, total = 0;
        if (number(docker, "running", &running) && running < 2147483647) m->running = (int)running;
        if (number(docker, "total", &total) && total < 2147483647) m->total = (int)total;
        const cJSON *items = field(docker, "items");
        for (int i = 0; i < CONTAINER_COUNT; i++) {
            const cJSON *item = cJSON_GetArrayItem(items, i);
            const cJSON *name = field(item, "name"), *state = field(item, "state");
            if (!cJSON_IsString(name) || !cJSON_IsString(state)) continue;
            container_t *c = &m->containers[m->container_count++];
            copy_text(c->name, sizeof(c->name), name->valuestring);
            copy_text(c->state, sizeof(c->state), state->valuestring);
        }
    }
    cJSON_Delete(root);
    return ok;
}

typedef struct { char *body; size_t length; bool overflow; } response_t;

static esp_err_t receive_data(esp_http_client_event_t *event)
{
    response_t *r = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_DATA && event->data_len > 0) {
        size_t n = (size_t)event->data_len;
        if (n > RESPONSE_LIMIT - r->length) {
            r->overflow = true;
            return ESP_FAIL;
        }
        memcpy(r->body + r->length, event->data, n);
        r->length += n;
        r->body[r->length] = 0;
    }
    return ESP_OK;
}

static bool fetch_metrics(metrics_t *m)
{
    response_t r = {.body = calloc(RESPONSE_LIMIT + 1, 1)};
    if (!r.body) return false;
    esp_http_client_config_t config = {
        .url = CONFIG_DESKTOP_SERVER_URL, .timeout_ms = 5000,
        .event_handler = receive_data, .user_data = &r,
        .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 1024,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    bool ok = false;
    if (client) {
        esp_err_t err = esp_http_client_perform(client);
        if (err == ESP_OK && esp_http_client_get_status_code(client) == 200 && !r.overflow)
            ok = parse_metrics(r.body, m);
        esp_http_client_cleanup(client);
    }
    free(r.body);
    return ok;
}

void server_monitor_set_active(bool active)
{
    portENTER_CRITICAL(&s_lock);
    s_data.active = active;
    portEXIT_CRITICAL(&s_lock);
}

static void monitor_task(void *arg)
{
    (void)arg;
    metrics_t *next = calloc(1, sizeof(*next));
    if (!next) { vTaskDelete(NULL); return; }
    for (;;) {
        portENTER_CRITICAL(&s_lock);
        bool active = s_data.active;
        portEXIT_CRITICAL(&s_lock);
        if (active) {
            memset(next, 0, sizeof(*next));
            bool ok = fetch_metrics(next);
            portENTER_CRITICAL(&s_lock);
            if (ok) {
                s_data.metrics = *next;
                s_data.valid = true;
            }
            if (ok || s_data.failed != !ok) s_data.revision++;
            s_data.failed = !ok;
            portEXIT_CRITICAL(&s_lock);
        }
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

esp_err_t server_monitor_start(void)
{
    if (CONFIG_DESKTOP_SERVER_URL[0] == 0) return ESP_OK;
    return xTaskCreate(monitor_task, "server_monitor", 8192, NULL, 4, NULL) == pdPASS
        ? ESP_OK : ESP_ERR_NO_MEM;
}

static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, 14, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *caption(lv_obj_t *parent, const char *text, const lv_font_t *font,
                         uint32_t color, int x, int y)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_set_pos(obj, x, y);
    lv_label_set_text(obj, text);
    return obj;
}

static void fit_label(lv_obj_t *obj, int width)
{
    lv_obj_set_width(obj, width);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
}

static void format_bytes(double bytes, char *out, size_t size, bool rate)
{
    static const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    int unit = 0;
    while (bytes >= 1024 && unit < 5) { bytes /= 1024; unit++; }
    snprintf(out, size, "%.1f %s%s", bytes, units[unit], rate ? "/s" : "");
}

static void update_ui(lv_timer_t *timer)
{
    (void)timer;
    /* LVGL invokes this timer on its own task. Keep the snapshot off its stack. */
    static metrics_t m;
    unsigned revision;
    bool valid, failed;
    portENTER_CRITICAL(&s_lock);
    revision = s_data.revision;
    valid = s_data.valid;
    failed = s_data.failed;
    if (revision != s_ui.revision) m = s_data.metrics;
    portEXIT_CRITICAL(&s_lock);
    if (revision == s_ui.revision) return;
    s_ui.revision = revision;
    lv_label_set_text(s_ui.status, failed ? (valid ? "Offline - last sample" : "Connection failed") : "Live");
    lv_obj_set_style_text_color(s_ui.status, lv_color_hex(failed ? 0xFFAB83 : GREEN), 0);
    if (!valid) return;
    lv_label_set_text(s_ui.title, m.host);
    char a[48], b[48], line[128];
    double percent[] = {m.cpu, m.memory_percent, m.disk_percent};
    for (int i = 0; i < 3; i++) {
        snprintf(line, sizeof(line), "%.1f%%", percent[i]);
        lv_label_set_text(s_ui.values[i], line);
        lv_bar_set_value(s_ui.bars[i], (int)(percent[i] + 0.5), LV_ANIM_OFF);
    }
    lv_label_set_text(s_ui.details[0], "All cores");
    format_bytes(m.memory_used, a, sizeof(a), false);
    format_bytes(m.memory_total, b, sizeof(b), false);
    snprintf(line, sizeof(line), "%s / %s", a, b);
    lv_label_set_text(s_ui.details[1], line);
    format_bytes(m.disk_used, a, sizeof(a), false);
    format_bytes(m.disk_total, b, sizeof(b), false);
    snprintf(line, sizeof(line), "%s / %s", a, b);
    lv_label_set_text(s_ui.details[2], line);
    snprintf(line, sizeof(line), "%.2f   %.2f   %.2f", m.load[0], m.load[1], m.load[2]);
    lv_label_set_text(s_ui.values[3], line);
    format_bytes(m.rx, a, sizeof(a), true);
    format_bytes(m.tx, b, sizeof(b), true);
    snprintf(line, sizeof(line), "RX %s  /  TX %s", a, b);
    lv_label_set_text(s_ui.values[4], line);
    for (int i = 0; i < PROCESS_COUNT; i++) {
        if (i < m.cpu_count) {
            process_t *p = &m.cpu_processes[i];
            snprintf(line, sizeof(line), "%d  %s", p->pid, p->name);
            snprintf(a, sizeof(a), "%.1f%%", p->cpu);
        } else line[0] = a[0] = 0;
        lv_label_set_text(s_ui.cpu_rows[i], line);
        lv_label_set_text(s_ui.cpu_values[i], a);
        if (i < m.memory_count) {
            process_t *p = &m.memory_processes[i];
            format_bytes(p->rss, b, sizeof(b), false);
            snprintf(line, sizeof(line), "%d  %s", p->pid, p->name);
        } else line[0] = b[0] = 0;
        lv_label_set_text(s_ui.memory_rows[i], line);
        lv_label_set_text(s_ui.memory_values[i], b);
    }
    if (m.docker_available) snprintf(line, sizeof(line), "%d running / %d total", m.running, m.total);
    else snprintf(line, sizeof(line), "Docker unavailable");
    lv_label_set_text(s_ui.docker_summary, line);
    for (int i = 0; i < CONTAINER_COUNT; i++) {
        if (i < m.container_count) {
            snprintf(line, sizeof(line), "%s   %s", m.containers[i].name, m.containers[i].state);
            lv_obj_set_style_text_color(s_ui.container_rows[i],
                lv_color_hex(!strcmp(m.containers[i].state, "running") ? GREEN : MUTED), 0);
        } else line[0] = 0;
        lv_label_set_text(s_ui.container_rows[i], line);
    }
}

void server_monitor_ui_init(lv_obj_t *page, int width, int height)
{
    int margin = LV_MAX(12, width / 50), gap = LV_MAX(8, width / 80);
    int header = LV_MAX(52, height / 10);
    lv_obj_set_style_bg_color(page, lv_color_hex(0x101B2D), 0);
    s_ui.title = caption(page, "Server Monitor", &lv_font_montserrat_24, WHITE, margin, 8);
    fit_label(s_ui.title, width * 55 / 100);
    s_ui.status = caption(page, "Waiting for metrics", &lv_font_montserrat_16, MUTED, 0, 0);
    lv_obj_align(s_ui.status, LV_ALIGN_TOP_RIGHT, -margin, 12);
    if (CONFIG_DESKTOP_SERVER_URL[0] == 0) {
        lv_label_set_text(s_ui.status, "Not configured");
        lv_obj_t *help = caption(page, "Set Ubuntu metrics URL in menuconfig.",
                                &lv_font_montserrat_20, MUTED, margin, header + 16);
        fit_label(help, width - 2 * margin);
        return;
    }
    lv_obj_t *scroll = lv_obj_create(page);
    lv_obj_remove_style_all(scroll);
    lv_obj_set_pos(scroll, 0, header);
    lv_obj_set_size(scroll, width, height - header);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    lv_obj_add_flag(scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_AUTO);
    int card_w = (width - 2 * margin - 2 * gap) / 3;
    int card_h = LV_MAX(104, height / 5);
    const char *titles[] = {"CPU", "Memory", "Disk"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *card = panel(scroll, margin + i * (card_w + gap), 0, card_w, card_h, PANEL);
        caption(card, titles[i], &lv_font_montserrat_16, MUTED, 10, 8);
        s_ui.values[i] = caption(card, "--", &lv_font_montserrat_24, WHITE, 10, 28);
        s_ui.bars[i] = lv_bar_create(card);
        lv_obj_set_pos(s_ui.bars[i], 10, 60);
        lv_obj_set_size(s_ui.bars[i], card_w - 20, 8);
        lv_obj_set_style_bg_color(s_ui.bars[i], lv_color_hex(0x344960), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_ui.bars[i], lv_color_hex(i == 1 ? GREEN : BLUE), LV_PART_INDICATOR);
        s_ui.details[i] = caption(card, "--", &lv_font_montserrat_14, MUTED, 10, 73);
        fit_label(s_ui.details[i], card_w - 20);
    }
    int y = card_h + gap;
    int full_w = width - 2 * margin, half_w = (full_w - gap) / 2;
    int small_h = 76;
    for (int i = 0; i < 2; i++) {
        lv_obj_t *card = panel(scroll, margin + i * (half_w + gap), y, half_w, small_h, PANEL);
        caption(card, i == 0 ? "Load  1 / 5 / 15 min" : "Network", &lv_font_montserrat_14, MUTED, 10, 8);
        s_ui.values[i + 3] = caption(card, "--", &lv_font_montserrat_16, WHITE, 10, 31);
        fit_label(s_ui.values[i + 3], half_w - 20);
    }
    y += small_h + gap;
    int row_h = 23, list_h = 42 + PROCESS_COUNT * row_h;
    int value_w = LV_MIN(100, half_w / 3);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *card = panel(scroll, margin + i * (half_w + gap), y, half_w, list_h, PANEL);
        caption(card, i == 0 ? "Top CPU" : "Top Memory", &lv_font_montserrat_20, WHITE, 10, 8);
        for (int j = 0; j < PROCESS_COUNT; j++) {
            lv_obj_t *row = caption(card, "--", &lv_font_montserrat_14, MUTED, 10, 36 + j * row_h);
            fit_label(row, half_w - 20 - value_w);
            lv_obj_t *value = caption(card, "", &lv_font_montserrat_14, WHITE,
                                      half_w - 10 - value_w, 36 + j * row_h);
            lv_obj_set_width(value, value_w);
            lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
            if (i == 0) {
                s_ui.cpu_rows[j] = row;
                s_ui.cpu_values[j] = value;
            } else {
                s_ui.memory_rows[j] = row;
                s_ui.memory_values[j] = value;
            }
        }
    }
    y += list_h + gap;
    lv_obj_t *docker = panel(scroll, margin, y, full_w, 68 + CONTAINER_COUNT * row_h, PANEL);
    caption(docker, "Docker", &lv_font_montserrat_20, WHITE, 10, 8);
    s_ui.docker_summary = caption(docker, "Waiting", &lv_font_montserrat_14, MUTED, 10, 35);
    for (int i = 0; i < CONTAINER_COUNT; i++) {
        s_ui.container_rows[i] = caption(docker, "", &lv_font_montserrat_14, MUTED, 10, 60 + i * row_h);
        fit_label(s_ui.container_rows[i], full_w - 20);
    }
    lv_timer_create(update_ui, 1000, NULL);
}
