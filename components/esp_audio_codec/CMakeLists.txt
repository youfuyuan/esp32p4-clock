# ESP32-P4 subset of Espressif's esp_audio_codec 2.7.0.
idf_component_register(
    SRCS "component.c"
    INCLUDE_DIRS "include" "include/decoder" "include/decoder/impl"
                 "include/encoder" "include/encoder/impl" "include/simple_dec")
add_prebuilt_library(xiaozhi_esp_audio_codec
    "${CMAKE_CURRENT_SOURCE_DIR}/lib/esp32p4/libesp_audio_codec.a")
target_link_libraries(${COMPONENT_LIB} PUBLIC xiaozhi_esp_audio_codec)
