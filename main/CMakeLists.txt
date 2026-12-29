idf_component_register(
    # APP includes the desktop pages and Wi-Fi interface preview.
    SRC_DIRS 
        "."
        "APP"    
    INCLUDE_DIRS 
        "."
        "APP"
    PRIV_REQUIRES BSP freertos esp_timer nvs_flash esp_event esp_netif esp_wifi
                  esp_driver_i2s esp_audio_codec esp_websocket_client esp_codec_es8311
                  lwip esp_lcd driver esp_driver_ppa esp_http_client esp-tls mbedtls)
