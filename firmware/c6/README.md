# ESP32-P4 CB V3.2 的 C6 测试固件

此工程使用项目中 ESP-Hosted 3.1.0 的本地组件，启用 SDIO 单帧传输，用于验证天气请求期间的接收报错。P4 保持现有 SDIO 配置。

原理图第 1、2 页的连线如下。

| 信号 | P4 GPIO | C6 GPIO |
| --- | --- | --- |
| CLK | 54 | 19 |
| CMD | 53 | 18 |
| D0 | 49 | 20 |
| D1 | 50 | 21 |
| D2 | 51 | 22 |
| D3 | 52 | 23 |
| C6 EN | 19 | EN |

烧录前先确认能连接 C6 的 UART 下载接口，并保存原有 C6 固件。此工程会替换 C6 上的应用和分区表。P4 的 USB 串口不一定是 C6 下载口。请按板卡说明确认串口和下载模式，避免将固件写入 P4。

在已加载 ESP-IDF 环境的终端中进入本目录，使用 C6 的串口号运行。

```bash
idf.py set-target esp32c6
idf.py build
idf.py -p <C6串口> flash monitor
```

随后复位整板，在项目根目录编译并烧录 P4 固件。使用 P4 的串口号运行。

```bash
idf.py -p <P4串口> flash monitor
```

观察 `C6 firmware`、`Wi-Fi got IP`、`eh_sdio` 和 `shenzhen_weather` 日志，并检查天气页是否更新。若仍失败，请保留从 P4 启动到天气请求失败的完整日志。单帧模式是用于验证的兼容性方案，实际效果需要开发板测试。
