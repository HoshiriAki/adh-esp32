# ESP32-002 · ERP + HX118 柜机网关

> 历史基线与现场记录：本文保留 2026-12-03 原 ERP 语义和现场证据。重构后的构建、Schema 2、统一会话世代、UUID 历史和双槽迁移以[当前 README](README.md)、[架构](docs/ARCHITECTURE.md)、[协议](docs/DEVICE_PROTOCOL_V1.md)、[OTA 设计](docs/OTA_DESIGN.md)为准。不要使用本文旧单 OTA 分区步骤或旧全分区配置生成命令更新新运行时；默认 `idf.py flash` 对新大应用不安全。

ERP 自提和归还共用一条开柜链路。ERP 负责校验取还码、分配格口及处理库存。ESP32 负责校验柜板、执行一次单格控制并回报结果。本地维护网页与 ERP 可独立启用，共用柜板驱动和 Modbus 事务锁。

```text
客户取还页面 → ERP 认领队列 ← ESP32-S3 主动发出 HTTPS 请求
                                     │
浏览器本地维护页 ── 同网 HTTP ────→ E100 单格控制
                                     │
                         原生 USB Host → HX118 → RS-485 → ADH814E
```

本地维护、ERP 请求格式和 40 格控制帧分别沿用既有设计。柜板数据经 HX118 USB VCP 传输。 [本地维护 PR #10](https://github.com/HoshiriAki/adh-esp32/pull/10) · [ERP 原型 PR #9](https://github.com/HoshiriAki/adh-esp32/pull/9) · [E100 现场记录](https://github.com/HoshiriAki/adh-esp32/issues/1#issuecomment-7315306032)

## 台架接线和柜板核验

- YN038 的 USB1（USB_UART）供 ESP32 电源和 115200 串口日志。USB2 的 Type-C 插座留空，原生数据线由排针引出。将短 USB-A 母座的 D−、D+、GND 分别接 GPIO19、GPIO20、ESP32 GND。母座的 VBUS 用独立稳压、限流且有过流保护的 5 V 电源，电源负端与母座 GND 相连。
- 实测 HX118 枚举为 `1A86:7523`，接口号 `0`，使用 CH34x VCP 驱动。三元组通过 NVS 配对。HX118 的 A/B 接原柜板 RS-485 端，地线按已核对的台架接法处理。ADH814E 独立供电，首次调通先做身份读取。
- Modbus 用从站地址 1 和 9600 8N1。开柜前通过 FC03 核验 `FW_VERSION=0x0105`、`MODEL_CODE=0x0814`、`CAPABILITY=0x079F`。核验结果绑定当次 USB 连接，重连后重新读身份。符合 E100 时，按坐标对 `0x0109` 发送一次 FC10，固定保持 200 ms。

## ERP 接口和设备配置

| 出站 HTTPS 请求 | 作用 |
| --- | --- |
| `POST /api/lockers/gateway/{siteId}/poll` | 认领该站点的一条命令。空队列返回 `command: null`。命令包含 UUID、站点、行列、到期时刻、`mappingVersion: E100` 和 `holdMs: 200`。 |
| `POST /api/lockers/gateway/{siteId}/commands/{id}/result` | 提交 `accepted`、`not_sent` 或 `unknown`。以同 ID 的终态响应确认 ERP 已处理回执。 |

ERP 网关选项 `CONFIG_CAB_ERP_GATEWAY` 和本地 HTTP 实验选项 `CONFIG_CAB_LOCAL_CONTROL_LAB` 默认关闭。ERP 构建使用 Wi-Fi STA、SNTP 校时、HTTPS 证书验证和站点专用 Bearer Token。设备主动连接配置的服务端，HTTP 客户端禁止自动重定向。ERP-only 构建仅开启出站 ERP 业务接口。本地 HTTP 用独立维护 Token，并检查同源请求，仅用于指定私有实验网。

Wi-Fi、ERP 凭据和本地维护配置分别存放在 `gateway_cfg` 下的 `wifi_cfg`、`erp_cfg` 和 `local_cfg`。配置步骤见 [README](README.md#erp-网关)。

## 到期、应答和重启恢复

已取得网络时间且柜板在线、身份合格、总线空闲时，设备才开始认领命令。ERP 发放 15 秒认领租约。固件检查站点、UUID、坐标、E100 和脉冲时长，在发送 FC10 前再次检查租约和 Wi-Fi 会话。两条入口都经过同一个单格控制函数。ERP 在最近一次成功处理认证轮询或回执后的 20 秒内显示站点在线。该状态用于判断网关联机，单次开门仍按自己的租约判断。

| 设备上报 | 含义 |
| --- | --- |
| `accepted` | 收到并验证从站地址、功能码、寄存器范围及 CRC 均正确的 FC10 ACK。它只证明控制器接受命令。 |
| `not_sent` | 开柜未执行，例如前置检查失败、总线忙，或控制器明确拒绝执行。 |
| `unknown` | 控制帧可能发出，应答缺失、校验失败或控制器返回结果无法确定。由现场核对，设备不会补发 FC10。 |

设备在发帧前把命令 ID、租约到期和保守的 `unknown` 结果提交到默认 NVS 的 `erp_ops` 日志。得到结果后先更新日志，再提交 ERP 回执。重启后优先补报待回执记录，同一个命令 ID 不会再次开柜。最后一次到期时刻作为防止旧命令再次执行的边界。

ERP 对未认领的超时命令释放格口，用户可重新提交。已认领但未确定结果的超时命令进入 `needs_review`，保留格口给工作人员核对。迟到的 ACK 或订单变化也可能落入这一状态。工作人员先核对现场门和物品，再在 ERP 中判定是否完成。固件重试的是回执。

## 应用分区和回退

ERP 固件安装到 [ERP 分区表](partitions.erp.csv) 的 `ota_0`（`0x120000`，2 MiB）。原 `factory`（`0x10000`）保留独立的本地维护固件。默认 NVS 与 `gateway_cfg`（`0x110000`，24 KiB）保持原地址。先写入并校验新应用及 `otadata`（`0x116000`）启动选择，最后更新分区表启用新布局。需要切回时清除 OTA 启动选择，由 bootloader 回到 `factory`。

## 2026-12-03 验收摘要

- 实板从 `ota_0` 启动，HX118 枚举并完成柜板三项身份核验。Wi-Fi 取得地址、完成校时，ERP 认证取单请求成功，站点上线。
- 用户完成实地测试取件，ERP 记录 `accepted`，格口库存变为空，设备关联到订单并标记为租出。
- 测试归还收到 `accepted`，JPEG 照片关联到归还记录，格口进入待工作人员验收状态。

现场机械门状态和归还件验收由工作人员确认。
