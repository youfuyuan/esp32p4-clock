#include "weather_dashboard.h"
#include "clock_settings.h"
#include "esp_heap_caps.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

extern const lv_font_t weather_font_32;
extern const lv_font_t weather_font_48;
extern const lv_font_t weather_font_112;

typedef enum { SKY_WAIT, SKY_CLEAR, SKY_CLOUD, SKY_RAIN, SKY_STORM, SKY_FOG, SKY_SNOW, SKY_NIGHT } sky_t;

static struct {
    lv_obj_t *page, *title, *hero, *scene, *status, *temperature, *unit, *condition, *range;
    lv_obj_t *values[3], *status_dot;
    sky_t sky;
    unsigned frame;
    lv_img_dsc_t images[2];
    void *image_buf[2];
    uint32_t image_size;
    bool capturing, cached;
} s;

typedef struct {
    uint32_t top, bottom, glow, light, ridge, foreground;
} palette_t;

static const palette_t palettes[] = {
    {0x243149, 0x162336, 0x627B9B, 0xC0D7EA, 0x344660, 0x24364C},
    {0x164D77, 0x16334F, 0xFFCA76, 0xFFE5A8, 0x287AA0, 0x20516F},
    {0x365674, 0x23374E, 0xA8C9D9, 0xD8E8EE, 0x456984, 0x30485F},
    {0x17445D, 0x14283F, 0x58B9D3, 0xA5E8F4, 0x24627A, 0x1D4157},
    {0x35305C, 0x1E2440, 0xAD94FF, 0xE1D6FF, 0x51477B, 0x302C53},
    {0x475F6B, 0x283D4A, 0xABC8C8, 0xDDE8E5, 0x597580, 0x394F5B},
    {0x355773, 0x20344E, 0xA6D8F4, 0xE5F4FF, 0x4C7392, 0x304C67},
    {0x22294F, 0x131B35, 0x899CF5, 0xD8E2FF, 0x353F70, 0x242C50},
};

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

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *text)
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

static void position_temperature_unit(void)
{
    lv_obj_update_layout(s.temperature);
    lv_obj_align_to(s.unit, s.temperature, LV_ALIGN_OUT_RIGHT_TOP, 8, 4);
}

typedef struct { lv_area_t area; int w, h; lv_draw_ctx_t *ctx; } art_t;

static int ax(const art_t *a, int x) { return a->area.x1 + x * a->w / 1000; }
static int ay(const art_t *a, int y) { return a->area.y1 + y * a->h / 1000; }

static void disc(const art_t *a, int x, int y, int radius, uint32_t color, lv_opa_t opacity)
{
    int r = radius * (a->w < a->h ? a->w : a->h) / 1000;
    if (r < 1) return;
    lv_area_t box = {ax(a, x) - r, ay(a, y) - r, ax(a, x) + r, ay(a, y) + r};
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(color);
    d.bg_opa = opacity;
    lv_draw_rect(a->ctx, &d, &box);
}

static void stroke(const art_t *a, int x1, int y1, int x2, int y2,
                   uint32_t color, int width, lv_opa_t opacity)
{
    lv_point_t p = {ax(a, x1), ay(a, y1)}, q = {ax(a, x2), ay(a, y2)};
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.width = width;
    d.opa = opacity;
    d.round_start = d.round_end = 1;
    lv_draw_line(a->ctx, &d, &p, &q);
}

static void ridge(const art_t *a, const int *heights, uint32_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = LV_OPA_COVER;
    for (int i = 0; i < 8; i++) {
        int x1 = i * 125, x2 = (i + 1) * 125;
        lv_point_t p[4] = {{ax(a, x1), ay(a, heights[i])}, {ax(a, x2), ay(a, heights[i + 1])},
                           {ax(a, x2), ay(a, 998)}, {ax(a, x1), ay(a, 998)}};
        lv_draw_polygon(a->ctx, &d, p, 4);
    }
}

static void draw_scene(lv_event_t *event)
{
    lv_obj_t *obj = lv_event_get_target(event);
    art_t a = {.ctx = lv_event_get_draw_ctx(event)};
    lv_obj_get_coords(obj, &a.area);
    if (s.cached && !s.capturing) {
        lv_draw_img_dsc_t image;
        lv_draw_img_dsc_init(&image);
        lv_draw_img(a.ctx, &image, &a.area, &s.images[s.frame]);
        return;
    }
    a.w = lv_area_get_width(&a.area);
    a.h = lv_area_get_height(&a.area);
    const palette_t *p = &palettes[s.sky];
    int line_width = a.h / 180;
    if (line_width < 1) line_width = 1;

    /* A fixed star field and thin orbital lines give the scene depth. */
    for (int i = 0; i < 22; i++) {
        int x = 35 + (i * 137 + 31) % 920;
        int y = 25 + (i * 83 + 17) % 490;
        disc(&a, x, y, i % 4 == 0 ? 5 : 3, 0xD4E9FF, 100 + (i % 3) * 35);
    }
    bool orb = s.sky == SKY_CLEAR || s.sky == SKY_NIGHT || s.sky == SKY_CLOUD;
    if (orb) {
        int cx = s.sky == SKY_CLOUD ? 620 : 555, cy = 355;
        for (int i = 5; i >= 1; i--)
            disc(&a, cx, cy, 145 + i * 24, p->glow, 12 + (5 - i) * 5);
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.color = lv_color_hex(p->light);
        arc.width = line_width;
        arc.opa = 100;
        lv_point_t center = {ax(&a, cx), ay(&a, cy)};
        int r = 210 * (a.w < a.h ? a.w : a.h) / 1000;
        lv_draw_arc(a.ctx, &arc, &center, r, 200, 325);
        lv_draw_arc(a.ctx, &arc, &center, r, 20, 110);
        disc(&a, cx, cy, 143, p->light, LV_OPA_COVER);
        if (s.sky == SKY_NIGHT) {
            disc(&a, cx + 80, cy - 55, 125, p->top, LV_OPA_COVER);
        } else {
            disc(&a, cx - 20, cy - 25, 110, 0xFFF2C8, 75);
        }
    }
    bool cloudy = s.sky == SKY_CLOUD || s.sky == SKY_RAIN || s.sky == SKY_STORM ||
                  s.sky == SKY_SNOW || s.sky == SKY_FOG;
    if (cloudy) {
        int drift = (int)(s.frame * 6) - 6;
        int x = 450 + drift;
        uint32_t c = s.sky == SKY_STORM ? 0x665C92 : 0x779AAF;
        disc(&a, x - 100, 420, 82, c, 230);
        disc(&a, x + 10, 385, 115, c, 240);
        disc(&a, x + 130, 425, 75, c, 230);
        stroke(&a, x - 130, 480, x + 150, 480, c, a.h / 14, 230);
    }
    if (s.sky == SKY_RAIN || s.sky == SKY_STORM || s.sky == SKY_SNOW) {
        for (int i = 0; i < 15; i++) {
            int x = 210 + (i * 97) % 600;
            int y = 505 + (i * 37 + (int)s.frame * 57) % 175;
            if (s.sky == SKY_SNOW) disc(&a, x, y, 6, p->light, 210);
            else stroke(&a, x, y, x - 18, y + 36, p->light, line_width * 2, 175);
        }
    }
    if (s.sky == SKY_STORM) {
        lv_draw_rect_dsc_t bolt;
        lv_draw_rect_dsc_init(&bolt);
        bolt.bg_color = lv_color_hex(0xFFD47C);
        bolt.bg_opa = LV_OPA_COVER;
        lv_point_t upper[] = {{ax(&a, 485), ay(&a, 475)}, {ax(&a, 545), ay(&a, 475)},
                              {ax(&a, 460), ay(&a, 585)}};
        lv_point_t lower[] = {{ax(&a, 460), ay(&a, 555)}, {ax(&a, 520), ay(&a, 555)},
                              {ax(&a, 435), ay(&a, 690)}};
        lv_draw_triangle(a.ctx, &bolt, upper);
        lv_draw_triangle(a.ctx, &bolt, lower);
    }
    if (s.sky == SKY_FOG) {
        for (int i = 0; i < 4; i++)
            stroke(&a, 180 + i * 35, 510 + i * 40, 820 - i * 30, 510 + i * 40,
                   p->light, line_width * 2, 120);
    }
    static const int back[] = {740, 665, 700, 590, 660, 610, 690, 620, 685};
    static const int front[] = {815, 760, 800, 720, 770, 690, 745, 705, 775};
    ridge(&a, back, p->ridge);
    ridge(&a, front, p->foreground);
    for (int i = 0; i < 3; i++)
        stroke(&a, 320 + i * 55, 870 + i * 40, 800 - i * 60, 870 + i * 40,
               p->light, line_width, 55);
}

static bool scene_animated(void)
{
    return s.sky == SKY_RAIN || s.sky == SKY_STORM || s.sky == SKY_SNOW || s.sky == SKY_CLOUD;
}

static void cache_scene(void)
{
#if LV_USE_SNAPSHOT
    s.cached = false;
    uint32_t size = lv_snapshot_buf_size_needed(s.scene, LV_IMG_CF_TRUE_COLOR_ALPHA);
    if (!size) return;
    if (s.image_size != size) {
        for (int i = 0; i < 2; i++) {
            lv_img_cache_invalidate_src(&s.images[i]);
            heap_caps_free(s.image_buf[i]);
            s.image_buf[i] = NULL;
        }
        s.image_size = size;
    }
    int count = scene_animated() ? 2 : 1;
    s.capturing = true;
    for (int i = 0; i < count; i++) {
        if (!s.image_buf[i]) s.image_buf[i] = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s.image_buf[i]) break;
        lv_img_cache_invalidate_src(&s.images[i]);
        s.frame = i;
        if (lv_snapshot_take_to_buf(s.scene, LV_IMG_CF_TRUE_COLOR_ALPHA, &s.images[i],
                                    s.image_buf[i], size) != LV_RES_OK) break;
        if (i == count - 1) s.cached = true;
    }
    s.frame = 0;
    s.capturing = false;
#endif
}

static sky_t choose_sky(int code)
{
    if (code < 0) return SKY_WAIT;
    if (code == 0 || code == 1) {
        time_t now = time(NULL);
        struct tm local;
        if (localtime_r(&now, &local) && (local.tm_hour < 6 || local.tm_hour >= 19)) return SKY_NIGHT;
        return SKY_CLEAR;
    }
    if (code == 45 || code == 48) return SKY_FOG;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return SKY_SNOW;
    if (code >= 95) return SKY_STORM;
    if (code >= 51) return SKY_RAIN;
    return SKY_CLOUD;
}

const char *weather_condition(int code)
{
    if (code == 0) return "晴";
    if (code == 1) return "晴间少云";
    if (code == 2) return "多云";
    if (code == 3) return "阴";
    if (code == 45 || code == 48) return "雾";
    if (code >= 51 && code <= 57) return "毛毛雨";
    if (code >= 61 && code <= 65) return code == 61 ? "小雨" : code == 63 ? "中雨" : "大雨";
    if (code == 66 || code == 67) return "冻雨";
    if (code >= 71 && code <= 77) return "雪";
    if (code >= 80 && code <= 82) return "阵雨";
    if (code == 85 || code == 86) return "阵雪";
    if (code >= 95 && code <= 99) return "雷雨";
    return "未知";
}

static void animate_scene(lv_timer_t *timer)
{
    (void)timer;
    lv_obj_t *tiles = lv_obj_get_parent(s.page);
    if (lv_tileview_get_tile_act(tiles) != s.page) return;
    /* Keep the scene still while the tile is moving. */
    if (lv_obj_get_scroll_x(tiles) != lv_obj_get_x(s.page)) return;
    if (scene_animated() && s.cached) {
        s.frame ^= 1;
        lv_obj_invalidate(s.scene);
    }
}

void weather_dashboard_init(lv_obj_t *page, int w, int h)
{
    s.page = page;
    s.sky = SKY_WAIT;
    int margin = w * 4 / 100, inner = w - 2 * margin;
    char title_text[32];
    snprintf(title_text, sizeof(title_text), "%s天气", clock_city_get(clock_settings_get().city)->name);
    s.title = label(page, h >= 700 ? &weather_font_48 : &weather_font_32, 0xF1F6FF, title_text);
    lv_obj_set_pos(s.title, margin, h * 2 / 100);
    lv_obj_t *eyebrow = label(page, &lv_font_montserrat_16, 0x8299B6, "CURRENT  /  LIVE WEATHER");
    lv_obj_set_pos(eyebrow, margin, h * 2 / 100 + (h >= 700 ? 58 : 38));
    s.status = label(page, &weather_font_32, 0xA6B9D0, "网络未连接");
    lv_obj_align(s.status, LV_ALIGN_TOP_RIGHT, -margin, h * 4 / 100);
    s.status_dot = panel(page, 0, 0, 12, 12, 0x697C91, LV_RADIUS_CIRCLE);

    int hero_h = h * 51 / 100;
    s.hero = panel(page, margin, h * 17 / 100, inner, hero_h, palettes[0].top, 28);
    lv_obj_set_style_bg_grad_color(s.hero, lv_color_hex(palettes[0].bottom), 0);
    lv_obj_set_style_bg_grad_dir(s.hero, LV_GRAD_DIR_VER, 0);
    s.scene = lv_obj_create(s.hero);
    lv_obj_remove_style_all(s.scene);
    lv_obj_set_pos(s.scene, inner * 47 / 100, hero_h * 4 / 100);
    lv_obj_set_size(s.scene, inner * 52 / 100, hero_h * 92 / 100);
    lv_obj_clear_flag(s.scene, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s.scene, draw_scene, LV_EVENT_DRAW_MAIN_END, NULL);

    int tx = inner * 5 / 100;
    lv_obj_t *caption = label(s.hero, &weather_font_32, 0xB5CBE1, "当前温度");
    lv_obj_set_pos(caption, tx, hero_h * 8 / 100);
    const lv_font_t *temp_font = h >= 700 ? &weather_font_112 : &weather_font_48;
    s.temperature = label(s.hero, temp_font, 0xFFFFFF, "--");
    lv_obj_set_pos(s.temperature, tx, hero_h * 21 / 100);
    s.unit = lv_obj_create(s.hero);
    lv_obj_remove_style_all(s.unit);
    lv_obj_set_size(s.unit, h >= 700 ? 76 : 48, h >= 700 ? 60 : 36);
    lv_obj_clear_flag(s.unit, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    /* Render the degree mark as a ring, independent of font coverage. */
    int degree_size = h >= 700 ? 16 : 10;
    lv_obj_t *degree = lv_obj_create(s.unit);
    lv_obj_remove_style_all(degree);
    lv_obj_set_size(degree, degree_size, degree_size);
    lv_obj_set_pos(degree, 0, h >= 700 ? 8 : 5);
    lv_obj_set_style_radius(degree, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(degree, h >= 700 ? 3 : 2, 0);
    lv_obj_set_style_border_color(degree, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(degree, LV_OPA_COVER, 0);
    lv_obj_clear_flag(degree, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *celsius = label(s.unit, h >= 700 ? &weather_font_48 : &weather_font_32, 0xFFFFFF, "C");
    lv_obj_set_pos(celsius, degree_size + 3, 0);
    position_temperature_unit();
    s.condition = label(s.hero, &weather_font_48, 0xE0EDFA, "--");
    lv_obj_set_pos(s.condition, tx, hero_h * (h >= 700 ? 57 : 47) / 100);
    s.range = label(s.hero, &weather_font_32, 0xAFC5DB, "最高 --°   最低 --°");
    lv_obj_set_pos(s.range, tx, hero_h * (h >= 700 ? 78 : 74) / 100);

    int gap = w * 2 / 100, card_w = (inner - 2 * gap) / 3, card_h = h * 20 / 100;
    const char *names[] = {"体感", "湿度", "风速"};
    const uint32_t accents[] = {0xFFB66C, 0x6ED6EB, 0x9BAAFF};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *card = panel(page, margin + i * (card_w + gap), h * 71 / 100,
                               card_w, card_h, 0x1B2638, 22);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(0x30435A), 0);
        panel(card, card_w * 6 / 100, card_h * 22 / 100, 5, card_h * 56 / 100,
              accents[i], LV_RADIUS_CIRCLE);
        lv_obj_t *name = label(card, &weather_font_32, accents[i], names[i]);
        lv_obj_set_pos(name, card_w * 13 / 100, card_h * 13 / 100);
        s.values[i] = label(card, h >= 700 ? &weather_font_48 : &weather_font_32, 0xF2F6FF, "--");
        lv_obj_set_pos(s.values[i], card_w * 13 / 100, card_h * 48 / 100);
    }
    lv_obj_t *source = label(page, &lv_font_montserrat_16, 0x8299B6, "OPEN-METEO");
    lv_obj_align(source, LV_ALIGN_BOTTOM_LEFT, margin, -h * 3 / 100);
    lv_obj_t *hint = label(page, &weather_font_32, 0x8299B6, "左右滑动切换");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_RIGHT, -margin, -h * 3 / 100);
    cache_scene();
    lv_timer_create(animate_scene, 1000, NULL);
}

static int rounded(float value) { return (int)(value + (value < 0 ? -0.5f : 0.5f)); }

void weather_dashboard_update(const shenzhen_weather_t *weather, bool connected)
{
    char text[80], stamp[12] = "--:--";
    char title[32];
    snprintf(title, sizeof(title), "%s天气", clock_city_get(clock_settings_get().city)->name);
    set_text(s.title, title);
    if (!weather->valid) {
        if (strcmp(lv_label_get_text(s.temperature), "--")) {
            set_text(s.temperature, "--");
            position_temperature_unit();
        }
        set_text(s.condition, "--");
        set_text(s.range, "最高 --°   最低 --°");
        for (int i = 0; i < 3; i++) set_text(s.values[i], "--");
    }
    if (weather->valid) {
        struct tm local;
        if (localtime_r(&weather->updated_at, &local)) strftime(stamp, sizeof(stamp), "%H:%M", &local);
    }
    if (!connected) snprintf(text, sizeof(text), "网络未连接");
    else if (weather->request_failed) snprintf(text, sizeof(text), "更新失败");
    else if (!weather->valid) snprintf(text, sizeof(text), "正在获取");
    else snprintf(text, sizeof(text), "更新 %s", stamp);
    if (strcmp(lv_label_get_text(s.status), text) != 0 || lv_obj_get_x(s.status_dot) == 0) {
        set_text(s.status, text);
        lv_obj_update_layout(s.status);
        lv_obj_align_to(s.status_dot, s.status, LV_ALIGN_OUT_LEFT_MID, -12, 0);
        lv_obj_set_style_bg_color(s.status_dot, lv_color_hex(connected && weather->valid &&
            !weather->request_failed ? 0x54D7B0 : 0x697C91), 0);
    }
    sky_t sky = choose_sky(weather->valid ? weather->weather_code : -1);
    if (sky != s.sky) {
        s.sky = sky;
        lv_obj_set_style_bg_color(s.hero, lv_color_hex(palettes[sky].top), 0);
        lv_obj_set_style_bg_grad_color(s.hero, lv_color_hex(palettes[sky].bottom), 0);
        cache_scene();
        lv_obj_invalidate(s.scene);
    }
    if (!weather->valid) return;
    snprintf(text, sizeof(text), "%d", rounded(weather->temperature));
    if (strcmp(lv_label_get_text(s.temperature), text) != 0) {
        set_text(s.temperature, text);
        position_temperature_unit();
    }
    set_text(s.condition, weather_condition(weather->weather_code));
    snprintf(text, sizeof(text), "最高 %d°   最低 %d°", rounded(weather->high), rounded(weather->low));
    set_text(s.range, text);
    snprintf(text, sizeof(text), "%d°C", rounded(weather->apparent_temperature));
    set_text(s.values[0], text);
    snprintf(text, sizeof(text), "%d%%", rounded(weather->humidity));
    set_text(s.values[1], text);
    static const char *directions[] = {"北", "东北", "东", "东南", "南", "西南", "西", "西北"};
    int direction = ((weather->wind_direction + 22) / 45) % 8;
    snprintf(text, sizeof(text), "%s %d km/h", directions[direction], rounded(weather->wind_speed));
    set_text(s.values[2], text);
}
