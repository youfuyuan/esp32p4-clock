#include "wifi_connect.h"
#include "wifi_ui.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include <stdbool.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>

#define DEFAULT_SCAN_LIST_SIZE  12
#define WIFI_SCAN_DONE_BIT      BIT0
#define MAX_RETRY_COUNT         3

static const char *TAG = "wifi_connect";
static EventGroupHandle_t s_wifi_event_group;
static esp_event_handler_instance_t s_scan_handler;

/* 存储12个WIFI名称 */
static wifi_ap_record_t ap_info[DEFAULT_SCAN_LIST_SIZE];

/**
 * @brief       WiFi事件处理函数
 * @param       arg : 参数
 * @param       event_base : 事件基
 * @param       event_id : 事件ID
 * @param       event_data : 事件数据
 * @retval      无
 */
static void wifi_event_handler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) 
	{
        ESP_LOGI(TAG, "WiFi扫描完成");
        xEventGroupSetBits(s_wifi_event_group, WIFI_SCAN_DONE_BIT);
    }
}

/**
 * @brief       将Wi-Fi初始化为sta并设置扫描方法
 * @param       无
 * @retval      ESP错误代码
 */
esp_err_t wifi_scan(void)
{
    uint16_t ap_count = 0;
    uint16_t number = DEFAULT_SCAN_LIST_SIZE;
    esp_err_t ret;
    int retry_count = 0;

    /* 初始化ap_info数组 */
    memset(ap_info, 0, sizeof(ap_info));

    /* 创建事件组 */
    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == NULL) 
	{
        ESP_LOGE(TAG, "创建事件组失败");
        return ESP_FAIL;
    }

    /* 注册WiFi事件 */
    ret = esp_event_handler_instance_register(WIFI_EVENT,
                                              WIFI_EVENT_SCAN_DONE,
                                              &wifi_event_handler,
                                              NULL,
                                              &s_scan_handler);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "注册WiFi扫描事件失败: %s", esp_err_to_name(ret));
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
        return ret;
    }

    /* 设置WIFI为STA模式 */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    /* 启动WIFI */
    ESP_ERROR_CHECK(esp_wifi_start());

    /* 开始扫描附近的WIFI */
    while (retry_count < MAX_RETRY_COUNT) 
	{
        ESP_LOGI(TAG, "开始WiFi扫描，尝试 %d/%d", retry_count + 1, MAX_RETRY_COUNT);
        
        xEventGroupClearBits(s_wifi_event_group, WIFI_SCAN_DONE_BIT);
        ret = esp_wifi_scan_start(NULL, true);
        if (ret != ESP_OK) 
		{
            ESP_LOGE(TAG, "扫描启动失败: %s", esp_err_to_name(ret));
            retry_count++;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        /* 等待扫描完成 */
        EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                              WIFI_SCAN_DONE_BIT,
                                              pdFALSE,
                                              pdFALSE,
                                              pdMS_TO_TICKS(10000));
        
        if (bits & WIFI_SCAN_DONE_BIT) 
		{
            break;
        } 
		else 
		{
            ESP_LOGW(TAG, "扫描超时，重试...");
            retry_count++;
        }
    }

    if (retry_count >= MAX_RETRY_COUNT) 
	{
        ESP_LOGE(TAG, "WiFi扫描失败，达到最大重试次数");
        if (lvgl_port_lock(1000)) {
            wifi_ui_set_networks(NULL, 0);
            lvgl_port_unlock();
        }
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, s_scan_handler);
        s_scan_handler = NULL;
        return ESP_FAIL;
    }

    /* 获取扫描结果数量 */
    ESP_ERROR_CHECK(esp_wifi_scan_get_ap_num(&ap_count));
    ESP_LOGI(TAG, "扫描到 %u 个AP", ap_count);

    /* 获取扫描结果 */
    ret = esp_wifi_scan_get_ap_records(&number, ap_info);
    if (ret != ESP_OK) 
	{
        ESP_LOGE(TAG, "获取扫描记录失败: %s", esp_err_to_name(ret));
        if (lvgl_port_lock(1000)) {
            wifi_ui_set_networks(NULL, 0);
            lvgl_port_unlock();
        }
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, s_scan_handler);
        s_scan_handler = NULL;
        return ret;
    }
    
    wifi_ui_network_t networks[DEFAULT_SCAN_LIST_SIZE];
    size_t network_count = 0;
    uint16_t display_count = (number < DEFAULT_SCAN_LIST_SIZE) ? number : DEFAULT_SCAN_LIST_SIZE;

    for (uint16_t i = 0; i < display_count && network_count < DEFAULT_SCAN_LIST_SIZE; i++) {
        if (ap_info[i].ssid[0] == '\0') continue;

        bool duplicate = false;
        for (size_t j = 0; j < network_count; j++) {
            if (strcmp(networks[j].name, (const char *)ap_info[i].ssid) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;

        memset(&networks[network_count], 0, sizeof(networks[network_count]));
        snprintf(networks[network_count].name,
                 sizeof(networks[network_count].name),
                 "%s",
                 (const char *)ap_info[i].ssid);
        networks[network_count].signal_dbm = ap_info[i].rssi;
        networks[network_count].secured = ap_info[i].authmode != WIFI_AUTH_OPEN;

        ESP_LOGI(TAG, "SSID \t\t%s", ap_info[i].ssid);
        ESP_LOGI(TAG, "RSSI \t\t%d", ap_info[i].rssi);
        ESP_LOGI(TAG, "Channel \t\t%d", ap_info[i].primary);
        network_count++;
    }

    if (lvgl_port_lock(1000)) {
        wifi_ui_set_networks(networks, network_count);
        lvgl_port_unlock();
    } else {
        ESP_LOGW(TAG, "无法获取LVGL锁，跳过网络列表更新");
    }

    /* 清理资源 */
    vEventGroupDelete(s_wifi_event_group);
    s_wifi_event_group = NULL;
    
    /* 注销事件处理器 */
    esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, s_scan_handler);
    s_scan_handler = NULL;

    return ESP_OK;
}
