/* Official Xiaozhi cloud bootstrap and voice session adapter. */
#include "xiaozhi_voice.h"
#include "xiaozhi_audio.h"
#include "sdkconfig.h"
#include "esp_xiaozhi_chat.h"
#include "esp_xiaozhi_info.h"
#include "esp_xiaozhi_protocol.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "xiaozhi_voice"
#define CLOUD_OTA_URL "https://api.tenclass.net/xiaozhi/ota/"
#define MAX_OPUS 2048
#define MAX_INCOMING 4096
#define AUDIO_FRAME_MS 60
#define SPEECH_CONFIRM_FRAMES 3
#define RESPONSE_TIMEOUT_MS 15000
#ifndef CONFIG_XIAOZHI_VOICE_THRESHOLD
#define CONFIG_XIAOZHI_VOICE_THRESHOLD 450
#endif
#ifndef CONFIG_XIAOZHI_SILENCE_MS
#define CONFIG_XIAOZHI_SILENCE_MS 900
#endif
/* ESP-IDF task stack sizes are in bytes. Opus encoding can need about 40 KB
 * of stack, in addition to the session and network call frames. */
#define VOICE_TASK_STACK_BYTES (64 * 1024)

typedef enum { CMD_OPEN, CMD_START, CMD_STOP, CMD_CLOSE } command_t;
typedef enum { MSG_AUDIO, MSG_TTS_START, MSG_TTS_STOP, MSG_ERROR } message_kind_t;
typedef struct {
    message_kind_t kind;
    size_t length;
    int duration;
    uint8_t data[];
} message_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static xiaozhi_state_t s_state = XIAOZHI_READY;
static char s_code[32];
static xiaozhi_subtitles_t s_subtitles;
static bool s_overflow;
static TaskHandle_t s_task;
static QueueHandle_t s_commands, s_messages;
static StaticQueue_t s_cmd_storage, s_msg_storage;
static uint8_t s_cmd_bytes[8 * sizeof(command_t)], s_msg_bytes[64 * sizeof(message_t *)];

static bool audio_configured(void)
{
#if CONFIG_XIAOZHI_AUDIO_ENABLE
    return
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
    return state == XIAOZHI_READY && !audio_configured() ? XIAOZHI_NEEDS_CONFIG : state;
}

static void set_code(const char *code)
{
    portENTER_CRITICAL(&s_lock);
    snprintf(s_code, sizeof(s_code), "%s", code ? code : "");
    portEXIT_CRITICAL(&s_lock);
}

void xiaozhi_voice_activation_code(char *buffer, size_t size)
{
    if (!buffer || !size) return;
    portENTER_CRITICAL(&s_lock);
    snprintf(buffer, size, "%s", s_code);
    portEXIT_CRITICAL(&s_lock);
}

void xiaozhi_voice_subtitles(xiaozhi_subtitles_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    *out = s_subtitles;
    portEXIT_CRITICAL(&s_lock);
}

static void clear_subtitles(void)
{
    portENTER_CRITICAL(&s_lock);
    s_subtitles.user[0] = 0;
    s_subtitles.assistant[0] = 0;
    s_subtitles.revision++;
    portEXIT_CRITICAL(&s_lock);
}

/* Copy only complete UTF-8 characters into the bounded subtitle buffer. */
static void append_text(char *dest, size_t capacity, const char *text)
{
    size_t used = strlen(dest);
    size_t available = capacity - used - 1;
    size_t length = strnlen(text, available + 1);
    if (length > available) {
        length = available;
        while (length && ((unsigned char)text[length] & 0xc0) == 0x80) length--;
    }
    memcpy(dest + used, text, length);
    dest[used + length] = 0;
}

static void mark_overflow(void)
{
    portENTER_CRITICAL(&s_lock);
    s_overflow = true;
    portEXIT_CRITICAL(&s_lock);
}

static void enqueue_message(message_kind_t kind, const uint8_t *data, size_t length, int duration)
{
    if (length > MAX_INCOMING) { mark_overflow(); return; }
    message_t *msg = malloc(sizeof(*msg) + length);
    if (!msg) { mark_overflow(); return; }
    msg->kind = kind;
    msg->length = length;
    msg->duration = duration;
    if (length) memcpy(msg->data, data, length);
    if (xQueueSend(s_messages, &msg, 0) != pdTRUE) {
        free(msg);
        mark_overflow();
    }
}

static void packet_received(const esp_xiaozhi_chat_audio_t *packet, void *ctx)
{
    (void)ctx;
    if (packet && packet->payload && packet->payload_size) {
        enqueue_message(MSG_AUDIO, packet->payload, packet->payload_size, packet->frame_duration);
    }
}

static void chat_event(esp_xiaozhi_chat_event_t event, void *data, void *ctx)
{
    (void)ctx;
    if (event == ESP_XIAOZHI_CHAT_EVENT_CHAT_TEXT && data) {
        const esp_xiaozhi_chat_text_data_t *text = data;
        if (!text->text || !text->text[0]) return;
        portENTER_CRITICAL(&s_lock);
        if (text->role == ESP_XIAOZHI_CHAT_TEXT_ROLE_USER) {
            s_subtitles.user[0] = 0;
            s_subtitles.assistant[0] = 0;
            append_text(s_subtitles.user, sizeof(s_subtitles.user), text->text);
        } else if (text->role == ESP_XIAOZHI_CHAT_TEXT_ROLE_ASSISTANT) {
            append_text(s_subtitles.assistant, sizeof(s_subtitles.assistant), text->text);
        }
        s_subtitles.revision++;
        portEXIT_CRITICAL(&s_lock);
    } else if (event == ESP_XIAOZHI_CHAT_EVENT_CHAT_ERROR) {
        enqueue_message(MSG_ERROR, NULL, 0, 0);
    } else if (event == ESP_XIAOZHI_CHAT_EVENT_CHAT_TTS_STATE && data) {
        const esp_xiaozhi_chat_tts_state_t *tts = data;
        if (tts->state == ESP_XIAOZHI_CHAT_TTS_STATE_START) enqueue_message(MSG_TTS_START, NULL, 0, 0);
        if (tts->state == ESP_XIAOZHI_CHAT_TTS_STATE_STOP) enqueue_message(MSG_TTS_STOP, NULL, 0, 0);
    }
}

static void clear_messages(void)
{
    message_t *msg;
    while (xQueueReceive(s_messages, &msg, 0) == pdTRUE) free(msg);
    portENTER_CRITICAL(&s_lock);
    s_overflow = false;
    portEXIT_CRITICAL(&s_lock);
}

/* Wait between activation checks while allowing the user to leave the page. */
static bool wait_or_close(uint32_t delay_ms)
{
    TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(delay_ms);
    command_t cmd;
    while ((int32_t)(end - xTaskGetTickCount()) > 0) {
        TickType_t remaining = end - xTaskGetTickCount();
        if (xQueueReceive(s_commands, &cmd, remaining) != pdTRUE) break;
        if (cmd == CMD_CLOSE) return true;
    }
    return false;
}

static const esp_xiaozhi_chat_bootstrap_config_t s_bootstrap = {
    .url = CLOUD_OTA_URL,
    .language = "zh-CN"
};

static bool prepare_cloud(bool *cancelled, bool *mqtt, bool *websocket)
{
    const esp_xiaozhi_protocol_capabilities_t capabilities = {0};
    esp_xiaozhi_protocol_set_capabilities(&capabilities);
    set_state(XIAOZHI_CONNECTING);
    for (;;) {
        if (wait_or_close(1)) { *cancelled = true; return false; }
        esp_xiaozhi_chat_info_t info = {0};
        esp_err_t err = esp_xiaozhi_chat_get_info_with_config(&info, &s_bootstrap);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Cloud bootstrap failed: %s", esp_err_to_name(err));
            esp_xiaozhi_chat_free_info(&info);
            set_code("");
            set_state(XIAOZHI_NETWORK_ERROR);
            return false;
        }
        if (info.has_activation_code && info.activation_code && info.activation_code[0]) {
            set_code(info.activation_code);
            set_state(XIAOZHI_ACTIVATING);
            if (info.has_activation_challenge) {
                err = esp_xiaozhi_chat_activate(&info, &s_bootstrap);
            } else {
                err = ESP_ERR_TIMEOUT;
            }
            esp_xiaozhi_chat_free_info(&info);
            if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {
                ESP_LOGW(TAG, "Cloud activation check failed: %s", esp_err_to_name(err));
                set_state(XIAOZHI_NETWORK_ERROR);
                return false;
            }
            if (wait_or_close(err == ESP_OK ? 1000 : 10000)) {
                *cancelled = true;
                return false;
            }
            continue;
        }
        *mqtt = info.has_mqtt_config;
        *websocket = info.has_websocket_config;
        esp_xiaozhi_chat_free_info(&info);
        set_code("");
        if (!*mqtt && !*websocket) {
            ESP_LOGW(TAG, "Cloud returned no conversation transport");
            set_state(XIAOZHI_NETWORK_ERROR);
            return false;
        }
        set_state(XIAOZHI_READY);
        return true;
    }
}

static xiaozhi_state_t run_session(bool mqtt, bool websocket, bool *cancelled)
{
    esp_xiaozhi_chat_handle_t chat = 0;
    xiaozhi_state_t result = XIAOZHI_NETWORK_ERROR;
    clear_messages();
    clear_subtitles();
    if (xiaozhi_audio_open() != ESP_OK) return XIAOZHI_AUDIO_ERROR;
    esp_xiaozhi_chat_config_t config = {
        .audio_type = ESP_XIAOZHI_CHAT_AUDIO_TYPE_OPUS,
        .packet_callback = packet_received,
        .event_callback = chat_event,
        .has_mqtt_config = mqtt,
        .has_websocket_config = websocket
    };
    esp_xiaozhi_chat_audio_t audio = {
        .format = "opus", .sample_rate = 16000, .channels = 1, .frame_duration = 60
    };
    if (esp_xiaozhi_chat_init(&config, &chat) != ESP_OK ||
        esp_xiaozhi_chat_start(chat) != ESP_OK ||
        esp_xiaozhi_chat_open_audio_channel(chat, &audio, NULL, 0) != ESP_OK) goto done;

    esp_xiaozhi_chat_audio_t params = {0};
    if (esp_xiaozhi_chat_get_audio_params(chat, &params) != ESP_OK ||
        (params.format && strcmp(params.format, "opus") != 0) || params.channels != 1) {
        ESP_LOGW(TAG, "Unsupported cloud audio format");
        goto done;
    }
    if (esp_xiaozhi_chat_send_start_listening(chat, ESP_XIAOZHI_CHAT_LISTENING_MODE_AUTO) != ESP_OK) goto done;
    xiaozhi_state_t mode = XIAOZHI_LISTENING;
    unsigned speech_frames = 0, silence_ms = 0;
    bool speech_detected = false;
    TickType_t waiting_since = 0;
    set_state(mode);
    for (;;) {
        command_t cmd;
        while (xQueueReceive(s_commands, &cmd, 0) == pdTRUE) {
            if (cmd == CMD_CLOSE) { *cancelled = true; goto done; }
            if (cmd == CMD_STOP && mode == XIAOZHI_LISTENING) {
                if (esp_xiaozhi_chat_send_stop_listening(chat) != ESP_OK) goto done;
                mode = XIAOZHI_WAITING;
                waiting_since = xTaskGetTickCount();
                set_state(mode);
            } else if (cmd == CMD_START && mode != XIAOZHI_LISTENING) {
                clear_subtitles();
                if (mode == XIAOZHI_SPEAKING || mode == XIAOZHI_WAITING) {
                    if (esp_xiaozhi_chat_send_abort_speaking(chat, ESP_XIAOZHI_CHAT_ABORT_SPEAKING_REASON_STOP_LISTENING) != ESP_OK) goto done;
                }
                if (esp_xiaozhi_chat_send_start_listening(chat, ESP_XIAOZHI_CHAT_LISTENING_MODE_AUTO) != ESP_OK) goto done;
                speech_frames = silence_ms = 0;
                speech_detected = false;
                mode = XIAOZHI_LISTENING;
                set_state(mode);
            }
        }
        portENTER_CRITICAL(&s_lock);
        bool overflow = s_overflow;
        portEXIT_CRITICAL(&s_lock);
        if (overflow || !esp_xiaozhi_chat_is_audio_channel_opened(chat)) goto done;
        message_t *msg;
        while (xQueueReceive(s_messages, &msg, 0) == pdTRUE) {
            bool failed = false;
            if (msg->kind == MSG_ERROR) failed = true;
            else if (msg->kind == MSG_TTS_START && (mode == XIAOZHI_WAITING || mode == XIAOZHI_LISTENING)) {
                mode = XIAOZHI_SPEAKING;
                set_state(mode);
            } else if (msg->kind == MSG_TTS_STOP && mode == XIAOZHI_SPEAKING) {
                xiaozhi_audio_flush_capture();
                if (esp_xiaozhi_chat_send_start_listening(chat, ESP_XIAOZHI_CHAT_LISTENING_MODE_AUTO) != ESP_OK) {
                    free(msg);
                    goto done;
                }
                speech_frames = silence_ms = 0;
                speech_detected = false;
                mode = XIAOZHI_LISTENING;
                set_state(mode);
            } else if (msg->kind == MSG_AUDIO && mode == XIAOZHI_SPEAKING) {
                if (xiaozhi_audio_play(msg->data, msg->length, msg->duration ? msg->duration : params.frame_duration) != ESP_OK) {
                    result = XIAOZHI_AUDIO_ERROR;
                    failed = true;
                }
            }
            free(msg);
            if (failed) goto done;
            if (uxQueueMessagesWaiting(s_commands)) break;
        }
        if (mode == XIAOZHI_LISTENING) {
            uint8_t packet[MAX_OPUS];
            size_t length = 0;
            unsigned level = 0;
            if (xiaozhi_audio_capture(packet, sizeof(packet), &length, &level) != ESP_OK) {
                result = XIAOZHI_AUDIO_ERROR;
                goto done;
            }
            static bool stack_reported;
            if (!stack_reported) {
                ESP_LOGI(TAG, "Voice task minimum free stack: %u bytes",
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
                stack_reported = true;
            }
            if (!uxQueueMessagesWaiting(s_commands) &&
                esp_xiaozhi_chat_send_audio_data(chat, (const char *)packet, length) != ESP_OK) goto done;
            if (level >= CONFIG_XIAOZHI_VOICE_THRESHOLD) {
                if (!speech_detected && ++speech_frames >= SPEECH_CONFIRM_FRAMES) {
                    speech_detected = true;
                    clear_subtitles();
                }
                silence_ms = 0;
            } else if (speech_detected) {
                silence_ms += AUDIO_FRAME_MS;
                if (silence_ms >= CONFIG_XIAOZHI_SILENCE_MS) {
                    if (esp_xiaozhi_chat_send_stop_listening(chat) != ESP_OK) goto done;
                    mode = XIAOZHI_WAITING;
                    waiting_since = xTaskGetTickCount();
                    set_state(mode);
                }
            } else {
                speech_frames = 0;
            }
        } else {
            if (mode == XIAOZHI_WAITING &&
                xTaskGetTickCount() - waiting_since >= pdMS_TO_TICKS(RESPONSE_TIMEOUT_MS)) {
                if (esp_xiaozhi_chat_send_start_listening(chat, ESP_XIAOZHI_CHAT_LISTENING_MODE_AUTO) != ESP_OK) goto done;
                speech_frames = silence_ms = 0;
                speech_detected = false;
                mode = XIAOZHI_LISTENING;
                set_state(mode);
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
done:
    if (chat) {
        /* Deinit stops the runtime. Keep the handle until its workers have stopped. */
        esp_err_t err;
        while ((err = esp_xiaozhi_chat_deinit(chat)) != ESP_OK) {
            ESP_LOGW(TAG, "Waiting for cloud session cleanup: %s", esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    clear_messages();
    xiaozhi_audio_close();
    if (!*cancelled) ESP_LOGW(TAG, "Voice session ended (%d)", result);
    return result;
}

static void voice_task(void *arg)
{
    (void)arg;
    bool ready = false, mqtt = false, websocket = false;
    command_t cmd;
    for (;;) {
        if (xQueueReceive(s_commands, &cmd, portMAX_DELAY) != pdTRUE) continue;
        if (cmd == CMD_CLOSE) {
            ready = false;
            set_code("");
            set_state(XIAOZHI_READY);
            continue;
        }
        if (cmd != CMD_OPEN && cmd != CMD_START) continue;
        bool cancelled = false;
        if (!ready) ready = prepare_cloud(&cancelled, &mqtt, &websocket);
        if (cancelled) {
            set_code("");
            set_state(XIAOZHI_READY);
            continue;
        }
        if (ready && audio_configured()) {
            set_state(XIAOZHI_CONNECTING);
            xiaozhi_state_t result = run_session(mqtt, websocket, &cancelled);
            ready = false;
            set_state(cancelled ? XIAOZHI_READY : result);
        }
    }
}

static void send_command(command_t cmd)
{
    /* UI calls are serialized by LVGL. */
    if (!s_task) {
        s_commands = xQueueCreateStatic(8, sizeof(command_t), s_cmd_bytes, &s_cmd_storage);
        s_messages = xQueueCreateStatic(64, sizeof(message_t *), s_msg_bytes, &s_msg_storage);
        if (!s_commands || !s_messages ||
            xTaskCreate(voice_task, "xiaozhi_voice", VOICE_TASK_STACK_BYTES, NULL, 5, &s_task) != pdPASS) {
            ESP_LOGE(TAG, "Unable to allocate voice task stack (%u bytes)", (unsigned)VOICE_TASK_STACK_BYTES);
            set_state(XIAOZHI_MEMORY_ERROR);
            return;
        }
    }
    if (xQueueSend(s_commands, &cmd, 0) == pdTRUE && (cmd == CMD_OPEN || cmd == CMD_START)) {
        set_state(XIAOZHI_CONNECTING);
    }
}

void xiaozhi_voice_open(void) { send_command(CMD_OPEN); }
void xiaozhi_voice_start(void) { if (audio_configured()) send_command(CMD_START); }
void xiaozhi_voice_stop(void) { if (s_commands) send_command(CMD_STOP); }
void xiaozhi_voice_close(void) { if (s_commands) send_command(CMD_CLOSE); }
