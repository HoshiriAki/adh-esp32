# 黄浦柜机 ESP32-S3 现场固件 · 2026-12-05

`esp32_002_local.bin` 是当天 02:46（上海时间）最后一次通过 USB_UART 烧录的应用镜像，大小为 1,350,592 字节。镜像内的版本字符串为 `fd9459d-dirty`，源码基于 PR #22 的 `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a`。

- 板型为 YN038 V1.1，ESP32-S3，16 MiB Flash。原板使用项目的 `partitions.ota.csv`，当时运行的应用槽为 `ota_1`（偏移 `0x320000`）。该地址适用于这次现场分区布局。
- W5500 有线优先，ML307R 蜂窝回退。现场配置关闭 Wi-Fi。HX118 通过 USB Host 与 ADH814E 通信。
- 此版本修正 ML307R UTC 时间解析，增加 ADH 身份查询任务栈空间，优先上报已落盘的开柜回执，并复用有线 HTTPS 连接。现场有线单格测试从 ERP 建单到记录完成耗时 365 ms。
- 在本目录运行 `shasum -a 256 -c SHA256SUMS` 可校验原始镜像。设备身份、维护密钥和网络凭据由现场 NVS 单独配置。

## 构建

使用 ESP-IDF v5.5.6，从 `firmware/esp32/esp32_002_local` 运行以下命令。归档中提供现场完整 sdkconfig 和最后一层配置默认值。重新构建时，项目版本和构建时间等元数据可能变化。

```sh
cp release/huangpu-20261205/sdkconfig sdkconfig.huangpu
idf.py -B build-huangpu -D SDKCONFIG="$PWD/sdkconfig.huangpu" \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.erp.defaults;sdkconfig.ota.defaults;release/huangpu-20261205/ethernet.defaults' build
```
