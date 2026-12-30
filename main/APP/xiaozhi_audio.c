/* I2S adapter and Opus frames for the XiaoZhi voice session.
 * Opus configuration follows 78/xiaozhi-esp32 main/audio/audio_service.h.
 * Upstream license is in third_party/xiaozhi/LICENSE.
 */
#include "xiaozhi_audio.h"
#include "sdkconfig.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_opus_enc.h"
#include "esp_opus_dec.h"
#include <stdbool.h>
#include <string.h>
#if CONFIG_XIAOZHI_ES8311
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "myiic.h"
#endif

#define TAG "xiaozhi_audio"
#define SAMPLE_RATE 16000
#define CAPTURE_SAMPLES 960
#define MAX_PLAY_SAMPLES 1920

#if CONFIG_XIAOZHI_AUDIO_ENABLE
#if !defined(CONFIG_ESP32P4_REV_MIN_FULL) || CONFIG_ESP32P4_REV_MIN_FULL < 300
#error "XiaoZhi Opus audio requires ESP32-P4 revision 3.0 or later"
#endif
static i2s_chan_handle_t s_tx, s_rx;
static void *s_encoder, *s_decoder;
static int s_duration;
static int16_t s_pcm[MAX_PLAY_SAMPLES];
#if CONFIG_XIAOZHI_ES8311
static const audio_codec_if_t *s_codec;
static const audio_codec_ctrl_if_t *s_ctrl;
static const audio_codec_gpio_if_t *s_gpio;
#if CONFIG_XIAOZHI_ES8311_DEDICATED_I2C
static i2c_master_bus_handle_t s_codec_bus;
#endif

static esp_err_t es8311_open(void)
{
    i2c_master_bus_handle_t codec_bus;
    int codec_port;
#if CONFIG_XIAOZHI_ES8311_DEDICATED_I2C
    i2c_master_bus_config_t bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_1,
        .sda_io_num = CONFIG_XIAOZHI_ES8311_SDA,
        .scl_io_num = CONFIG_XIAOZHI_ES8311_SCL,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true
    };
    if (i2c_new_master_bus(&bus_config, &s_codec_bus) != ESP_OK) return ESP_FAIL;
    codec_bus = s_codec_bus;
    codec_port = I2C_NUM_1;
#else
    if (!bus_handle && myiic_init() != ESP_OK) return ESP_FAIL;
    codec_bus = bus_handle;
    codec_port = IIC_NUM_PORT;
#endif
    audio_codec_i2c_cfg_t i2c = {
        .port = codec_port, .addr = CONFIG_XIAOZHI_ES8311_ADDR << 1,
        .bus_handle = codec_bus
    };
    s_ctrl = audio_codec_new_i2c_ctrl(&i2c);
    s_gpio = audio_codec_new_gpio();
    if (!s_ctrl || !s_gpio) return ESP_FAIL;
    es8311_codec_cfg_t cfg = {
        .ctrl_if = s_ctrl, .gpio_if = s_gpio, .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin = CONFIG_XIAOZHI_PA_GPIO,
#ifdef CONFIG_XIAOZHI_PA_ACTIVE_LOW
        .pa_reverted = true,
#endif
        .use_mclk = true, .no_dac_ref = true,
        .hw_gain = { .pa_voltage = 5.0, .codec_dac_voltage = 3.3 }
    };
    s_codec = es8311_codec_new(&cfg);
    if (!s_codec) return ESP_FAIL;
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16, .channel = 1, .sample_rate = SAMPLE_RATE
    };
    if (s_codec->set_fs(s_codec, &fs) != 0 || s_codec->enable(s_codec, true) != 0 ||
        s_codec->set_vol(s_codec, -12.0f) != 0 || s_codec->set_mic_gain(s_codec, 24.0f) != 0) return ESP_FAIL;
    return ESP_OK;
}

static void es8311_close(void)
{
    if (s_codec) {
        s_codec->enable(s_codec, false);
        audio_codec_delete_codec_if(s_codec);
        s_codec = NULL;
    }
    if (s_ctrl) { audio_codec_delete_ctrl_if(s_ctrl); s_ctrl = NULL; }
    if (s_gpio) { audio_codec_delete_gpio_if(s_gpio); s_gpio = NULL; }
#if CONFIG_XIAOZHI_ES8311_DEDICATED_I2C
    if (s_codec_bus) {
        i2c_del_master_bus(s_codec_bus);
        s_codec_bus = NULL;
    }
#endif
}
#endif
#if CONFIG_XIAOZHI_I2S_32BIT
static int32_t s_slots[MAX_PLAY_SAMPLES * 2];
#else
static int16_t s_slots[MAX_PLAY_SAMPLES * 2];
#endif

static esp_err_t decoder_open(int duration)
{
    if (s_decoder && duration == s_duration) return ESP_OK;
    if (s_decoder) esp_opus_dec_close(s_decoder);
    s_decoder = NULL;
    s_duration = 0;
    esp_opus_dec_frame_duration_t frame;
    switch (duration) {
    case 20: frame = ESP_OPUS_DEC_FRAME_DURATION_20_MS; break;
    case 40: frame = ESP_OPUS_DEC_FRAME_DURATION_40_MS; break;
    case 60: frame = ESP_OPUS_DEC_FRAME_DURATION_60_MS; break;
    case 80: frame = ESP_OPUS_DEC_FRAME_DURATION_80_MS; break;
    case 100: frame = ESP_OPUS_DEC_FRAME_DURATION_100_MS; break;
    case 120: frame = ESP_OPUS_DEC_FRAME_DURATION_120_MS; break;
    default: return ESP_ERR_INVALID_ARG;
    }
    esp_opus_dec_cfg_t cfg = {
        .sample_rate = SAMPLE_RATE, .channel = ESP_AUDIO_MONO,
        .frame_duration = frame, .self_delimited = false, .enable_plc = false
    };
    if (esp_opus_dec_open(&cfg, sizeof(cfg), &s_decoder) != ESP_AUDIO_ERR_OK) return ESP_FAIL;
    s_duration = duration;
    return ESP_OK;
}

void xiaozhi_audio_close(void)
{
#if CONFIG_XIAOZHI_ES8311
    es8311_close();
#endif
    if (s_rx) { i2s_channel_disable(s_rx); i2s_del_channel(s_rx); s_rx = NULL; }
    if (s_tx) { i2s_channel_disable(s_tx); i2s_del_channel(s_tx); s_tx = NULL; }
    if (s_encoder) { esp_opus_enc_close(s_encoder); s_encoder = NULL; }
    if (s_decoder) { esp_opus_dec_close(s_decoder); s_decoder = NULL; }
    s_duration = 0;
}

esp_err_t xiaozhi_audio_open(void)
{
    if (s_rx && s_tx && s_encoder) return ESP_OK;
    if (CONFIG_XIAOZHI_I2S_BCLK < 0 || CONFIG_XIAOZHI_I2S_WS < 0 ||
        CONFIG_XIAOZHI_I2S_DIN < 0 || CONFIG_XIAOZHI_I2S_DOUT < 0) return ESP_ERR_INVALID_ARG;
#if CONFIG_XIAOZHI_ES8311
    if (CONFIG_XIAOZHI_I2S_MCLK < 0) return ESP_ERR_INVALID_ARG;
#endif
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    esp_err_t err = i2s_new_channel(&channel, &s_tx, &s_rx);
    if (err != ESP_OK) goto fail;
    i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
#if CONFIG_XIAOZHI_I2S_32BIT
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
#else
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
#endif
        .gpio_cfg = {
            .mclk = CONFIG_XIAOZHI_I2S_MCLK,
            .bclk = CONFIG_XIAOZHI_I2S_BCLK,
            .ws = CONFIG_XIAOZHI_I2S_WS,
            .dout = CONFIG_XIAOZHI_I2S_DOUT,
            .din = CONFIG_XIAOZHI_I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false }
        }
    };
    if ((err = i2s_channel_init_std_mode(s_tx, &config)) != ESP_OK ||
        (err = i2s_channel_init_std_mode(s_rx, &config)) != ESP_OK ||
        (err = i2s_channel_enable(s_tx)) != ESP_OK ||
        (err = i2s_channel_enable(s_rx)) != ESP_OK) goto fail;
#if CONFIG_XIAOZHI_ES8311
    if ((err = es8311_open()) != ESP_OK) goto fail;
#endif
    esp_opus_enc_config_t enc = {
        .sample_rate = SAMPLE_RATE, .channel = ESP_AUDIO_MONO,
        .bits_per_sample = ESP_AUDIO_BIT16, .bitrate = ESP_OPUS_BITRATE_AUTO,
        .frame_duration = ESP_OPUS_ENC_FRAME_DURATION_60_MS,
        .application_mode = ESP_OPUS_ENC_APPLICATION_VOIP, .complexity = 0,
        .enable_fec = false, .enable_dtx = false, .enable_vbr = true
    };
    if (esp_opus_enc_open(&enc, sizeof(enc), &s_encoder) != ESP_AUDIO_ERR_OK) {
        err = ESP_FAIL;
        goto fail;
    }
    return ESP_OK;
fail:
    ESP_LOGE(TAG, "Audio initialization failed: %s", esp_err_to_name(err));
    xiaozhi_audio_close();
    return err;
}

void xiaozhi_audio_flush_capture(void)
{
    /* Discard microphone samples accumulated while the speaker was playing. */
    for (int i = 0; i < 16; i++) {
        size_t bytes = 0;
        esp_err_t err = i2s_channel_read(s_rx, s_slots, CAPTURE_SAMPLES * 2 * sizeof(s_slots[0]), &bytes, 0);
        if (err != ESP_OK || !bytes) break;
    }
}

esp_err_t xiaozhi_audio_capture(uint8_t *packet, size_t capacity, size_t *length, unsigned *level)
{
    size_t bytes = 0;
    esp_err_t err = i2s_channel_read(s_rx, s_slots, CAPTURE_SAMPLES * 2 * sizeof(s_slots[0]), &bytes, 200);
    if (err != ESP_OK || bytes != CAPTURE_SAMPLES * 2 * sizeof(s_slots[0])) return ESP_FAIL;
#ifdef CONFIG_XIAOZHI_MIC_RIGHT
    const int slot = 1;
#else
    const int slot = 0;
#endif
    unsigned amplitude_sum = 0;
    for (int i = 0; i < CAPTURE_SAMPLES; i++) {
#if CONFIG_XIAOZHI_I2S_32BIT
        s_pcm[i] = s_slots[i * 2 + slot] >> 16;
#else
        s_pcm[i] = s_slots[i * 2 + slot];
#endif
        int sample = s_pcm[i];
        amplitude_sum += sample < 0 ? -sample : sample;
    }
    if (level) *level = amplitude_sum / CAPTURE_SAMPLES;
    esp_audio_enc_in_frame_t in = { .buffer = (uint8_t *)s_pcm, .len = CAPTURE_SAMPLES * sizeof(int16_t) };
    esp_audio_enc_out_frame_t out = { .buffer = packet, .len = capacity };
    if (esp_opus_enc_process(s_encoder, &in, &out) != ESP_AUDIO_ERR_OK) return ESP_FAIL;
    *length = out.encoded_bytes;
    return ESP_OK;
}

esp_err_t xiaozhi_audio_play(const uint8_t *packet, size_t length, int duration_ms)
{
    esp_err_t err = decoder_open(duration_ms);
    if (err != ESP_OK) return err;
    esp_audio_dec_in_raw_t raw = {
        .buffer = (uint8_t *)packet, .len = length, .frame_recover = ESP_AUDIO_DEC_RECOVERY_NONE
    };
    esp_audio_dec_out_frame_t out = { .buffer = (uint8_t *)s_pcm, .len = sizeof(s_pcm) };
    esp_audio_dec_info_t info = {0};
    if (esp_opus_dec_decode(s_decoder, &raw, &out, &info) != ESP_AUDIO_ERR_OK ||
        out.decoded_size > sizeof(s_pcm)) return ESP_FAIL;
    size_t samples = out.decoded_size / sizeof(int16_t);
    for (size_t i = 0; i < samples; i++) {
#if CONFIG_XIAOZHI_I2S_32BIT
        int32_t v = (uint32_t)(uint16_t)s_pcm[i] << 16;
#else
        int16_t v = s_pcm[i];
#endif
        s_slots[i * 2] = v;
        s_slots[i * 2 + 1] = v;
    }
    size_t written = 0;
    err = i2s_channel_write(s_tx, s_slots, samples * 2 * sizeof(s_slots[0]), &written, 300);
    return err == ESP_OK && written == samples * 2 * sizeof(s_slots[0]) ? ESP_OK : ESP_FAIL;
}
#else
esp_err_t xiaozhi_audio_open(void) { return ESP_ERR_NOT_SUPPORTED; }
void xiaozhi_audio_close(void) {}
void xiaozhi_audio_flush_capture(void) {}
esp_err_t xiaozhi_audio_capture(uint8_t *p, size_t c, size_t *n, unsigned *level)
{ (void)p; (void)c; (void)n; (void)level; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t xiaozhi_audio_play(const uint8_t *p, size_t n, int d)
{ (void)p; (void)n; (void)d; return ESP_ERR_NOT_SUPPORTED; }
#endif
