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
#include "esp_netif.h"
#include "esp_log.h"
#include <stdbool.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_SCAN_LIST_SIZE  12
#define WIFI_SCAN_DONE_BIT      BIT0
#define WIFI_CONNECT_DONE_BIT   BIT0
#define WIFI_DISCONNECT_BIT     BIT1
#define MAX_RETRY_COUNT         3

static const char *TAG = "wifi_connect";
static EventGroupHandle_t s_wifi_event_group;
static esp_event_handler_instance_t s_scan_handler;
static bool s_wifi_initialized;
static esp_netif_t *s_wifi_netif;
static SemaphoreHandle_t s_wifi_operation_mutex;
static volatile bool s_wifi_scan_active;
static void wifi_ui_submit(uint32_t request_id,
                           const char *name,
                           const char *password,
                           void *user_data);

typedef struct {
    uint32_t request_id;
    char name[33];
    char password[65];
} wifi_connect_request_t;

static EventGroupHandle_t s_connect_events;

static void wifi_connect_event_handler(void *arg,
                                       esp_event_base_t event_base,
                                       int32_t event_id,
                                       void *event_data)
{
    (void)arg;
    (void)event_data;
    if (!s_connect_events) return;
    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
        xEventGroupSetBits(s_connect_events, WIFI_CONNECT_DONE_BIT);
    else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED)
        xEventGroupSetBits(s_connect_events, WIFI_DISCONNECT_BIT);
}

esp_err_t wifi_connect_init(void)
{
    if (!s_wifi_operation_mutex) {
        s_wifi_operation_mutex = xSemaphoreCreateMutex();
        if (!s_wifi_operation_mutex) return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) return ret;

    ret = esp_event_loop_create_default();
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) return ret;

    if (!s_wifi_netif) {
        s_wifi_netif = esp_netif_create_default_wifi_sta();
        if (!s_wifi_netif) return ESP_FAIL;
    }

    if (!s_wifi_initialized) {
        wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
        ret = esp_wifi_init(&init);
        if (ret != ESP_OK) return ret;
        s_wifi_initialized = true;
    }
    wifi_ui_set_submit_callback(wifi_ui_submit, NULL);
    return ESP_OK;
}

bool wifi_operation_lock(TickType_t timeout)
{
    if (!s_wifi_operation_mutex) return false;
    return xSemaphoreTake(s_wifi_operation_mutex, timeout) == pdTRUE;
}

void wifi_operation_unlock(void)
{
    if (s_wifi_operation_mutex) xSemaphoreGive(s_wifi_operation_mutex);
}

bool wifi_scan_in_progress(void)
{
    return s_wifi_scan_active;
}

static esp_err_t wifi_status_update(uint32_t request_id,
                                    wifi_ui_status_t status,
                                    const char *message)
{
    if (!lvgl_port_lock(1000)) return ESP_FAIL;
    wifi_ui_set_status(request_id, status, message);
    lvgl_port_unlock();
    return ESP_OK;
}

static esp_err_t wifi_boot_status_update(wifi_ui_status_t status, const char *message)
{
    if (!lvgl_port_lock(1000)) return ESP_FAIL;
    wifi_ui_set_boot_status(status, message);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t wifi_credentials_save(const char *ssid, const char *password)
{
    if (!ssid || !ssid[0] || !password) return ESP_ERR_INVALID_ARG;

    nvs_handle_t handle;
    esp_err_t err = nvs_open("wifi_creds", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_str(handle, "ssid", ssid);
    if (err == ESP_OK) err = nvs_set_str(handle, "password", password);
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

esp_err_t wifi_credentials_load(char *ssid, size_t ssid_size,
                                char *password, size_t password_size)
{
    if (!ssid || ssid_size == 0 || !password || password_size == 0)
        return ESP_ERR_INVALID_ARG;

    ssid[0] = '\0';
    password[0] = '\0';
    nvs_handle_t handle;
    esp_err_t err = nvs_open("wifi_creds", NVS_READONLY, &handle);
    if (err != ESP_OK) return err;

    size_t ssid_len = ssid_size;
    size_t password_len = password_size;
    err = nvs_get_str(handle, "ssid", ssid, &ssid_len);
    if (err == ESP_OK) err = nvs_get_str(handle, "password", password, &password_len);
    nvs_close(handle);
    return err;
}

esp_err_t wifi_credentials_delete(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open("wifi_creds", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    esp_err_t ssid_err = nvs_erase_key(handle, "ssid");
    esp_err_t password_err = nvs_erase_key(handle, "password");
    esp_err_t commit_err = nvs_commit(handle);
    nvs_close(handle);

    if (ssid_err == ESP_ERR_NVS_NOT_FOUND) ssid_err = ESP_OK;
    if (password_err == ESP_ERR_NVS_NOT_FOUND) password_err = ESP_OK;
    if (ssid_err != ESP_OK) return ssid_err;
    if (password_err != ESP_OK) return password_err;
    if (commit_err == ESP_OK) {
        esp_wifi_disconnect();
    }
    return commit_err;
}


static void wifi_connect_task(void *arg)
{
    wifi_connect_request_t *request = arg;
    esp_event_handler_instance_t ip_handler = NULL;
    esp_event_handler_instance_t wifi_handler = NULL;
    esp_err_t ret = wifi_connect_init();

    if (ret == ESP_OK) {
        s_connect_events = xEventGroupCreate();
    }
    if (ret == ESP_OK && s_connect_events) {
        xEventGroupClearBits(s_connect_events, WIFI_CONNECT_DONE_BIT | WIFI_DISCONNECT_BIT);
        ret = esp_event_handler_instance_register(IP_EVENT,
                                                  IP_EVENT_STA_GOT_IP,
                                                  &wifi_connect_event_handler,
                                                  NULL,
                                                  &ip_handler);
    }
    if (ret == ESP_OK) {
        ret = esp_event_handler_instance_register(WIFI_EVENT,
                                                  WIFI_EVENT_STA_DISCONNECTED,
                                                  &wifi_connect_event_handler,
                                                  NULL,
                                                  &wifi_handler);
    }

    wifi_config_t config = {0};
    if (ret == ESP_OK) {
        ret = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    }
    if (ret == ESP_OK) {
        size_t name_len = strnlen(request->name, sizeof(request->name));
        size_t password_len = strnlen(request->password, sizeof(request->password));
        memcpy(config.sta.ssid, request->name,
               name_len < sizeof(config.sta.ssid) ? name_len : sizeof(config.sta.ssid));
        memcpy(config.sta.password, request->password,
               password_len < sizeof(config.sta.password) ? password_len : sizeof(config.sta.password));
        config.sta.threshold.authmode = WIFI_AUTH_OPEN;
        ret = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    if (ret == ESP_OK) {
        ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    }
    if (ret == ESP_OK) {
        ret = esp_wifi_start();
        if (ret == ESP_ERR_WIFI_CONN) ret = ESP_OK;
    }
    if (ret == ESP_OK) {
        ret = esp_wifi_connect();
    }

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi连接启动失败: %s", esp_err_to_name(ret));
        wifi_status_update(request->request_id, WIFI_UI_ERROR, "连接请求失败");
    } else {
        EventBits_t bits = xEventGroupWaitBits(s_connect_events,
                                               WIFI_CONNECT_DONE_BIT | WIFI_DISCONNECT_BIT,
                                               pdTRUE,
                                               pdFALSE,
                                               pdMS_TO_TICKS(20000));
        if (bits & WIFI_CONNECT_DONE_BIT) {
            ESP_LOGI(TAG, "已连接到 %s", request->name);
            esp_err_t save_err = wifi_credentials_save(request->name, request->password);
            if (save_err == ESP_OK) {
                ESP_LOGI(TAG, "Wi-Fi凭据已保存到NVS");
                wifi_boot_status_update(WIFI_UI_SUCCESS, "连接成功");
            } else {
                ESP_LOGW(TAG, "保存Wi-Fi凭据失败: %s", esp_err_to_name(save_err));
            }
            wifi_status_update(request->request_id, WIFI_UI_SUCCESS, "连接成功");
        } else if (bits & WIFI_DISCONNECT_BIT) {
            ESP_LOGW(TAG, "连接 %s 被拒绝或失败", request->name);
            wifi_status_update(request->request_id, WIFI_UI_ERROR, "密码错误或无法连接");
        } else {
            ESP_LOGW(TAG, "连接 %s 超时", request->name);
            wifi_status_update(request->request_id, WIFI_UI_ERROR, "连接超时，请重试");
        }
    }

    if (ip_handler) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_handler);
    }
    if (wifi_handler) {
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, wifi_handler);
    }
    if (s_connect_events) {
        vEventGroupDelete(s_connect_events);
        s_connect_events = NULL;
    }
    volatile char *wipe = request->password;
    for (size_t i = 0; i < sizeof(request->password); i++) wipe[i] = 0;
    memset(request, 0, sizeof(*request));
    free(request);
    vTaskDelete(NULL);
}

static void wifi_ui_submit(uint32_t request_id,
                           const char *name,
                           const char *password,
                           void *user_data)
{
    (void)user_data;
    wifi_connect_request_t *request = calloc(1, sizeof(*request));
    if (!request) {
        wifi_status_update(request_id, WIFI_UI_ERROR, "内存不足");
        return;
    }
    request->request_id = request_id;
    snprintf(request->name, sizeof(request->name), "%s", name ? name : "");
    snprintf(request->password, sizeof(request->password), "%s", password ? password : "");

    if (xTaskCreate(wifi_connect_task,
                    "wifi_connect",
                    6144,
                    request,
                    5,
                    NULL) != pdPASS) {
        volatile char *wipe = request->password;
        for (size_t i = 0; i < sizeof(request->password); i++) wipe[i] = 0;
        free(request);
        wifi_status_update(request_id, WIFI_UI_ERROR, "无法启动连接任务");
    }
}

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

    ret = wifi_connect_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi初始化失败: %s", esp_err_to_name(ret));
        return ret;
    }
    if (!wifi_operation_lock(pdMS_TO_TICKS(30000))) {
        ESP_LOGW(TAG, "等待Wi-Fi状态机超时");
        return ESP_ERR_TIMEOUT;
    }
    s_wifi_scan_active = true;

    /* 初始化ap_info数组 */
    memset(ap_info, 0, sizeof(ap_info));

    /* 创建事件组 */
    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == NULL) 
	{
        ESP_LOGE(TAG, "创建事件组失败");
        s_wifi_scan_active = false;
        wifi_operation_unlock();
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
        s_wifi_scan_active = false;
        wifi_operation_unlock();
        return ret;
    }

    /* 结束当前连接尝试后再扫描，避免 STA 正在连接时触发 ESP_ERR_WIFI_STATE。 */
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(300));

    /* 设置WIFI为STA模式 */
    ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "设置STA模式失败: %s", esp_err_to_name(ret));
        goto scan_failed;
    }

    /* 启动WIFI */
    ret = esp_wifi_start();
    if (ret != ESP_OK && ret != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "启动WIFI状态: %s", esp_err_to_name(ret));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    vTaskDelay(pdMS_TO_TICKS(300));

    /* 开始扫描附近的WIFI */
    while (retry_count < MAX_RETRY_COUNT) 
	{
        ESP_LOGI(TAG, "开始WiFi扫描，尝试 %d/%d", retry_count + 1, MAX_RETRY_COUNT);
        
        xEventGroupClearBits(s_wifi_event_group, WIFI_SCAN_DONE_BIT);
        ret = esp_wifi_scan_start(NULL, false);
        if (ret != ESP_OK) 
		{
            ESP_LOGE(TAG, "扫描启动失败: %s", esp_err_to_name(ret));
            retry_count++;
            if (ret == ESP_ERR_WIFI_STATE) esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(500));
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
        goto scan_failed;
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
        s_wifi_scan_active = false;
        wifi_operation_unlock();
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

    char ssid[33] = {0};
    char password[65] = {0};
    if (wifi_credentials_load(ssid, sizeof(ssid),
                              password, sizeof(password)) == ESP_OK &&
        ssid[0] != '\0') {
        esp_wifi_connect();
    }
    for (size_t i = 0; i < sizeof(ssid); i++) ssid[i] = '\0';
    for (size_t i = 0; i < sizeof(password); i++) password[i] = '\0';
    s_wifi_scan_active = false;
    wifi_operation_unlock();
    return ESP_OK;

scan_failed:
    if (s_wifi_event_group) {
        vEventGroupDelete(s_wifi_event_group);
        s_wifi_event_group = NULL;
    }
    if (s_scan_handler) {
        esp_event_handler_instance_unregister(WIFI_EVENT, WIFI_EVENT_SCAN_DONE, s_scan_handler);
        s_scan_handler = NULL;
    }
    s_wifi_scan_active = false;
    wifi_operation_unlock();
    return ESP_FAIL;
}
