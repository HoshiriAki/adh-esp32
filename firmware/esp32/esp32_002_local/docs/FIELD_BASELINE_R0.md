# R0 — PR #23 现场固件业务基线与回归资格

**状态：** SOURCE_IMPORTED / HOST_REGRESSION_PASS / FIELD_BUILD_PASS / HARDWARE_NOT_RUN / R0_BLOCKED
**用途：** 为 `esp32-integrated-development` 建立后续模块化、身份注册和全双工通信重构必须保持的现场业务基线。
**基线来源：** [PR #23](https://github.com/HoshiriAki/adh-esp32/pull/23)
**现场制品：** `release/huangpu-20261205/`

> **最新资格：** 2026-12-07 G0.1 在 `28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc` 重新执行全部 25 项 Host（25/25）、Mutation（5/5，负控 PASS）及 ESP-IDF v5.5.6 黄浦现场构建（PASS）。见 [G0.1 报告](G0_1_HOST_REGRESSION_REPAIR.md)与[机器索引](G0_1_HOST_REGRESSION_EVIDENCE.json)。这些是既有软件实测结果，不是硬件 PASS；本次归档同步未重跑 Host、Mutation 或构建。
>
> **历史执行：** 2026-12-06 `62c86ac` 的 20 PASS / 5 FAIL 和现场构建 PASS 原样保留，见下文 §8、[历史验证矩阵](R0_VERIFICATION.md#historical-execution--2026-12-06)及[原始证据索引](R0_EVIDENCE.json)。归档、静态核对、Host、构建、实机验收不可互相替代；新文档提交不是运行时实测 SHA。R0 当前资格与授权以 [工程 WorkPackage](R0_WORKPACKAGE.md)为入口。

## 1. 基线身份与来源

| 项目 | 值 |
|---|---|
| Repository | `HoshiriAki/adh-esp32` |
| 来源 PR | #23，OPEN / Draft；本次未合并 PR 本身 |
| 来源 PR base | `w5500-lite-ethernet-20` |
| 来源 base commit | `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a` |
| 来源 PR head | `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` |
| 来源 head branch | `XueShaoHan/adh-esp32:field/huangpu-esp32s3-20261205` |
| PR head tree | `c60fb80c490908d748ce1717e38f5157045b1e0d79f6796fb87fd0af260c12b7` |
| PR 变更规模 | 28 files：12 个生产源码文件、5 个现场发布归档文件、11 个测试文件 |
| PR 提交数量 | 1 个提交，相对 base ahead 1 |
| 新开发分支 | `esp32-integrated-development` |
| 基线导入方式 | 将 PR #23 head 作为第二父提交导入开发分支；保留既有全双工规范与开发入口文档 |
| 导入合并提交 | `2dca6c0791a5a70370290e2ee18a23a1ddf2ffbb5b822eb19b92f09ab6af5ffd` |
| 开发入口文档恢复提交 | `2c8f1ebbfcc3555450a9e5b8e2bfce4ee3168ae1c7387a7daaa1f4efb03146f4` |

PR #23 保持 OPEN / Draft。导入的是其精确 head 内容，不是将 PR 合并到默认分支，也没有部署、烧录或触发 Actions。

## 2. 现场镜像证据

来源：`firmware/esp32/esp32_002_local/release/huangpu-20261205/`

| 项目 | 归档记录 |
|---|---|
| 柜机型号 | YN038 V1.1 |
| 主控 | ESP32-S3 |
| Flash | 16 MiB |
| 现场最后烧录时间 | 2026-12-05 02:46（Asia/Shanghai） |
| 镜像 | `esp32_002_local.bin` |
| 镜像大小 | 1,350,592 bytes |
| 镜像版本字符串 | `fd9459d-dirty` |
| 运行槽 | `ota_1` |
| 烧录偏移 | `0x320000` |
| SHA-256 | `f3a1c62c766ab764c4d65dec2bf64dadd600b8bf5a3e11e9f033a35d407ba4bc` |

[来源 PR #23 描述](https://github.com/HoshiriAki/adh-esp32/pull/23)声明（不是归档 README 的独立测量）：使用保留的 ESP-IDF v5.5.6 现场构建环境，以提交源码重新编译 main 组件 28 个 C 文件，剥离调试信息后逐个比对，28 个对象全部匹配。此证据支持归档源码与现场构建对象的一致性；它不等同于本轮重新构建、完整镜像 bit-for-bit 复现或新一轮实机验收。

现场归档 README 记录了一次有线单格测试：从 ERP 建单到记录完成耗时 365 ms。该值是一次现场记录，不是延迟上限、长期统计或 40 格全覆盖证明。

复核命令：

```sh
cd firmware/esp32/esp32_002_local/release/huangpu-20261205
shasum -a 256 -c SHA256SUMS
```

## 3. 现场硬件与构建配置

### 3.1 现场网络配置

现场 profile 使用：

- W5500 Ethernet 作为首选上行。
- ML307R Cellular 作为唯一运行时备用上行。
- Wi-Fi STA 在现场 profile 关闭。
- 本地配网 AP 是维护/配置入口，不是 ERP 上行承载。

`release/huangpu-20261205/ethernet.defaults` 记录：

| 配置 | 值 |
|---|---|
| `CONFIG_CAB_ETHERNET_W5500` | y |
| `CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED` | y |
| `CONFIG_CAB_ETHERNET_CELLULAR_ONLY` | y |
| SPI Host | 2 |
| SPI Clock | 1 MHz |
| SCLK / MOSI / MISO | GPIO 4 / 5 / 6 |
| CS | GPIO 7 |
| INT | GPIO 15 |
| RESET | GPIO 16 |
| Flash size config | 16 MiB |

网络优先级：**Ethernet → Cellular**。这描述现场 profile；通用产品设计仍保留 Ethernet → Wi-Fi → Cellular 的优先级，具体启用能力由产品 profile 决定。

### 3.2 蜂窝与控制器连接

| 子系统 | 现场基线 |
|---|---|
| 蜂窝模组 | ML307R |
| AT UART | UART2 |
| RX / TX | GPIO 11 / GPIO 12 |
| 默认串口参数 | 115200 8N1 |
| 控制器 USB 桥 | HX118 USB Host |
| 控制协议 | Modbus RTU |
| 控制器业务型号 | ADH814E / E100 |

生产凭据、现场 NVS、服务器 Access Key、维护凭据不属于公开源码或发布归档的一部分。

### 3.3 构建环境

现场归档 README 指定 ESP-IDF v5.5.6，并提供完整 `sdkconfig` 与现场 overlay。复现现场 profile 的命令：

```sh
cd firmware/esp32/esp32_002_local
cp release/huangpu-20261205/sdkconfig sdkconfig.huangpu
idf.py -B build-huangpu -D SDKCONFIG="$PWD/sdkconfig.huangpu" \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.erp.defaults;sdkconfig.ota.defaults;release/huangpu-20261205/ethernet.defaults' build
```

构建目录和产物应留在仓库外或忽略目录。重新构建时，版本、时间等元数据可能变化；不能仅以镜像 SHA 不同判定源码不一致。

## 4. 必须保持的业务行为

以下内容构成 PR #23 的业务兼容基线。通信重构可以替换消息承载和会话机制，但不得改变物理业务语义。

### 4.1 ADH / HX118 / E100

- ESP32-S3 通过 USB Host 与 HX118 通信。
- HX118 下游串口为 9600 8N1。
- E100 身份必须经过实际 Modbus 响应解析和能力校验，不能仅以 USB 已连接视为合格。
- 身份变化、USB 重连或连接世代变化必须使旧身份资格失效。
- 40 格柜机映射为 10 行 × 4 列。
- 物理控制由唯一 ADH 控制 owner 执行；ERP、维护入口不能各自实现第二套 Modbus 写入路径。
- 物理动作串行执行。
- 控制前必须重新验证设备身份、坐标、能力和当前授权。
- FC10 只执行一次；不能因网络重试或 ACK 丢失而重复发送开柜脉冲。

PR #23 之外的既有固件报告给出的 E100 参考值为 FW_VERSION=`0x0105`、MODEL_CODE=`0x0814`、CAPABILITY=`0x079F`；参考协议包括 unit 1、FC03 身份读取、FC10 控制寄存器 `0x0109`、3 个寄存器和固定 200 ms 脉冲。R0 需要对照当前导入源码和测试向量复核这些值，不以本段文字代替源码核验。

### 4.2 物理执行结果与持久化

必须保持以下区分：

- `ACCEPTED`：控制器返回了有效接受响应；不代表机械门体已经被传感器确认打开。
- `NOT_SENT`：有证据表明动作未发送。
- `UNKNOWN`：动作可能已经发送，但无法证明最终结果。
- `BUSY` / `REJECTED`：按现有业务契约处理，不得折叠成成功。

关键不变量：

1. 在可能发送 FC10 之前，先持久化保守的 `UNKNOWN + pending`。
2. 物理执行结束后，再持久化实际结果。
3. 若执行结果提交失败，先前持久化的 UNKNOWN 仍然有效。
4. 网络中断或设备重启后，优先补报已持久化结果。
5. 只有匹配的服务器确认到达后，才能清除 pending。
6. 对已记录的命令 UUID 只报告既有结果，不再次执行物理动作。
7. 不能把 WebSocket delivery ACK、网络 ACK 或服务器任务重推当作物理动作可以重试的证明。

既有 ERP journal 的有限 UUID 历史容量、expiry watermark 和服务器端 UUID/expiry 不可变要求应继续作为回归输入；不能将有限去重窗口夸大成无限历史 exactly-once。

### 4.3 现场 ERP 与会话行为

PR #23 的 `erp_worker.c` 仍然通过 `erp_gateway_poll()` 定时领取命令。源码中的主循环默认等待 2500 ms，部分有线成功路径可缩短等待。

此轮必须先保留该行为作为旧现场基线测试，之后在全双工实现阶段删除生产轮询路径。保留回归测试不等于保留生产轮询兼容模式。

当前设备身份、型号、硬件版本、协议版本和服务器凭据仍依赖现有配置存储/可信本地配置路径；当前配网文档明确没有新的远程设备注册/enrollment 协议。自主生成 Device Instance ID、首次注册和密钥握手属于后续架构升级，不属于 PR #23 已有能力。

### 4.4 网络与蜂窝

- W5500 具备现场 profile 启用配置。
- Network Manager 是唯一上行路由裁决者。
- Ethernet 需要链路和有效地址，并且服务器认证成功后才构成业务就绪。
- ML307R AT UART 由单一 owner 管理，不能让多个任务争抢 UART RX。
- 蜂窝状态区分 SIM、注册、附着、PDP active 和有效地址。
- 蜂窝 TLS 使用 ESP 侧证书/主机名验证实现；不能把模组注册或 PDP 有 IP 当成服务器已认证。
- 网络世代变化必须使旧请求/会话授权失效。
- PR #23 包含 ML307R CCLK UTC 偏移解析修复和 HX118 身份任务栈增至 8192 字节的改动。

### 4.5 配网现状与已知待改进项

当前 `wifi_provisioning.c` 在验证候选 Wi-Fi/服务器连接前会关闭 AP，再切换 STA-only 模式。这是 PR #23 的既有行为，不是未来目标。

后续配网升级必须满足：验证服务器时本地配置入口持续可用；失败不丢失页面状态；手机重新连接后可以继续原配置流程；不得因为验证失败重置设备身份或整个配置事务。

## 5. PR #23 相对 fd9459d 的关键变更

PR #23 的 28 个变更文件按类别分为：

### 5.1 生产源码（12）

- `main/Kconfig.ethernet`：增加 Ethernet + Cellular-only 现场 profile 开关。
- `main/adh_local.c`：身份任务栈由 3072 增至 8192，并记录最低剩余栈。
- `main/erp_https.c` / `erp_https.h`：增加有线 HTTPS 连接复用与连接释放接口。
- `main/erp_worker.c`：优先发送持久化回执；适配连接复用和现场 profile。
- `main/main.c`：现场 Ethernet/Cellular-only 启动配置。
- `main/ml307_at.c` / `ml307_at.h`：蜂窝时钟解析相关修复。
- `main/ml307_socket.c` / `ml307_tls.c`：蜂窝 Socket/TLS 适配修复。
- `main/network_manager.c`：现场 Ethernet → Cellular 路由行为。
- `main/wifi_provisioning.c`：现场 profile 的配网启动行为。

具体行为以 PR #23 的精确源码为准；上述分类用于定位，不替代逐文件 diff 审查。

### 5.2 现场发布归档（5）

- `release/huangpu-20261205/README.md`
- `release/huangpu-20261205/SHA256SUMS`
- `release/huangpu-20261205/esp32_002_local.bin`
- `release/huangpu-20261205/ethernet.defaults`
- `release/huangpu-20261205/sdkconfig`

### 5.3 测试变更（11）

- Ethernet generation、HTTPS、link、session。
- ML307 Socket 与时钟解析。
- Network Worker gate。
- Provisioning controller。
- Provisioning session transport。

这些测试证明其覆盖的 host/SDK 边界，不自动证明目标板 Ethernet、ML307R WSS 或物理柜机通过。

## 6. R0 自动化回归入口

主机回归入口：

```sh
cd firmware/esp32/esp32_002_local
python tests/run_all.py
```

当前 runner 编排 25 个顶层命令：

1. `tests/run.sh`
2. `tests/test_adh_runtime.sh`
3. `tests/test_hx118_guard.py`
4. `tests/test_boot_sequence.py`
5. `tests/test_erp_journal.py`
6. `tests/test_event_journal.sh`
7. `tests/test_config_store.py`
8. `tests/test_server_config_contract.py`
9. `tests/test_network_session.sh`
10. `tests/test_ml307.py`
11. `tests/test_ota_isp.py`
12. `tests/test_runtime_random.py`
13. `tests/test_provision_ap_key.py`
14. `tests/test_mock_device_server.py`
15. `tests/test_mutations.py`
16. `tests/test_provision_button.py`
17. `tests/test_provision_wifi.py`
18. `tests/test_provision_portal.py`
19. `tests/test_provisioning_ui.py`
20. `tests/test_provisioning_controller.py`
21. `tests/test_provisioning_local_http.py`
22. `tests/test_ethernet_link.py`
23. `tests/test_ethernet_https.py`
24. `tests/test_ethernet_session.py`
25. `tests/test_wifi_linearization.py`

Runner 源码明确说明：Host simulation results are never hardware acceptance。运行时必须保存每条命令、退出码、完整日志、工具链版本和最终 commit/tree；失败项不得被后续成功项覆盖。

## 7. 真实硬件回归矩阵

下列项目需要在目标 YN038 V1.1 / ESP32-S3 / HX118 / ADH814E / W5500 / ML307R 环境验证。未执行时统一记为 `NOT_RUN`。

| ID | 验收场景 | 观察重点 |
|---|---|---|
| HW-01 | 现场归档镜像身份核对 | 设备读回版本/槽位与归档记录一致；未读回不得声称当前设备仍运行该镜像 |
| HW-02 | 现场构建复现 | ESP-IDF 5.5.6、现场 sdkconfig/overlay、完整构建日志 |
| HW-03 | HX118 冷启动与重连 | USB 枚举、VCP、RX、generation、断开与重新插入 |
| HW-04 | E100 身份资格 | 实际 FW/model/capability、非法响应、错误型号 |
| HW-05 | 40 格坐标映射 | 10×4 每个坐标与实际物理格一一对应；不得只用 Host 向量代替 |
| HW-06 | 单格物理动作 | FC10 发送、ACK、机械表现、结果语义 |
| HW-07 | 未知结果 | ACK 丢失/损坏后 UNKNOWN 持久化；绝不自动重复 FC10 |
| HW-08 | 掉电恢复 | FC10 前后各故障窗口；重启后只恢复报告，不恢复物理动作 |
| HW-09 | W5500 上线 | PHY/link、DHCP、DNS、TLS、服务器认证 |
| HW-10 | Ethernet 故障切换 | 拔线、DHCP 丢失、地址变化后转入 Cellular |
| HW-11 | Ethernet 恢复 | Cellular 工作期间恢复有线，认证成功后再提升 |
| HW-12 | ML307R 真实承载 | SIM、注册、附着、PDP、地址、DNS/TLS、服务器握手 |
| HW-13 | 蜂窝时钟边界 | 正负时区偏移、时间有效性与 TLS 日期验证 |
| HW-14 | 长时间运行 | WSS 尚未实现前，记录旧现场模式的任务栈/堆/连接资源作为对照 |
| HW-15 | 配网中断恢复 | AP 关闭/恢复现状记录；后续新实现验证 AP 持续可用 |
| HW-16 | OTA 断网/断电 | 非活动槽写入、完整性校验、启动回滚和 Recovery |
| HW-17 | 40 格持续回归 | 多次开关柜、并发消息、事件/回执一致性 |

PR #23 的现场归档和一次单格 365 ms 记录可作为历史现场证据；它们不能替代以上完整矩阵。

## 8. R0 当前证据状态

| 项目 | 当前状态 | 说明 |
|---|---|---|
| PR #23 精确源码导入 | **PASS** | 已将精确 head 纳入开发分支 |
| PR #23 现场镜像及配置归档 | **PASS** | bin、SHA256SUMS、sdkconfig、ethernet.defaults、README 均已导入 |
| 全双工架构约束保留 | **PASS** | `ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md` 仍在分支 |
| 旧开发入口/状态报告保留 | **PASS** | `DEVELOPMENT.md`、`FIRMWARE_STATUS.md` 已恢复 |
| PR #23 对象文件匹配记录 | **INHERITED_EVIDENCE** | 来源 PR 描述记录 28 个 main C 对象剥离调试信息后匹配；本轮未重做 |
| 历史 Host：PR23 业务基线在 `62c86ac` | **历史 FAIL** | 2026-12-06 完整 25 顶层命令：20 PASS / 5 FAIL，exit 1，见[历史逐项矩阵及根因](R0_VERIFICATION.md#31-五项失败首错与复现入口)；不声称在 `d870` 或文档 SHA 重跑 |
| 历史 Build：`62c86ac` 黄浦现场 IDF | **历史 PASS** | 2026-12-06 ESP-IDF v5.5.6、归档 sdkconfig/overlay、独立外部构建 exit 0；factory 容量警告保留 |
| 最新 Host：G0.1 `28c0726` | **PASS** | 2026-12-07 全量 25/25、0 FAIL；原五项独立复现并专项复验，Mutation 5/5、负控 PASS；见 [G0.1 执行索引](G0_1_HOST_REGRESSION_EVIDENCE.json#L342) |
| 最新 Build：G0.1 `28c0726` 黄浦现场 IDF | **PASS** | ESP-IDF v5.5.6、原 defaults 顺序、外部构建 exit 0；[现场构建证据](G0_1_HOST_REGRESSION_EVIDENCE.json#L827)保留 factory 告警，不是硬件资格 |
| 历史现场 BIN/hash 与前后完整性 | **PASS** | 历史 SHA 匹配；358 个受控文件源副本前后一致；新构建不是 bit-for-bit 声明 |
| 完整工程资料 | **DOCUMENTED / OWNER_ACCEPTANCE_PENDING** | [工程包](R0_WORKPACKAGE.md)汇总架构、契约、实现、配置和证据；[Closeout](R0_CLOSEOUT.md)已独立复核两份获准公开原包，未来敏感硬件证据未在其范围 |
| W5500 + ML307R 最新整机长稳 | **NOT_RUN** | 历史单项工作能力不替代本轮联合资格 |
| 40 格全量物理映射/动作 | **NOT_RUN** | 现有记录不足以证明全部 40 格均已实测 |
| OTA 断电/Recovery 实机资格 | **NOT_RUN** | 不能以 A/B 设计或 Host 测试代替 |
| R0 完整业务回归资格 | **BLOCKED** | G0.1 已关闭、G0.3 两份获准公开原包已复核；G0.2 真实硬件与 G0.4 Owner 正式验收未完成。见 [Closeout](R0_CLOSEOUT.md)；Recovery 缺件属 R4/发布，不要求在 R0 提前实现，R1 未获授权 |

PR #23 当前没有可核实的 GitHub Actions workflow run 记录。本轮未触发 Actions，也未连接硬件、烧录、操作 COM/eFuse、部署或执行真实开柜动作。

## 9. R0 完成条件

只有全部满足后才能把 R0 标记为 `FIELD_BASELINE_PARITY=PASS`：

1. 精确 PR #23 源码和现场制品完整保留。
2. 现场构建配置可在 ESP-IDF v5.5.6 下复现。
3. 25 项 Host runner 在精确提交上全部通过；每项记录命令、退出码和日志。当前满足软件部分的是 [G0.1 `28c0726` 机器证据](G0_1_HOST_REGRESSION_EVIDENCE.json)，包括五项专项、完整 25/25、Mutation 与现场构建；不覆盖 `62c86ac` 的历史记录。
4. ADH/HX118/E100、ERP 持久化回执、网络路由和 ML307R 的回归结果分别记录。
5. G0.2 形成 [HW-01 至 HW-17](R0_VERIFICATION.md#5-真实硬件验收矩阵)的真实硬件资格结论；宣称 PASS 的项目有目标设备实测证据。
6. 对未执行项目明确保留 `NOT_RUN`，不得用模拟测试或旧提交结果填补。
7. G0.3 记录精确 commit、Tree、构建产物和证据哈希，并形成经授权的保管、访问和独立可取得性结论。
8. G0.4 由 Owner 在 G0.1、G0.2 和 G0.3 证据齐备后正式接受或退回；Agent 不代签。

R0 仍 `BLOCKED`。即使将来通过，也不自动授权改动生产通信协议或部署新固件；只有 G0.4 正式接受后才讨论另行授权的 R1。

## 10. 后续阶段边界

R0 完成后：

- R1 才开始模块化 C 架构重构。
- R2 才开始自主生成 Device Instance ID、首次 enrollment、密钥握手和配置流程改造。
- R3 才将生产通信从 polling 全量替换为 WSS 全双工；不得保留 HTTP polling 生产回退。
- R4 才完成 A/B OTA、签名发布策略和 Recovery 资格。
- R5 才执行整机集成与长期现场资格。

**硬约束：后续阶段必须持续运行本文件定义的业务回归。任何通信或模块重构都不得降低 PR #23 已有柜机业务能力。**
