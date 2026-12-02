# ESP32-S3 黄浦柜机网关

2026-12-02 现场试装版本。目标板为 YN038 V1.1，实板配有 16 MB Flash。本目录包含网关源码和已在该板上烧录的程序。[柜板 40 格映射与实测指令](https://github.com/HoshiriAki/adh-esp32/issues/1#issuecomment-7315306032)

## 功能

- 通过 HTTPS 从 ERP 领取任务并回传结果。网关校验指令有效期和 E100 映射，再经 UART1 向 ADH814E 发送 RS‑485 指令。
- 柜板版本为 `0x0105` 且能力为 `0x079F` 时才执行 E100 开柜。柜板应答仅确认执行请求已被接收。应答缺失或损坏时，记录待核对结果，开柜指令不重发。
- 首选 2.4GHz Wi‑Fi。已完成校时后，Wi‑Fi 连接不到 ERP 时可尝试使用 ML307R 的 4G 链路，后续会定期尝试切回 Wi‑Fi。

## 接口

| 用途 | ESP32 接口 |
| --- | --- |
| ADH814E RS‑485 | UART1，TX GPIO17，RX GPIO18，方向 GPIO16。通过外置 3.3 V TTL 转 RS‑485 模块接柜板侧 A/B。 |
| ML307R | UART2，TX GPIO12，RX GPIO11。连接前核对载板型号、3.3 V 串口电平和独立供电。 |
| 烧录和串口日志 | `USB_UART`，115200 波特率查看日志。 |

## 编译和烧录

使用 ESP-IDF **v5.5.6**，从本目录运行：

```sh
idf.py -B build-gateway -D IDF_TARGET=esp32s3 \
  -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.yn038-gateway.defaults;sdkconfig.yn038-cellular.defaults" \
  build
```

也可以解压 [烧录包](release/huangpu-gateway-esp32s3-20261202.zip)，核对其中 `SHA256SUMS`，再从解压目录烧录。将 `PORT` 换成实际串口。

```sh
python -m esptool --chip esp32s3 --port PORT --baud 230400 write-flash @flash_args
```

现场配置单独写入 `gateway_cfg` 分区。准备只含 ERP 网关令牌的私有文件，按提示在本机输入 2.4GHz Wi‑Fi 凭据：

```sh
python tools/make_gateway_nvs.py --base-url https://erp.example \
  --site-id huangpu --token-file /path/to/private-token.txt --output site-config.bin
python -m esptool --chip esp32s3 --port PORT write-flash 0x110000 site-config.bin
```

## 验证范围

- ESP32-S3 构建与实板启动已确认。
- 离线测试重放 40 个格口，开柜帧逐字节匹配既有 E100 记录。HTTPS 命令与回执、Wi‑Fi 转 4G 和恢复回切通过模拟测试。
- 现场扫描到的网络使用 5GHz，ESP32 尚未完成现场 Wi‑Fi 登录。ESP32 与柜板通信、4G 实网切换以及 ERP 到实柜的开柜均待联调。
