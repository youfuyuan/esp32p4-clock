# Minimal ES8311 control driver from esp-adf's esp_codec_dev 1.6.2.
idf_component_register(
    SRCS "esp_codec_dev_if.c" "esp_codec_dev_vol.c"
         "platform/audio_codec_gpio.c" "platform/audio_codec_ctrl_i2c.c"
         "platform/esp_codec_dev_os.c" "device/es8311/es8311.c"
         "device/common/codec_ref_mgr.c"
    INCLUDE_DIRS "include" "interface" "device/include"
    PRIV_INCLUDE_DIRS "device/es8311" "device/priv_include"
    REQUIRES esp_driver_gpio esp_driver_i2c esp_hw_support freertos)
