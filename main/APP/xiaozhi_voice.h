#pragma once

#include <stddef.h>
#include <stdint.h>

typedef enum {
    XIAOZHI_READY,
    XIAOZHI_NEEDS_CONFIG,
    XIAOZHI_CONNECTING,
    XIAOZHI_ACTIVATING,
    XIAOZHI_LISTENING,
    XIAOZHI_WAITING,
    XIAOZHI_SPEAKING,
    XIAOZHI_NETWORK_ERROR,
    XIAOZHI_AUDIO_ERROR,
    XIAOZHI_MEMORY_ERROR
} xiaozhi_state_t;

xiaozhi_state_t xiaozhi_voice_state(void);
void xiaozhi_voice_activation_code(char *buffer, size_t size);
typedef struct {
    char user[512];
    char assistant[1536];
    uint32_t revision;
} xiaozhi_subtitles_t;
void xiaozhi_voice_subtitles(xiaozhi_subtitles_t *out);
void xiaozhi_voice_open(void);
void xiaozhi_voice_start(void);
void xiaozhi_voice_stop(void);
void xiaozhi_voice_close(void);
