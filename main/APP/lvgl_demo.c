/**
 ******************************************************************************
 * @file        lvgl_demo.c
 * @version     V1.0
 * @brief       LVGL V8移植 实验
 ******************************************************************************
 * @attention   Waiken-Smart 慧勤智远
 * 
 * 实验平台:     慧勤智远 ESP32-P4 开发板
 ******************************************************************************
 */

#include "lvgl_demo.h"
#include "lcd.h"
#include "touch.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "demos/lv_demos.h"
#include "esp_lvgl_port.h"
#include "esp_lvgl_port_disp.h"
#include "weather_clock.h"


/**
 * @brief       初始化并注册显示设备
 * @param       无
 * @retval      lvgl显示设备指针
 */
lv_disp_t *lv_port_disp_init(void)
{
    lv_disp_t *lcd_disp_handle = NULL; 

    /* 初始化显示设备LCD */
    lcd_init();                 /* LCD初始化 */

    if (lcddev.id <= 0x7084)    /* RGB屏触摸屏 */
    {
        /* 初始化LVGL显示配置 */
        const lvgl_port_display_cfg_t rgb_disp_cfg = {
            .panel_handle = lcddev.lcd_panel_handle,
            .buffer_size = lcddev.width * lcddev.width,
            .double_buffer = 0,
            .hres = lcddev.width,
            .vres = lcddev.height,
            .monochrome = false,
#if LVGL_VERSION_MAJOR >= 9
            .color_format = LV_COLOR_FORMAT_RGB565,
#endif
            .rotation = {           /* 必须与RGBLCD配置一样 */
                .swap_xy = false,
                .mirror_x = (lcddev.width == 1080 && lcddev.height == 1920) ? false : true,
                .mirror_y = false,
            },
            .flags = {
                .buff_dma = false,
                .buff_spiram = false,
                .full_refresh = false,
                .direct_mode = true,
#if LVGL_VERSION_MAJOR >= 9
                .swap_bytes = false,
#endif
            }
        };
        const lvgl_port_display_rgb_cfg_t rgb_cfg = {
            .flags = {
                .bb_mode = true,
                .avoid_tearing = true,
            }
        };

        lcd_disp_handle = lvgl_port_add_disp_rgb(&rgb_disp_cfg, &rgb_cfg);
    }
    else                        /* MIPI屏触摸屏 */
    {
        /* 初始化LVGL显示配置 */
        const lvgl_port_display_cfg_t disp_cfg = {
            .io_handle = lcddev.lcd_dbi_io,         /* 设置io_handle为lcddev.lcd_dbi_io，用于处理显示设备的IO操作 */
            .panel_handle = lcddev.lcd_panel_handle,/* 设置panel_handle为lcddev.lcd_panel_handle，用于处理显示设备的面板操作 */
            .control_handle = NULL,                 /* 设置control_handle为NULL，用于处理显示设备的控制操作 */
            .buffer_size = lcddev.width * lcddev.height,    /* 横屏逻辑画布与竖屏物理屏像素总数相同 */
            .double_buffer = false,                /* avoid_tearing模式直接使用DSI双帧缓冲 */
            .hres = (lcddev.width == 1080 && lcddev.height == 1920) ? lcddev.height : lcddev.width,
            .vres = (lcddev.width == 1080 && lcddev.height == 1920) ? lcddev.width : lcddev.height,
            .monochrome = false,                    /* 设置monochrome为false，用于设置显示设备是否为单色 */
            .rotation = {                           /* 旋转值必须与esp_lcd中用于屏幕初始设置的值相同 */
                .swap_xy = false,
                .mirror_x = (lcddev.width == 1080 && lcddev.height == 1920) ? false : true,
                .mirror_y = false,
            },
#if LVGL_VERSION_MAJOR >= 9                     /* LVGL9？ */
#if CONFIG_BSP_LCD_COLOR_FORMAT_RGB888
            .color_format = LV_COLOR_FORMAT_RGB888,
#else
            .color_format = LV_COLOR_FORMAT_RGB565,
#endif
#endif
            .flags = {
                .buff_dma = false,                 /* 分配的LVGL缓冲区支持DMA */
                .buff_spiram = true,               /* 分配的LVGL缓冲区使用PSRAM */
#if LVGL_VERSION_MAJOR >= 9
                .swap_bytes = (BSP_LCD_BIGENDIAN ? true : false),
#endif
                .sw_rotate = false,                 /* SW旋转不支持避免撕裂 */
                .full_refresh = false,
                .direct_mode = true,
            }
        };

        const lvgl_port_display_dsi_cfg_t  dpi_cfg = {
            .flags = {
                .avoid_tearing = true,              /* 开启防撕裂 */
            }
        };

        lcd_disp_handle = lvgl_port_add_disp_dsi(&disp_cfg, &dpi_cfg);
    }

    return lcd_disp_handle;                    
}

/**
 * @brief       图形库的触摸屏读取回调函数
 * @param       indev_drv   : 触摸屏设备
 * @param       data        : 输入设备数据结构体
 * @retval      无
 */
void touchpad_read(lv_indev_drv_t *indev_drv, lv_indev_data_t *data)
{
    assert(indev_drv); /* 确保驱动程序有效 */
    /* 从触摸控制器读取数据到内存 */
    tp_dev.scan(0); /* 扫描触摸数据 */

    if (tp_dev.sta & TP_PRES_DOWN) /* 检查触摸是否按下 */
    {
        /* 触摸IC返回物理竖屏坐标，反变换为LVGL横屏逻辑坐标（对应PPA逆时针90度） */
        if (lcddev.width == 1080 && lcddev.height == 1920) {
            data->point.x = lcddev.height - 1 - tp_dev.y[0];
            data->point.y = tp_dev.x[0];
        } else {
            data->point.x = tp_dev.x[0];
            data->point.y = tp_dev.y[0];
        }
        data->state = LV_INDEV_STATE_PRESSED; /* 设置状态为按下 */
    }
    else
    {
        data->state = LV_INDEV_STATE_RELEASED; /* 设置状态为释放 */
    }
}

/**
 * @brief       初始化并注册输入设备
 * @param       无
 * @retval      lvgl输入设备指针
 */
lv_indev_t *lv_port_indev_init(void)
{
    /* 初始化触摸屏 */
    tp_dev.init();

    /* 初始化输入设备 */
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);

    /* 配置输入设备类型 */
    indev_drv.type = LV_INDEV_TYPE_POINTER;

    /* 设置输入设备读取回调函数 */
    indev_drv.read_cb = touchpad_read;

    /* 在LVGL中注册驱动程序，并保存创建的输入设备对象 */
    lv_indev_t *indev = lv_indev_drv_register(&indev_drv);
    if (indev) {
        /* Sample touch more frequently while keeping display refresh independent. */
        lv_timer_set_period(indev_drv.read_timer, 20);
    }
    return indev;
}

static void counter_button_event_cb(lv_event_t *e)
{
    lv_obj_t *counter_label = lv_event_get_user_data(e);
    static uint32_t count;

    if (lv_event_get_code(e) == LV_EVENT_CLICKED)
    {
        count++;
        lv_label_set_text_fmt(counter_label, "Clicked: %lu", (unsigned long)count);
    }
}

static void slider_event_cb(lv_event_t *e)
{
    lv_obj_t *value_label = lv_event_get_user_data(e);
    lv_obj_t *slider = lv_event_get_target(e);
    int32_t value = lv_slider_get_value(slider);

    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED)
    {
        lv_label_set_text_fmt(value_label, "Brightness: %ld%%", (long)value);
    }
}

static void lvgl_basic_demo(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x0B1220), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "LVGL Widget Demo");
    lv_obj_set_style_text_color(title, lv_color_hex(0xF8FAFC), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *counter_label = lv_label_create(screen);
    lv_label_set_text(counter_label, "Clicked: 0");
    lv_obj_set_style_text_color(counter_label, lv_color_hex(0x38BDF8), LV_PART_MAIN);
    lv_obj_align(counter_label, LV_ALIGN_CENTER, 0, -70);

    lv_obj_t *button = lv_btn_create(screen);
    lv_obj_set_size(button, 180, 56);
    lv_obj_align(button, LV_ALIGN_CENTER, 0, -10);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x2563EB), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_add_event_cb(button, counter_button_event_cb, LV_EVENT_CLICKED, counter_label);

    lv_obj_t *button_label = lv_label_create(button);
    lv_label_set_text(button_label, "Press me");
    lv_obj_set_style_text_color(button_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(button_label);

    lv_obj_t *value_label = lv_label_create(screen);
    lv_label_set_text(value_label, "Brightness: 50%");
    lv_obj_set_style_text_color(value_label, lv_color_hex(0xA7F3D0), LV_PART_MAIN);
    lv_obj_align(value_label, LV_ALIGN_CENTER, 0, 70);

    lv_obj_t *slider = lv_slider_create(screen);
    lv_obj_set_width(slider, 220);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, 50, LV_ANIM_OFF);
    lv_obj_align(slider, LV_ALIGN_CENTER, 0, 115);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0x10B981), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(0xF8FAFC), LV_PART_KNOB);
    lv_obj_add_event_cb(slider, slider_event_cb, LV_EVENT_VALUE_CHANGED, value_label);
}

/**
 * @brief       lvgl_demo入口函数
 * @param       无
 * @retval      无
 */
void lvgl_demo(void)
{
    /* 初始化LVGL端口配置 */
    lvgl_port_cfg_t lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    /* 初始化LVGL端口 */
    lvgl_port_init(&lvgl_port_cfg);

    lv_port_disp_init();    /* lvgl显示接口初始化,放在lv_init()的后面 */
    lv_port_indev_init();   /* lvgl输入接口初始化,放在lv_init()的后面 */

    /* 锁定互斥锁，因为LVGL API不是线程安全的 */
    if (lvgl_port_lock(0))
    {
        weather_clock_ui_init();

        /* 官方demo,需要在SDK Configuration中开启对应Demo */
        //lv_demo_music();
        //lv_demo_benchmark();
        //lv_demo_widgets();
        //lv_demo_stress();
        //lv_demo_keypad_encoder();


        /* 释放互斥锁 */
        lvgl_port_unlock();  /* 释放互斥锁 */
    }
}
