/* XiaoZhi WebSocket v1 session adapter.
 * Message flow follows 78/xiaozhi-esp32 main/protocols/{protocol,websocket_protocol}.cc.
 * Upstream license is in third_party/xiaozhi/LICENSE.
 */
#include "xiaozhi_voice.h"
#include "xiaozhi_audio.h"
#include "sdkconfig.h"
#include "esp_websocket_client.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/event_groups.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "xiaozhi_voice"
#define MAX_MESSAGE 8192
#define MAX_OPUS 2048
#define WS_CONNECTED BIT0
#define WS_DISCONNECTED BIT1
#define WS_OVERFLOW BIT2

typedef enum { CMD_START, CMD_STOP, CMD_CLOSE } command_t;
typedef struct { size_t len; bool binary; uint8_t data[]; } message_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static xiaozhi_state_t s_state = XIAOZHI_READY;
static TaskHandle_t s_task;
static StaticQueue_t s_cmd_storage, s_msg_storage;
static uint8_t s_cmd_bytes[8 * sizeof(command_t)], s_msg_bytes[64 * sizeof(message_t *)];
static QueueHandle_t s_commands, s_messages;
static StaticEventGroup_t s_events_storage;
static EventGroupHandle_t s_events;
/* Only the WebSocket event task accesses the assembly buffer. */
static uint8_t s_frame[MAX_MESSAGE];
static size_t s_frame_len;
static int s_frame_type;
static bool s_frame_bad;

static bool configured(void)
{
#if CONFIG_XIAOZHI_AUDIO_ENABLE
    return CONFIG_XIAOZHI_SERVER_URL[0] &&
#if CONFIG_XIAOZHI_ES8311
        CONFIG_XIAOZHI_I2S_MCLK >= 0 &&
#endif
        CONFIG_XIAOZHI_I2S_BCLK >= 0 && CONFIG_XIAOZHI_I2S_WS >= 0 &&
        CONFIG_XIAOZHI_I2S_DIN >= 0 && CONFIG_XIAOZHI_I2S_DOUT >= 0;
#else
    return false;
#endif
}

static void set_state(xiaozhi_state_t state)
{
    portENTER_CRITICAL(&s_lock);
    s_state = state;
    portEXIT_CRITICAL(&s_lock);
}

xiaozhi_state_t xiaozhi_voice_state(void)
{
    portENTER_CRITICAL(&s_lock);
    xiaozhi_state_t state = s_state;
    portEXIT_CRITICAL(&s_lock);
    return state == XIAOZHI_READY && !configured() ? XIAOZHI_NEEDS_CONFIG : state;
}

static void websocket_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == WEBSOCKET_EVENT_CONNECTED) {
        xEventGroupSetBits(s_events, WS_CONNECTED);
    } else if (id == WEBSOCKET_EVENT_DISCONNECTED || id == WEBSOCKET_EVENT_CLOSED ||
               id == WEBSOCKET_EVENT_ERROR) {
        xEventGroupSetBits(s_events, WS_DISCONNECTED);
    } else if (id == WEBSOCKET_EVENT_DATA) {
        const esp_websocket_event_data_t *event = data;
        if (event->op_code == 1 || event->op_code == 2) {
            if (event->payload_offset == 0) {
                s_frame_type = event->op_code;
                s_frame_len = 0;
                s_frame_bad = false;
            }
        } else if (event->op_code != 0) {
            return;
        }
        if (!s_frame_type || event->data_len < 0 || event->payload_len < 0 ||
            s_frame_len + (size_t)event->data_len > sizeof(s_frame)) {
            s_frame_bad = true;
        }
        if (!s_frame_bad && event->data_len) {
            memcpy(s_frame + s_frame_len, event->data_ptr, event->data_len);
            s_frame_len += event->data_len;
        }
        if (event->fin && event->payload_offset + event->data_len >= event->payload_len) {
            if (!s_frame_bad && s_frame_len) {
                message_t *msg = malloc(sizeof(*msg) + s_frame_len + 1);
                if (msg) {
                    msg->len = s_frame_len;
                    msg->binary = s_frame_type == 2;
                    memcpy(msg->data, s_frame, s_frame_len);
                    msg->data[s_frame_len] = 0;
                    if (xQueueSend(s_messages, &msg, 0) != pdTRUE) {
                        free(msg);
                        xEventGroupSetBits(s_events, WS_OVERFLOW);
                    }
                } else {
                    xEventGroupSetBits(s_events, WS_OVERFLOW);
                }
            } else if (s_frame_bad) {
                xEventGroupSetBits(s_events, WS_OVERFLOW);
            }
            s_frame_type = 0;
        }
    }
}

static void clear_messages(void)
{
    message_t *msg;
    while (xQueueReceive(s_messages, &msg, 0) == pdTRUE) free(msg);
}

static bool send_json(esp_websocket_client_handle_t ws, cJSON *root)
{
    if (!root) return false;
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return false;
    int len = strlen(json);
    bool ok = esp_websocket_client_send_text(ws, json, len, pdMS_TO_TICKS(3000)) == len;
    cJSON_free(json);
    return ok;
}

static bool send_control(esp_websocket_client_handle_t ws, const char *session,
                         const char *type, const char *state)
{
    cJSON *root = cJSON_CreateObject();
    if (!root) return false;
    cJSON_AddStringToObject(root, "session_id", session);
    cJSON_AddStringToObject(root, "type", type);
    if (state) cJSON_AddStringToObject(root, "state", state);
    if (state && strcmp(state, "start") == 0) cJSON_AddStringToObject(root, "mode", "manual");
    return send_json(ws, root);
}

static bool json_is(const cJSON *root, const char *key, const char *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    return cJSON_IsString(item) && strcmp(item->valuestring, value) == 0;
}

static bool close_requested(void)
{
    command_t cmd;
    bool close = false;
    while (xQueueReceive(s_commands, &cmd, 0) == pdTRUE) {
        if (cmd == CMD_CLOSE) close = true;
    }
    return close;
}

static xiaozhi_state_t run_session(void)
{
    xiaozhi_state_t result = XIAOZHI_NETWORK_ERROR;
    esp_websocket_client_handle_t ws = NULL;
    bool started = false, cancelled = false;
    char session[128] = {0};
    char headers[1024];
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) goto done;
    char device[18], client[37];
    snprintf(device, sizeof(device), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(client, sizeof(client), "00000000-0000-4000-8000-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    int n = snprintf(headers, sizeof(headers),
        "Protocol-Version: 1\r\nDevice-Id: %s\r\nClient-Id: %s\r\n", device, client);
    if (CONFIG_XIAOZHI_SERVER_TOKEN[0] && n > 0 && n < sizeof(headers)) {
        n += snprintf(headers + n, sizeof(headers) - n, "Authorization: Bearer %s\r\n",
                      CONFIG_XIAOZHI_SERVER_TOKEN);
    }
    if (n < 0 || n >= sizeof(headers)) goto done;
    if (xiaozhi_audio_open() != ESP_OK) {
        result = XIAOZHI_AUDIO_ERROR;
        goto done;
    }
    clear_messages();
    xEventGroupClearBits(s_events, WS_CONNECTED | WS_DISCONNECTED | WS_OVERFLOW);
    s_frame_type = 0;
    esp_websocket_client_config_t cfg = {
        .uri = CONFIG_XIAOZHI_SERVER_URL, .headers = headers,
        .disable_auto_reconnect = true, .network_timeout_ms = 10000,
        .buffer_size = 2048, .task_stack = 6144,
        .crt_bundle_attach = esp_crt_bundle_attach
    };
    ws = esp_websocket_client_init(&cfg);
    if (!ws || esp_websocket_register_events(ws, WEBSOCKET_EVENT_ANY, websocket_event, NULL) != ESP_OK ||
        esp_websocket_client_start(ws) != ESP_OK) goto done;
    started = true;
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(15000);
    bool hello_sent = false, hello_received = false;
    int duration = 60;
    while ((int32_t)(deadline - xTaskGetTickCount()) > 0) {
        if (close_requested()) { cancelled = true; goto done; }
        EventBits_t bits = xEventGroupGetBits(s_events);
        if (bits & (WS_DISCONNECTED | WS_OVERFLOW)) goto done;
        if ((bits & WS_CONNECTED) && !hello_sent) {
            const char *hello = "{\"type\":\"hello\",\"version\":1,\"transport\":\"websocket\","
                "\"audio_params\":{\"format\":\"opus\",\"sample_rate\":16000,\"channels\":1,\"frame_duration\":60}}";
            int len = strlen(hello);
            if (esp_websocket_client_send_text(ws, hello, len, pdMS_TO_TICKS(3000)) != len) goto done;
            hello_sent = true;
        }
        message_t *msg;
        if (xQueueReceive(s_messages, &msg, pdMS_TO_TICKS(50)) == pdTRUE) {
            cJSON *root = msg->binary ? NULL : cJSON_Parse((const char *)msg->data);
            if (hello_sent && json_is(root, "type", "hello") && json_is(root, "transport", "websocket")) {
                const cJSON *sid = cJSON_GetObjectItemCaseSensitive(root, "session_id");
                if (cJSON_IsString(sid)) snprintf(session, sizeof(session), "%s", sid->valuestring);
                const cJSON *params = cJSON_GetObjectItemCaseSensitive(root, "audio_params");
                const cJSON *dur = cJSON_GetObjectItemCaseSensitive(params, "frame_duration");
                if (cJSON_IsNumber(dur)) duration = dur->valueint;
                if (duration != 20 && duration != 40 && duration != 60 &&
                    duration != 80 && duration != 100 && duration != 120) {
                    cJSON_Delete(root);
                    free(msg);
                    goto done;
                }
                hello_received = true;
            }
            cJSON_Delete(root);
            free(msg);
            if (hello_received) break;
        }
    }
    if (!hello_received || !send_control(ws, session, "listen", "start")) goto done;
    xiaozhi_state_t mode = XIAOZHI_LISTENING;
    set_state(mode);
    for (;;) {
        if (xEventGroupGetBits(s_events) & (WS_DISCONNECTED | WS_OVERFLOW)) goto done;
        command_t cmd;
        while (xQueueReceive(s_commands, &cmd, 0) == pdTRUE) {
            if (cmd == CMD_CLOSE) { cancelled = true; goto done; }
            if (cmd == CMD_STOP && mode == XIAOZHI_LISTENING) {
                if (!send_control(ws, session, "listen", "stop")) goto done;
                mode = XIAOZHI_WAITING;
                set_state(mode);
            } else if (cmd == CMD_START && mode != XIAOZHI_LISTENING) {
                if (mode == XIAOZHI_SPEAKING || mode == XIAOZHI_WAITING) {
                    if (!send_control(ws, session, "abort", NULL)) goto done;
                }
                if (!send_control(ws, session, "listen", "start")) goto done;
                mode = XIAOZHI_LISTENING;
                set_state(mode);
            }
        }
        message_t *msg;
        while (xQueueReceive(s_messages, &msg, 0) == pdTRUE) {
            if (msg->binary) {
                if (mode == XIAOZHI_SPEAKING && xiaozhi_audio_play(msg->data, msg->len, duration) != ESP_OK) {
                    free(msg);
                    result = XIAOZHI_AUDIO_ERROR;
                    goto done;
                }
            } else {
                cJSON *root = cJSON_Parse((const char *)msg->data);
                if (json_is(root, "type", "tts")) {
                    if (json_is(root, "state", "start") && mode == XIAOZHI_WAITING) mode = XIAOZHI_SPEAKING;
                    else if (json_is(root, "state", "stop") && mode == XIAOZHI_SPEAKING) mode = XIAOZHI_READY;
                    set_state(mode);
                }
                cJSON_Delete(root);
            }
            free(msg);
            if (uxQueueMessagesWaiting(s_commands)) break;
        }
        if (mode == XIAOZHI_LISTENING) {
            uint8_t packet[MAX_OPUS];
            size_t len = 0;
            if (xiaozhi_audio_capture(packet, sizeof(packet), &len) != ESP_OK) {
                result = XIAOZHI_AUDIO_ERROR;
                goto done;
            }
            if (!uxQueueMessagesWaiting(s_commands) &&
                esp_websocket_client_send_bin(ws, (const char *)packet, len, pdMS_TO_TICKS(3000)) != len) goto done;
        } else {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
done:
    if (ws) {
        if (started) esp_websocket_client_stop(ws);
        esp_websocket_client_destroy(ws);
    }
    clear_messages();
    xiaozhi_audio_close();
    if (!cancelled) ESP_LOGW(TAG, "Voice session ended (%d)", result);
    return cancelled ? XIAOZHI_READY : result;
}

static void voice_task(void *arg)
{
    (void)arg;
    command_t cmd;
    for (;;) {
        if (xQueueReceive(s_commands, &cmd, portMAX_DELAY) == pdTRUE && cmd == CMD_START) {
            set_state(XIAOZHI_CONNECTING);
            set_state(run_session());
        }
    }
}

void xiaozhi_voice_start(void)
{
    if (!configured()) return;
    /* Called from the LVGL task. Creation is therefore serialized with UI requests. */
    if (!s_task) {
        s_commands = xQueueCreateStatic(8, sizeof(command_t), s_cmd_bytes, &s_cmd_storage);
        s_messages = xQueueCreateStatic(64, sizeof(message_t *), s_msg_bytes, &s_msg_storage);
        s_events = xEventGroupCreateStatic(&s_events_storage);
        if (!s_commands || !s_messages || !s_events ||
            xTaskCreate(voice_task, "xiaozhi_voice", 12288, NULL, 5, &s_task) != pdPASS) {
            set_state(XIAOZHI_AUDIO_ERROR);
            return;
        }
    }
    command_t cmd = CMD_START;
    if (xQueueSend(s_commands, &cmd, 0) == pdTRUE) set_state(XIAOZHI_CONNECTING);
}

void xiaozhi_voice_stop(void)
{
    command_t cmd = CMD_STOP;
    if (s_commands) xQueueSend(s_commands, &cmd, 0);
}

void xiaozhi_voice_close(void)
{
    command_t cmd = CMD_CLOSE;
    if (s_commands) xQueueSend(s_commands, &cmd, 0);
}
