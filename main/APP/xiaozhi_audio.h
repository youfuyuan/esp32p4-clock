#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t xiaozhi_audio_open(void);
void xiaozhi_audio_close(void);
esp_err_t xiaozhi_audio_capture(uint8_t *packet, size_t capacity, size_t *length, unsigned *level);
void xiaozhi_audio_flush_capture(void);
esp_err_t xiaozhi_audio_play(const uint8_t *packet, size_t length, int duration_ms);
