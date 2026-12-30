# 小智移植来源

语音会话和 Opus 参数参考 [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 的 `main/protocols` 和 `main/audio`，参考提交为 `ae51d13ab735ebd7f0e969808cc199721557c1f6`。上游 MIT 许可保存在本目录的 LICENSE。

为了保留现有 LVGL 8 桌面，语音会话、I2S 适配和界面在 `main/APP/xiaozhi_*` 中实现。云端绑定和传输使用乐鑫的 `esp_xiaozhi` 组件。上游的 LVGL 9 界面及其他硬件功能未合并。

本地依赖保留了各自的许可文件。

- `components/esp_audio_codec` 来自 [esp-adf-libs](https://github.com/espressif/esp-adf-libs) 提交 `d98cd582f0b7dc2b8fb187f898ad98c8dcb5f958`，版本 2.7.0，仅附带 ESP32-P4 编解码库和头文件。使用乐鑫修改版 MIT 许可，限用于乐鑫产品。
- `components/esp_websocket_client` 来自 [esp-protocols](https://github.com/espressif/esp-protocols) 提交 `f1806890de68fe1c4d30434d00be1e8514c6ca3d`，版本 1.9.0，使用 Apache 2.0 许可。
- `components/esp_codec_es8311` 包含 [esp-adf](https://github.com/espressif/esp-adf) 提交 `2dce88aad2920cf919a9df0486b9e6d300ea6856` 中 esp_codec_dev 1.6.2 的 ES8311 控制驱动及必要接口，使用 Apache 2.0 许可。
- `components/esp_xiaozhi` 和 `components/mcp-c-sdk` 来自 [esp-iot-solution](https://github.com/espressif/esp-iot-solution) 提交 `1ca60f6baf497e8f8cf256ca07642d4504dbd28b`，分别为 0.2.0 和 2.2.1，使用 Apache 2.0 许可。MCP 组件是云客户端的构建依赖，应用未注册工具。
- `components/mqtt` 来自 [esp-mqtt](https://github.com/espressif/esp-mqtt) 提交 `a121793a7bad09b6008167ffbfaa0b11ab91f32e`，使用 Apache 2.0 许可。
