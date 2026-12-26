#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "led.h"
#include "lcd.h"
#include <stdio.h>
#include "lvgl_demo.h"
#include "weather_clock.h"

void app_main(void)
{
    esp_err_t ret;
    uint8_t x = 0;
    
    ret = nvs_flash_init();     /* 初始化NVS */
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    
    //led_init();                 /* LED初始化 */
    //lcd_init();                 /* LCD屏初始化 */

    lvgl_demo();
    ESP_ERROR_CHECK(weather_clock_start());

    //while (1)
    //{
    //    vTaskDelay(pdMS_TO_TICKS(500));
    //}
}
