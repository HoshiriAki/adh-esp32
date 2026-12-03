# ESP32-002 · ADH814E Local Control

同一个私有 2.4 GHz Wi-Fi 下，用浏览器维护 40 格柜机。ESP32-S3 通过原生 USB Host 和 HX118 与 ADH814E 通信。工程独立于 ERP 网关，首次启动和浏览器访问不触发开门。

实现基线为 [Issue #6 ESP32-002](https://github.com/HoshiriAki/adh-esp32/issues/6#issuecomment-7349837226)。USB CDC/VCP 结构来自 [PR #8](https://github.com/HoshiriAki/adh-esp32/pull/8) 和其引用的 [Espressif VCP 示例](https://github.com/espressif/esp-idf/tree/v5.4.1/examples/peripherals/usb/host/cdc/cdc_acm_vcp)，控制帧依据 [E100](https://github.com/HoshiriAki/adh-esp32/issues/1#issuecomment-7315306032) 和 [PR #9](https://github.com/HoshiriAki/adh-esp32/pull/9)。GPIO48 保留 [Wi-Fi 得到 IP 后的红绿蓝紫序列](https://github.com/HoshiriAki/adh-esp32/issues/6#issuecomment-7349437452)。

## HX118 识别和台架接线

1. 用电脑记录 HX118 的 VID/PID，或采用可与实际 ADH 通信记录对应的历史枚举证据。只有 VID/PID 时，可用 ESP32 的描述符探测模式读取接口号及端点。Mac 同时连接 YN038 USB1 时，要按物理端口区别两台设备，板载 CH340 也可能使用相同 VID/PID。
2. 断电，使用短的 USB-A 母座 breakout。将 D− 接 YN038 GPIO19，将 D+ 接 GPIO20，GND 接 YN038 GND。HX118 插入该母座，其 VBUS 由独立稳压、有过流保护的限流 5 V 电源供给，电源负端与 breakout GND 相连。数据对尽量短并成对布线。
3. YN038 USB1（板背 USB_UART）保留接电脑，给 ESP32 供电和提供 115200 串口日志。YN038 USB2 插座保持空置。USB2 的 CC1/CC2 为下拉，VBUS 经 D2 输入，普通 Type-C 转接头不能提供经过验证的主机角色及 VBUS。勿将 VBUS 接 GPIO 或并联两个 5 V 电源。
4. HX118 的 RS-485 端按已经核对的端子 A/B 接原控制板，地线依照原台架与适配器隔离结构。ADH 独立供电，首次只读身份测试应断开锁具负载和其他 RS-485 主站。上电后在 USB 母座确认 VBUS 约 5 V。静态电压、枚举、方向控制和拔插均在实物上验收。

此配置只支持直接连接单个 VCP，USB Hub 已关闭。实测 VID/PID/接口号由现场写入私有 NVS，构建不内置默认配对。驱动仅在支持且命中已配置身份时打开设备，若未匹配，应保留只查看状态的模式。RS-485 写操作需要实际验证自动方向切换。

## 构建与本地配置

使用 ESP-IDF 5.5.6，目标为 ESP32-S3。板型 YN038，Flash 16 MB，DIO 40 MHz。使用新构建配置生成两个独立版本：

```sh
idf.py -B build-default -D SDKCONFIG=sdkconfig.default-build build
idf.py -B build-lab -D SDKCONFIG=sdkconfig.lab-build \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.lab.defaults' build
```

实验构建显式启用 `CONFIG_CAB_LOCAL_CONTROL_LAB`。默认构建关闭局域网服务。请在私有实验 Wi-Fi 使用 HTTP，维护 Token 会经该局域网传输。Wi-Fi 只使用 STA，加入指定网络后由 DHCP 获取 IPv4，不需要公网、SNTP、ML307R 或 ERP。

在已激活的 ESP-IDF 环境中运行以下命令，将占位值替换为实际识别结果。用于单独验证 Wi-Fi 和网页时，将三个 USB 参数替换为 `--without-hx118`。

```sh
python tools/make_local_nvs.py --output-dir private \
  --usb-vid "$HX118_VID" --usb-pid "$HX118_PID" --usb-interface "$HX118_INTERFACE"
```

已有 VID/PID、接口尚待确认时，传入 `--probe-hx118 --usb-vid "$HX118_VID" --usb-pid "$HX118_PID"` 并省略接口参数。此模式将设备、接口和端点描述符写到串口；认证后的网页在 HX118 USB 一栏也显示本次启动最近一次枚举的 VID/PID、接口和端点。它只进行 USB 枚举，不打开 VCP，柜板 Modbus 通信保持禁用。确认接口后，重新生成带完整三元组的 NVS。

脚本读取 SSID 和 WPA2 密码，并生成每次独立的 256 位随机维护 Token。输出目录只供本机用户读取。凭据、Token 文件和私有镜像不得提交。写入 `0x110000` 会替换整个 `gateway_cfg` 分区。先将现有镜像备份至私有目录，尤其注意保留既有 ERP 设置。

```sh
python -m esptool --chip esp32s3 --port "$PORT" read-flash 0x110000 0x6000 /private/path/gateway-cfg-backup.bin
idf.py -B build-lab -D SDKCONFIG=sdkconfig.lab-build -p "$PORT" flash
python -m esptool --chip esp32s3 --port "$PORT" write-flash 0x110000 private/local-config.bin
idf.py -B build-lab -D SDKCONFIG=sdkconfig.lab-build -p "$PORT" monitor
```

以日志中的 `WIFI_IP` 为准，用同一个 Wi-Fi 下的手机或电脑访问该 IPv4 地址。输入私有维护 Token 并登录，状态栏将分别显示 USB、ADH 链路和身份资格。页面加载及状态刷新只读取进程状态。打开前选择一个已知测试格并确认，记录坐标、串口实际 TX/RX、页面结果，以及现场是否只有目标格弹开。

## HTTP 与控制语义

| 路由 | 作用 |
| --- | --- |
| `GET /` | 内置页面。页面本身不含 Token 或柜机身份数据 |
| `GET /api/v1/status` | Bearer 认证后读取网络、USB、ADH 与最近命令状态 |
| `POST /api/v1/locker/open` | Bearer 认证和坐标校验后，尝试一个格口 |

请求 JSON 仅接受整数 `row`（1–10）和 `column`（1–4）。页面不做重试，不提供批量动作、任意掩码或保持时间。维护会话受 Wi-Fi 地址变更、断线及过期限制，重新登录可以开启新会话。

每次操作先用 FC03 读取寄存器 `0x0004–0x0010`，核验版本 `0105`、型号 `0814`、能力 `079F`。再以 E100 映射向从站 1 的 `0x0109` 发送一次 FC10，固定保持 200 ms。USB 断开重连会重新核验身份。USB OUT 完成只表示数据交付转换器。正常 Modbus ACK 表示控制器接收，门是否实际弹开由现场确认。丢失或损坏应答按未知处理，FC10 不会重发。

LED 由事件队列驱动。白色表示启动，红绿蓝紫为取得 Wi-Fi IP，青色为有效 HTTP，蓝色为 VCP 打开，紫色为 USB OUT 完成，绿色为有效 ADH 应答，绿双闪为 FC10 ACK，红色为链路或协议错误。

## 测试与复验

在工程目录运行 `tests/run.sh`。主机测试覆盖 40 个 E100 字节向量、身份校验和协议错误、USB 分片及中断接收，以及 HTTP 参数、认证、同源和会话规则。

记录 VBUS、实际 USB 描述符、ESP32 枚举及拔插、FC03 原始回应、手机端页面/认证、断网/重连、GPIO48 表现、以及一个已知格的单次 FC10 与现场观察。若在某一层失败，先保留串口日志，按供电及信号完整性、设备匹配、RS-485 身份、HTTP 会话依次定位。未经实际板卡观察的测试不要标记为硬件通过。

### 2026-12-02 验收记录

- 默认与实验配置均通过 ESP-IDF 5.5.6 交叉编译。主机测试通过 40 格 E100 原始帧、FC03/FC10 协议、6 项 USB 分片及断开情况和 HTTP 规则。
- YN038 使用 Wi-Fi / Web 专用 NVS 启动，实板获取 DHCP 地址。Mac Chrome 以 390 px 视口打开 40 格页面并完成认证。刷新没有发出 POST。实际 API 验证拒绝未授权、异源、错误内容类型及非法坐标；USB 未配置时合法请求返回 503 和 `not_sent`。
- GPIO48 获取 IP 事件的 RMT 彩灯序列在实板串口报告完成。实际 HX118 描述符、ESP32 USB 枚举与拔插、ADH 读回与原始 TX/RX、其他通信灯效和单格门动作仍待接入实物验收。

## ERP 网关

见 [ERP 网关设计与实机验收](DESIGN_ERP.md)、[实机验收版烧录包](release/esp32-s3-hx118-erp-20261203.zip)和 [SHA-256 校验值](release/SHA256SUMS)。

ERP 选项通过 HTTPS 主动领取黄浦站点的指令并回报结果。它和本地网页共用 HX118、E100 校验及同一个 Modbus 事务锁。本地 HTTP 可单独开启，ERP-only 构建只加载出站网关。柜板身份通过核验且网络时间有效后，网关才开始取单。设备重启后只补报未完成的结果，开门帧不会重发。

构建现场联调版时叠加 ERP 配置。只需要出站 ERP 网关时，从默认文件列表省略 `sdkconfig.lab.defaults`。

```sh
idf.py -B build-erp -D SDKCONFIG=sdkconfig.erp-build \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.lab.defaults;sdkconfig.erp.defaults' build
```

私有 NVS 配置添加 `--erp-base-url`、`--erp-site-id` 和 `--erp-token-file`。可用 `--maintenance-token-file` 保留已有的本地 Token。网关与维护 Token 分别保存。生成的新配置仍写入 `gateway_cfg`，先保留该分区现有备份。

ERP 分区表保留 `factory` 和当前 NVS。先写入并校验 `0x120000` 的 `ota_0` 应用和 `0x116000` 的启动选择，最后安装新分区表启用 slot 0。保留 `0x10000` 的原局域网应用。切回时清除 `otadata` 的启动选择，或恢复原分区表。此布局升级使用明确的分区地址，不使用 `idf.py flash` 写入 factory。

启动后核对 USB VCP、ADH 三项身份及网络时间同步。线上只读状态接口报告柜机在线后，用获授权的测试订单验收取还、开门、结果回报和柜存变化。
