# ADH / ESP32 · Independent Communication and Control Terminal

基于已验证的 HX118、ADH E100、ERP Worker/Journal 和本地维护实现扩展，不另造控制链路。ESP32-S3 通过 USB Host → HX118 → RS-485 与 ADH814E 通信；服务器通信是核心，局域网维护仅用于受控实验。

**实现不等于整机验收**：蜂窝安全 HTTPS、真实 ADH ISP、实板 OTA 断电回滚、Flash 容量及 LAN 抓包仍有外部验收条件。缺少协议或安全证据的路径拒绝执行，不伪造成功。历史现场验收不能证明当前改动已硬件通过。

## 工程入口

- [Issue #15 首次 SoftAP 三步配网、维护按钮及安全边界](docs/PROVISIONING.md)
- [YN038 按钮/启动绑带与 GPIO48 LED 图纸证据](docs/PROVISIONING_HARDWARE.md)
- [Issue #15 测试边界与后续硬件 NOT_RUN 清单](docs/PROVISIONING_VALIDATION.md)
- [Issue #13 软件收敛、服务端 SDK 与交叉验证](docs/ISSUE13_STABILIZATION.md)
- [独立 TypeScript / Node.js 服务端 SDK](../../../sdk/server/README.md)
- [交付范围、证据要求和未完成外部条件](docs/DELIVERY_STATUS.md)
- [可运行 HTTPS 模拟服务器及真实 socket 测试](docs/MOCK_SERVER.md)

- [模块、状态所有权与复用关系](docs/ARCHITECTURE.md)
- [服务器配套协议](docs/DEVICE_PROTOCOL_V1.md)
- [配置初始化、迁移及认证增量更新](docs/CONFIGURATION.md)
- [事件日志、满载策略及持久化窗口](docs/EVENT_JOURNAL.md)
- [签名 OTA、分区迁移及 ISP 边界](docs/OTA_DESIGN.md)
- [接线、实物故障注入与 LAN 抓包验收](docs/HARDWARE_VALIDATION.md)
- [原 ERP 接口和历史现场验收](DESIGN_ERP.md)（其中分区/配置步骤为历史记录）

## 构建

使用精确 **ESP-IDF 5.5.6**，目标 ESP32-S3。在已激活环境中运行，构建产物放工程外：

```sh
python tools/build_matrix.py --output-dir /absolute/private-builds/adh-runtime --variant all
```

| 配置 | 业务 | 本地开柜 HTTP（非配网） |
|---|---|---|
| production | 严格服务器会话与 ERP | 不编译 |
| erp | 严格服务器会话与 ERP | 不编译 |
| lab | 本地维护 | 需私有实验网显式开关 |
| combined | 服务器与受控维护 | 需私有实验网显式开关 |

所有业务配置共享受限首次配网服务：仅有效配置中 Wi-Fi 两字段均缺失时自动开放临时 WPA2 AP；维护按钮必须在实板确认 GPIO0 接线后显式启用。原型密码每窗口仅经物理 UART 输出一次；不等于已具备生产标签/QR 分发方案。候选测试先关闭 AP，再做 STA/真实 DNS/TLS/双阶段 ACK，成功仅原子保存并重启；Site 只有本地格式校验，不伪造远端业务绑定验证。见[配网流程及制造约束](docs/PROVISIONING.md)。

所有配置共享控制实现。Lab/Combined 还要求 `local_cfg.private_lab=1` 且 `cell_cfg.enabled=0`；旧配置不会自动开放 HTTP。严格模式需要服务器实现新握手接口才能执行 ERP 命令，保留旧 poll/result 线协议。显式 protocol=0 仅供旧服务受控迁移，不能视为完成双阶段握手。

`all` 还会构建[最小只读 factory recovery](recovery/README.md)：仅串口 `about` / `ota-status`，无网络、控制或 NVS 写入，初次构建大小为 255,120 字节（最终产物以证据清单为准）。它提供诊断，实际恢复仍通过经授权的物理 ROM 下载入口；未在板上验证启动。已有设备可以保留原已验证 recovery。

构建脚本采用新的双应用槽位布局，保留原 NVS 和 factory 地址。**不能将新分区表当普通应用升级直接刷入现场设备。** 先阅读 OTA 设计，备份配置、读出实际 Flash 容量、确认应用大小和恢复入口，实施有线迁移。现有 16 MB 设置不是新硬件实测，不据此断言模组为 N16R8。不自动烧录、不修改任何安全 eFuse。

## 配置与维护

[配置工具](tools/make_local_nvs.py)显式区分 `init-image`（只用于首次配对、整个配置分区镜像）、`patch`（生成认证增量包）、`apply`（可信物理串口提交）及 `status`（核对版本）。参数、Schema 2、旧命名空间迁移、凭据文件保护及不确定 ACK 的处理见配置文档。正常固件 OTA **不重写** `gateway_cfg`。不得将私有配置、Token、SIM 标识或签名私钥提交公开仓库。

远端服务器仅使用 ERP 配置中的一个 Bearer 身份；本地维护使用独立 Token。固件签名公钥是受控发布构建输入，不从远端清单获取信任根。默认无发布公钥时 OTA 安全禁用，不能宣称已具备可部署的升级来源。

串口 `about` 查看工程贡献；`config-status` / `config-update` 用于本地配置维护。串口必须处于可信物理连接，配置命令可能回显并出现在 RAM 历史中；不录屏、不保存命令历史、不桥接为远程 shell。提交配置后核对精确 ACK 和 revision，再重启使服务重新加载；缺失 ACK 不是失败后可盲重发的证明。

## 硬件

主板 YN038，ESP32-S3-WROOM-1；具体后缀、实际 Flash/PSRAM 容量需读取实物。已检查仓库原理图：GPIO11/12仅接排针，未见其他板载外设占用，但现场线束仍需核对。

- HX118 USB D−/D+：GPIO19/20；GPIO48：状态 LED。USB1 保留串口，USB2 不接另一根数据线。
- HX118 主机 VBUS 必须独立稳压、限流和防回灌；勿把 5 V 接 GPIO，勿并联两个供电源。
- ML307R：独立 5 V/2 A 建议电源，共地；已做 3.3 V UART 适配的模块 TX→GPIO11 RX、RX→GPIO12 TX。EN/PWRKEY 不视为 ESP32 可控，不编造软件电源恢复。
- 蜂窝采用文档化 AT TCP + ESP 端 mbedTLS 验证 CA/hostname/有效期；CCLK/MNTP 是未认证网络时间引导，不是假称安全 RTC。目前仅支持默认/既有已配置 PDP；非空自定义 APN 明确拒绝，专网 APN 自动配置尚未实现，不能靠静默回退错误网络来掩盖。详见[蜂窝传输和实物边界](docs/CELLULAR_TRANSPORT.md)。
- HX118 VID/PID/interface 由 NVS 配置。保留描述符探测模式；单个直连 VCP，Hub 关闭。历史现场三元组为 `1A86:7523 / 0`，不在新固件中硬编码为任意设备的可信身份。

## 控制与恢复语义

Modbus RTU：9600 8N1、从站 1。**每次控制前** FC03 读取 `0x0004–0x0010`，核验 `FW_VERSION=0x0105`、`MODEL_CODE=0x0814`、`CAPABILITY=0x079F`。USB 重连使身份失效。10×4 E100 映射向 `0x0109` 发送一次 FC10，固定 200 ms，受唯一事务锁保护。

- `accepted`：有效控制器 ACK，**不是机械门已打开**。
- `not_sent`：未发送或明确拒绝。
- `unknown`：可能已经发送但结果不确定，**绝不自动补发 FC10**。

ERP 发帧前持久化 conservative unknown，重启只补报结果。新链路世代不得复用旧授权/租约。服务器必须保持 UUID 及租约内容不可变，不能把已完成 UUID 作为新操作重新签发。事件日志独立于 ERP 事务日志：零等待提交只代表 RAM staging，持久化与服务器 ACK 是两次不同的确认。

HTTP 页面不内置 Token，不自动开门、不自动重试。原路由仍为 `GET /`、认证 `GET /api/v1/status` 和认证 `POST /api/v1/locker/open`；同源/同子网/会话检查仍保留。只接受整数 row=1–10、column=1–4，不开放任意掩码、时长、批量控制或远程 shell。

正常业务为 STA only，无路由、桥接、mDNS/SSDP、打印机发现或 LAN 扫描。Issue #15 仅在受限维护窗口内临时开放 AP/DHCP 与绑定 AP 地址的配网 HTTP/DNS；窗口内关闭业务开柜 HTTP，测试候选前亦停 AP。源码审查不能替代同网抓包验收。

## 测试与证据

完整主机矩阵使用 Linux/WSL、C11 编译器、pthread、OpenSSL/Python SSL 及已激活的 IDF 5.5.6。真实蜂窝 TLS 测试还需按[蜂窝测试依赖说明](docs/CELLULAR_TRANSPORT.md)构建 native mbedTLS 并设置 `ML307_MBED_BUILD`；RSA 测试使用 Python cryptography。缺依赖会明确失败，不跳过后称 PASS。

```sh
python3 tests/run_all.py
```

此入口包括原始回归、真实 ADH 并发/guard、HX118 提交边界、ERP 去重与断电、独立事件日志、配置迁移、网络会话、签名 OTA/ISP、HTTPS 模拟服务器、变异测试，以及配网 CAS/lease、按钮/LED、Wi-Fi/熵、实际 socket HTTP/DNS、候选会话和控制器生命周期测试。单项脚本可单独运行；依赖、输入和边界见测试说明。

新增测试使用真实组件源码和明确的主机故障模型。完整入口与实际结果以交付报告为准。主机 PASS 不能标记 HARDWARE_PASS；构建成功也不代表功能验收。提交后可用[证据记录工具](tools/record_validation.py)在干净工作树执行命令，生成包含精确 Commit/Tree SHA、输入命令、输出哈希和实际退出码的外部证据，拒绝覆盖旧记录。

原 2026-12-02/03 的基线构建与现场 ERP 取还验收保留在 Git 历史和 ERP 设计文档；归还品与机械门状态始终由现场人员确认。

## Credits

```text
+--[ PROTORHEXIS ]--+
Firmware Architecture & Engineering Contribution
PROTORHEXIS
```

正常启动显示一次，`about` 按需显示，网页 About 仅静态信息；不增加后台请求或追踪。署名不声明 ADH 硬件或他人产品所有权，不参与认证、授权和硬件控制。原业务实现及历史现场验证贡献保留于 Git 历史。
