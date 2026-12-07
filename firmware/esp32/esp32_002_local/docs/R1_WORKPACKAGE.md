# ADH-R1-20261207 — 全双工通信、网络基础设施、OTA 与远程调试统一工程包

**状态：OWNER_AUTHORIZED_FOR_IMPLEMENTATION；FIELD_HARDWARE_QUALIFICATION=DEFERRED_TO_FIELD。**

本文件是 R1 唯一权威实施工作包。Owner 于 2026-12-07 明确调整目标：不再先做泛化模块化、再把通信/OTA/现场资格拆成多个阶段；而是在一个完整工作包内，交付下一版可用于现场部署和调试的固件及配套服务端能力。

**不拆成 R1.0、R1.1、R1.2 或多个相互等待的子工作包。** 下文的工作顺序只是同一工作包内部的工程依赖，不形成独立交付、独立审批或阶段性 PASS。目标是减少重复交接和上下文损耗，同时保留原分包计划预期的最终功能与验收结果。

## 0. Owner 决策 — ESP32 OTA 不实施固件发布者认证（2026-12-08）

Owner 明确决定：本项目不建设固件发布者身份认证体系。**ESP32 应用 OTA（manifest kind=1）不使用 RSA、公钥/私钥、数字签名、PKI 或外部发布策略 Header。** 不生成、索取、保存或配置正式 OTA 签名密钥；不得继续把发布密钥作为正式构建门禁。

本决定是有意识的项目范围取舍：设备通过现有已认证 WSS 会话接收 OTA_AVAILABLE，通过现有 TLS/HTTPS 下载镜像；设备检查 manifest 字段、目标型号、版本/计数器、精确长度和 SHA-256。SHA-256 只检测镜像相对于 manifest 的传输/存储不一致，**不证明发布者身份，也不能抵御同时替换 manifest 与镜像的服务器侧篡改**。本项目接受这一限制，不得将其描述为签名认证、可信发布证明或供应链安全。

本决定只适用于 ESP32 应用 OTA 的 kind=1。STC ISP 的 kind=2 路径仍保持 `NOT_SUPPORTED`，不得借此启用实际 STC 写入，也不得把 kind=1 的简化 Manifest 用于 STC ISP。现有设备身份认证、WSS 会话、TLS/HTTPS、物理动作约束、A/B 更新和启动回滚继续保留；不另行扩张安全架构。


## 1. 精确基线与决策依据

| 项目 | 固定事实 |
|---|---|
| 仓库/工作分支 | HoshiriAki/adh-esp32 / esp32-integrated-development |
| 本工作包输入 HEAD / Tree | 9abd76434f0b442eeb4837c77c2dccf56b565c1657db0df770e601c72294bc1e / cdc25b9756ccbea5095ec7bcd88e4510cb39f08a11e3837c359b973588e0af68；该提交只承载 R0 文档与证据，不是新的固件运行资格 |
| 最新 G0.1 软件资格主体 | 源码 28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc；Tree 33d8d2840f7bbad97bed95219db7cf8ce0b4fd7d6b11af395abce2687c590c6a |
| 现场业务兼容基线 | PR #23 source d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc；现场应用 SHA-256 f3a1c62c766ab764c4d65dec2bf64dadd600b8bf5a3e11e9f033a35d407ba4bc |
| 已批准全双工约束 | [ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md](ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md) |
| 现状与配置证据 | [通信基线](R0_COMMUNICATION_BASELINE.md)、[配置契约](CONFIGURATION.md)、[配置矩阵](R0_CONFIGURATION_MATRIX.md)、[OTA设计](OTA_DESIGN.md)、[架构](ARCHITECTURE.md) |

G0.1 的 Host 25/25、Mutation 5/5、负控和 ESP-IDF v5.5.6 黄浦 profile 构建 PASS，只绑定上述精确源码。R1 任何源码、测试、配置、协议或 SDK 变更均须以新 SHA 重新执行受影响验证；不得继承 G0.1 PASS。

PR #23 保持 OPEN / Draft，不修改其 Head、Base 或历史。PR #23 的 polling 是历史业务行为回归输入，不是下一版生产通信方案。

## 2. R1 唯一目标

交付一版以 **WSS 全双工为唯一生产业务通信通道**、具备完整网络自动切换能力、ESP32 OTA 更新与恢复、远程诊断调试能力，并将正式产品功能默认启用的 C / ESP-IDF 固件；同步完成必要的 Server SDK / 服务端协议适配、测试、构建、证据和现场交接材料。

R1 不再承担与目标无关的全面代码重组。只有为实现单一 owner、全双工通信、网络状态机、OTA 和远程调试所必需的模块边界调整才属于本包。不得为了“模块化完成度”大规模改写稳定业务代码。

## 3. 不可改变的业务与物理语义

以下要求是兼容约束，不是可优化项：

1. 保留 PR #23 已有的 YN038 V1.1 / ESP32-S3 / HX118 / ADH814E / E100 业务链路、身份与能力校验、10×4 坐标、Modbus RTU、FC10 参数和响应校验。
2. ADH 物理控制仍只有一个 owner；物理动作串行执行。不得由 WSS reader、网络回调、OTA 或远程调试线程直接操作 HX118、Modbus 或柜门。
3. 物理动作前必须持久化执行意图/UNKNOWN，再执行最终 guard 和单次 FC10；结果必须持久化。可能已发送但结果不明时保持 UNKNOWN，只允许恢复和补报，不自动重发物理动作。
4. 传输 ACK、命令接收 ACK、命令接受 ACK、物理控制器 ACK、机械状态和服务端结果 ACK 必须分开表达。不得将其中任一种 ACK 冒充机械开门成功。
5. 重复、乱序、过期、取消、丢 ACK、重连、换网和设备重启不得造成重复物理执行。
6. 业务状态、配置快照、ERP 操作记录和事件 outbox 继续保持各自单一写权威；网络断开不能清除待补报结果或重置业务流程。
7. 保持 C + ESP-IDF；不引入 Rust，不改变设备 GPIO/电气假设，不擅自修改真实柜机、生产凭据或生产服务器数据。

## 4. 全双工通信：设备与服务端一起完成

### 4.1 唯一生产通道

- 使用经 TLS 认证的持久 WSS 连接承载双向业务消息。
- 设备与服务端均可在任意时刻主动发送应用消息；不得依赖周期性请求取任务。
- 生产运行时删除/断开 HTTP polling、long-polling 和任何等价领单循环；不保留自动 polling fallback、legacy 自动降级或隐藏的备用任务调度器。
- WSS 不可用时，设备进入明确的 disconnected/recovering 状态，保留 durable command/result/event，按退避策略恢复连接；不得改走 HTTP 取任务。
- HTTPS 只可作为 OTA 大文件传输等明确用途的独立数据流，不得借此恢复任务轮询。

### 4.2 消息与会话契约

R1 必须冻结并实现版本化 wire schema，至少包含：

- protocol/schema version、message type、唯一 message ID；
- device instance / 设备目标身份；
- boot epoch、session ID、network generation 或等价 fencing 字段；
- creation time、expiry/deadline、correlation ID；
- command ID / idempotency key（适用时）；
- 有界 payload、长度、分片策略和认证完整性保护。

实现下列消息族及其明确状态转换：HELLO / SESSION_ESTABLISHED、COMMAND_DELIVERY、COMMAND_RECEIVED、COMMAND_ACCEPTED、COMMAND_STATE、COMMAND_RESULT、RESULT_ACK、COMMAND_CANCEL、DEVICE_STATUS、HEARTBEAT、CONFIG_UPDATE、OTA_AVAILABLE、OTA_STATUS、SYNC / SYNC_RESULT。

必须定义最大帧、最大队列、最大解析深度、分片/重组上限、超时、背压、乱序与重复处理、未知版本处理和资源耗尽行为。不得根据不可信长度无限分配内存。

### 4.3 持久投递与恢复

- 服务端先持久化命令，再通过 WSS 投递；服务端保存未确认投递和结果状态。
- 设备先持久化接收状态，再回传 durable receipt；业务接受与物理执行资格分别判断。
- 设备持久化物理结果，服务端 durable commit 后发送匹配的 RESULT_ACK；设备验证对应 ID/session/fencing 后才清除 pending result。
- 重复命令只返回已有状态或结果，不创建第二次物理动作。
- 每次 WSS 重连执行状态同步和结果补报；SYNC 是 reconciliation，不得伪装成批量取任务。
- 断线、换网、服务端重启或设备重启不重置业务流程，不丢失已持久化状态。

### 4.4 身份与安全握手边界

- WSS 必须完成服务器认证、设备认证和新会话 fencing；不得仅凭 TCP/TLS 建连就认为业务会话 ready。
- 遵守 Owner 已提出的约束：不得在固件中硬编码某个服务器实例身份；使用受审查的 TLS 信任链与密钥握手/挑战响应完成认证和会话建立。服务器 origin、设备身份、业务 site 和密钥必须是不同概念。
- 只实现建立全双工连接所必需的身份/密钥握手边界，不借 R1 扩张为无关的账号、租户或组织身份系统。不得自行发明未经审查的密码算法或在日志/仓库中输出密钥。
- 配网 AP 与 ERP uplink 验证相互独立：验证服务器不得意外关闭配置 AP；手机重连后继续原配置流程；验证失败不得清空已保存的配置进度。

## 5. 网络基础设施：统一管理全部已支持承载

### 5.1 默认优先级与启用策略

默认优先级固定为 **Ethernet（W5500） > Wi-Fi STA > Cellular（ML307R）**。正式产品 profile 中，所有已支持承载默认启用；目标 YN038 profile 必须包含其已确认的 W5500 配置。Wi-Fi STA 不再因旧 profile 默认策略而静默禁用，蜂窝也不再因 cell_cfg.enabled 缺省为 0 而关闭。

“默认启用”表示运行时会主动管理并尝试使用该能力，不代表硬件存在、SIM 已注册、凭据已配置或链路已经可用。硬件/配置缺失必须报告 ABSENT、UNCONFIGURED 或 UNAVAILABLE，不能伪造在线，也不能阻止其他承载继续工作。GPIO、SPI、UART 和板级配置只使用已核实的目标 profile；禁止把某块板的引脚值复制成通用默认值。

### 5.2 单一 Network Manager

Network Manager 是唯一承载选择与切换权威，至少实现：

- Ethernet、Wi-Fi STA、Cellular 三种承载的统一状态模型；
- PHY/link、DHCP/PDP、IP、DNS、可信时间、TLS、WSS authentication、SYNC、业务 READY 的分层状态；
- active/candidate 路由、优先级、健康检查、退避与抖动、切换迟滞、链路 flap 处理；
- network generation 递增与旧 socket/session fencing；
- 旧承载恢复后重新认证、同步并按优先级提升；
- 连接中断只重建 transport/session，不重启整个业务流程，不清空配置，不重放物理动作。

Ethernet 恢复后须先完成新承载认证和同步，再提升为 active；不得仅凭 link-up 就切换。旧链路失效后不得继续使用其 session 授权。

### 5.3 ML307R 与 Wi-Fi

- ML307R 必须具备持续双向流式传输能力，不能将现有短连接 AT HTTP request/post 实现冒充 WSS。
- 明确 UART owner、socket owner、接收事件循环、缓存边界、TLS/证书/hostname/时间验证、keepalive、关闭与重连语义；不得因蜂窝 TLS 证据不足而降级为不验证证书的连接。
- Wi-Fi STA 默认参与网络优先级；维护 AP 是独立本地配置接口。服务器验证、WSS 重连、网络切换不得关闭 AP 或重置配置向导。
- 不擅自写入 CGDCONT、APN、SIM 或 PDP 配置；只有在有明确模组文档和必要需求时才扩展。现有不支持的配置必须清楚报告，不得忽略后宣称联网成功。

## 6. OTA：默认启用的 ESP32 更新与恢复闭环（无发布者认证）

### 6.1 明确的 Owner 决策

ESP32 应用 OTA（kind=1）不进行固件发布者认证。删除 RSA/PKI/数字签名/公钥 pinning/私钥签名和外部 Release Policy Header 的要求。正式构建不得要求 `ADH_OTA_RELEASE_HEADER`、`OTA_RELEASE_PUBLIC_KEY_PEM` 或任何发布密钥输入。

这是本项目明确接受的范围取舍：已认证 WSS 会话负责设备与业务服务器之间的会话；TLS/HTTPS 负责连接到配置的服务器并保护传输；SHA-256 负责检测下载字节是否与 manifest 声明一致。SHA-256 **不是发布者认证**。若服务器或镜像存储被控制，攻击者能够同时替换 manifest 与镜像并重算 SHA-256；本项目不针对该场景建设额外认证体系。不得把无签名 OTA 描述为防篡改或发布来源可信。

本决定只针对 ESP32 应用 OTA kind=1。STC ISP kind=2 仍保持 `NOT_SUPPORTED`，不在本次改造中启用或复用新的 ESP32 Manifest。

### 6.2 默认启用与更新通知

- 正式固件默认启用 OTA service、WSS `OTA_AVAILABLE` 通知接收、版本检查、镜像下载、完整性校验、状态上报和 A/B 安装；不依赖烧录时额外提供隐藏开关或密钥。
- OTA_AVAILABLE 通过现有 WSS 控制通道到达；镜像通过现有、已验证 TLS 的 HTTPS 数据流下载。不得恢复 HTTP manifest polling、long-polling 或其他领单机制。
- OTA 只接受当前已认证设备会话所关联的服务端通知；目标设备、硬件型号、版本和维护状态必须匹配。这里的会话认证是现有设备通信能力，不是固件发布者签名。
- Manifest 使用无签名 JSON 契约，字段为 `kind`、`release_counter`、`image_size`、`model`、`target`、`version`、`url`、`sha256`。不包含 `signature`，不允许设备或 SDK 继续要求该字段。
- `target` / `model` 从已核实的 YN038 硬件 Profile 和现有设备身份数据取得；不得照抄示例值。版本从真实固件构建元数据取得。
- `release_counter` 仅作为正常版本序列/防止误降级的运行元数据，不是安全边界。首个 R1 候选以 1 为起始序号，后续每个发布镜像递增；设备比较 manifest counter 与当前运行镜像 counter。不得要求 Owner 提供独立批准计数器或外部策略文件。
- 设备在安装前校验 kind、target、model、版本、counter、长度上限和 URL；下载期间计算 SHA-256，最终长度与 manifest 不一致或摘要不一致即丢弃非活动槽中的本次下载并报告失败。
- C 与 Node SDK 可以保留现有 392-byte `ADHUPD1` canonical encoding 以便跨语言字段一致性测试；该编码不再签名，任何文档、函数名或测试都不得声称它证明发布者身份。

### 6.3 安装、启动确认与恢复

- 下载只写非活动 OTA slot；严格验证精确长度、SHA-256、ESP-IDF 原生镜像格式、芯片兼容性、项目名和版本后才提交 boot partition。
- 保留 active slot 不变；下载中断、网络 generation 改变、长度错误、摘要错误或目标不匹配不得破坏当前可启动镜像。
- 下次启动进入 pending-verify 后运行有界健康检查；只有健康确认后才激活业务 worker。失败或超时触发原生 rollback，并上报真实状态。
- OTA 状态必须区分 announced、downloaded、integrity_checked、boot_committed、pending_verify、healthy、rolled_back、failed；不得把 boot_committed 冒充 healthy，也不得把 SHA 检查称为发布者认证。
- OTA 下载恢复可采用经验证的断点续传，或安全地丢弃未完成的非活动槽下载后重新开始；不得复用未经校验的部分内容。
- 更新期间必须绑定当前 network generation、WSS session generation 和同一 manifest；换网或会话失效时中止当前下载/安装事务，恢复后重新同步，不重置业务流程。

### 6.4 维护条件与明确边界

- 自动更新必须通过 WSS OTA_AVAILABLE 明确触发，并且设备处于维护窗口：无正在执行的物理动作、无未解决 UNKNOWN、无未提交关键结果、维护 lease 已取得、目标槽和分区布局已确认。条件不满足时延后并上报原因，不强行重启。
- 常规 OTA 只更新应用，不修改 gateway_cfg、NVS 凭据、分区表、bootloader 或 eFuse；不得调用 erase_flash。
- 当前应用超过 1 MiB factory 槽，禁止默认 factory flash；不得把 OTA slot 容量当作 Factory Recovery 可用的证明。
- R1 不猜测 STC ISP 协议或电气启动条件。实际 STC 写入在协议、电气与恢复路径被证实前继续 NOT_SUPPORTED。
- Secure Boot、Flash Encryption、eFuse anti-rollback 等不可逆硬件配置不随“默认启用”自动烧录；它们不是本次 OTA 需求，不得扩张为 R1 门槛。

## 7. 远程调试：默认启用，安全地可观测、可诊断

远程调试复用已经认证的 WSS 会话，不新增公网监听端口、不开放 Telnet/SSH/明文 HTTP，也不依赖用户临时插入串口才能取得基本诊断信息。

### 7.1 默认诊断能力

- 设备启动、重启原因、固件版本/build ID、运行时长、活动槽与 OTA 状态；
- Ethernet PHY/link/IP/DNS、Wi-Fi STA/RSSI、ML307R SIM/注册/PDP/IP/信号状态；
- WSS 连接、TLS/认证失败原因、session/network generation、重连计数和最近错误；
- heap/minimum free heap、任务栈水位、任务健康、队列占用、事件 outbox 和 pending result 数量；
- HX118 USB/VCP 世代、E100 身份/能力资格、Modbus 最近错误；不得把诊断探测变成物理开柜动作。

### 7.2 远程命令边界

默认启用的远程调试命令只允许有明确白名单、身份/权限、request ID、expiry、审计结果的诊断操作，例如：

- 获取只读状态快照；
- 分段获取有界日志；
- 请求非致动健康探测；
- 在有限时间内调整运行日志等级；
- 请求安全重启（仅在物理执行已 quiesce、无 UNKNOWN 风险、关键结果已持久化时）。

禁止任意 shell、任意代码执行、任意内存读写、任意文件访问、任意 Modbus/FC10、开柜、NVS 擦写、eFuse、Factory flash 或远程改写 OTA 目标/镜像地址/版本元数据。远程调试不得成为第二套物理控制 owner。

### 7.3 日志与隐私

- 采用结构化、有界 ring buffer；每条记录含 boot ID、单调序号、组件、级别、事件类型和可用的 UTC/时间可信状态。
- 日志分块上传，使用 chunk ID/sequence/ACK 支持断线续传；上传失败不能阻塞控制任务或覆盖未确认业务结果。
- 默认运行日志保持可用于诊断的 INFO/事件级别；远程临时提高详细级别必须有期限和资源上限，自动恢复。
- 严禁记录密码、token、密钥、完整认证头、NVS 原始内容；SIM/设备唯一标识按最小必要原则脱敏。
- 诊断请求、日志上传、权限拒绝和远程动作均留下可追溯审计记录。

## 8. 正式功能默认启用矩阵

R1 将产品功能默认值统一调整为启用，不再沿用“代码已实现但默认关闭，必须烧录时额外配置才能使用”的状态。

| 能力 | R1 默认值 | 约束 |
|---|---|---|
| WSS 全双工生产通信 | ENABLED | 唯一生产业务通道；polling fallback 永久关闭 |
| W5500 Ethernet | ENABLED（目标 YN038 profile） | 仅使用该板已核实的引脚/硬件配置 |
| Wi-Fi STA | ENABLED | 网络优先级第二；凭据缺失时报告未配置，不伪造连接 |
| ML307R Cellular | ENABLED | 网络优先级第三；模组/SIM/PDP 不可用时报告原因 |
| 自动选网、故障切换、恢复 | ENABLED | Ethernet > Wi-Fi > Cellular；单一 Network Manager |
| 事件与设备遥测 | ENABLED | 有界队列、durable ACK、不能阻塞物理控制 |
| ESP32 OTA | ENABLED | 无签名；必须通过 manifest、目标/版本、长度和 SHA-256 完整性检查；安全维护条件不满足时延期 |
| 远程诊断/调试 | ENABLED | 仅经认证 WSS 和白名单命令 |
| 维护 AP / 配网恢复 | ENABLED（按维护流程可用） | uplink 验证不得关闭 AP 或重置向导 |
| 本地实验 HTTP（private_lab） | DISABLED | 明文实验入口不是远程调试，不得暴露公网 |
| ADH STC ISP 实际写入 | NOT_SUPPORTED | 等待真实协议、电气与恢复资格；不能伪装启用 |
| Secure Boot / Flash Encryption / eFuse | 不自动变更 | 不可逆硬件操作需要独立授权 |

缺省配置迁移必须保持已有合法凭据和配置，不擦除 NVS、不重建完整分区、不覆盖用户配置。旧设备缺少新字段时通过版本化、原子、可审计的配置迁移设置新默认值；迁移 ACK 丢失时先读取 revision/状态对账，不盲目重复写入。功能“默认启用”不代表跳过硬件检测、认证、授权或安全维护条件。

## 9. 测试、构建与软件验收

硬件资格不作为 R1 实现完成的前置门槛，但 R1 不能因此减少软件、协议、模拟器和构建验证。

### 9.1 全双工与服务端

- Server SDK / 服务端 durable queue、推送、结果 ACK、OTA 与诊断消息契约测试；
- 设备与服务端同时发送/接收、服务端推送与设备上报并发；
- duplicate、out-of-order、expired、cancel、lost receipt ACK、lost result ACK、stale session、server restart、device restart；
- backpressure、满队列、最大帧、碎片、恶意长度、非法 JSON/编码、未知 schema；
- 静态检查证明生产固件没有 polling/long-polling 入口或自动 fallback。

### 9.2 网络

- Ethernet/Wi-Fi/Cellular 各自的 transport fake 与统一 WSS 集成测试；
- Ethernet → Wi-Fi → Cellular 以及恢复反向提升；
- DNS、TLS 证书/hostname、无效时间、认证失败、半开连接、link flap、socket close、PDP 丢失、重连退避；
- 网络切换期间业务状态、pending result、event sequence、配置向导状态不丢失；
- 资源压力与长时间双向数据模拟，测量 heap、栈水位、队列和连接资源。

### 9.3 OTA

- 官方 YN038 构建不需要 RSA 密钥、公钥 Header、私钥、签名工具或外部 Release Policy 输入；必须在没有任何 OTA 签名材料的环境中成功构建。
- 无签名 Manifest 的 C / Node SDK 字段、类型、边界和 canonical encoding 交叉测试；不得存在 kind=1 RSA sign/verify 调用。
- 错误 kind、target/model 不匹配、旧 release_counter、版本不匹配、非法 URL、size/hash 格式错误、截断/多余字节、镜像 SHA-256 不匹配、TLS/hostname/redirect 错误。
- 验证只有镜像字节与 manifest SHA-256 不一致时才因完整性失败；不声称 SHA-256 能证明 manifest 发布者身份。
- inactive slot 写入、下载中断、网络 generation 变化、boot commit 失败、pending verify、health timeout、rollback。
- 证明 active image、配置分区、事件/业务持久化不被不当修改。
- OTA_AVAILABLE 经 WSS 到达；证明生产路径没有 HTTP manifest polling / long-polling。
- Server SDK Manifest 生成、镜像长度/摘要检查与固件 C parser/canonical encoding 一致。

### 9.4 远程调试

- 未认证、权限不足、过期、重复、重放和错误 session 请求必须拒绝；
- 远程诊断不能触发 FC10、清除 UNKNOWN、修改身份/信任根或写入 NVS；
- 日志有界、分片、ACK、断线恢复、脱敏和高负载不阻塞测试；
- 白名单之外的 shell/文件/内存/物理动作请求必须拒绝。

### 9.5 统一回归与构建

- 对新 R1 源码 SHA 执行完整 Host 回归、Mutation、负控、Server SDK 测试和 ESP-IDF v5.5.6 目标 profile 构建。
- 保留 G0.1 原始 25 项集合；测试新增/调整必须说明原因，不得删除断言、缩小用例、放宽编译器警告或以 mock 成功代替真实实现。
- 新制品绑定 source commit/tree、sdkconfig/defaults hash、toolchain、partition table、ELF/BIN size/hash 和构建日志。
- 新源码必须检查任务栈/堆/队列预算；不以猜测为理由统一增加栈或无限扩大缓冲区。

## 10. 证据记录：本工作包的强制交付，不允许再次丢失过程

R1 的每次测试、构建、协议演练、修复复验均必须产生机器可读、不可覆盖的记录。不得只在聊天中报告 PASS。

每个 run 至少绑定：

- 唯一 run ID、workpackage ID、测试 ID；
- source commit/tree、profile、配置摘要、工具链和依赖版本；
- 实际执行命令、执行者、开始/结束 UTC、退出码；
- stdout、stderr、原始日志和测试产物的路径、大小、SHA-256；
- 预期、实际、结果状态、失败首错、未覆盖项；
- 关联的修复 commit 与新的复验 run ID（不得覆盖首次失败）。

强制规则：

1. 每次执行使用全新输出目录和 run ID；若目标目录已存在则拒绝覆盖。
2. FAIL 原始日志、失败产物和首错必须保留；修复后使用新 run 复验，不能把原 FAIL 改写为 PASS。
3. 所有验证器必须确认必需日志、结果文件、命令数、退出码和来源绑定；缺少验证器、缺少日志或提前退出一律 FAIL/INCOMPLETE，绝不允许“验证器缺失仍 PASS”。
4. 禁止用 shell 的 || true、忽略退出码、只解析成功标记或从缺失记录推导 PASS。
5. Manifest 采用追加式父子链，记录每次 run 的 source 与 artifacts；不覆盖历史记录，不合并不同执行的同名结果。
6. 任何无法判定的执行结果标 UNKNOWN；任何未执行项标 NOT_RUN；不得用 NOT_APPLICABLE 替代未完成工作。
7. 现场记录必须额外绑定设备/板卡/接线、镜像 SHA、活动槽、网络环境、操作者、实际观察和原始附件；不得从源码配置推断实机状态。

已有 R0 证据保持原样。已发现的最终 Manifest 完整取回复验差异也必须如实保留：当前最终 Manifest 含 13 个对象记录，而既有 CUSTODY-PUBLIC-READBACK 记录证明下载 9 个对象；不得声称最终 13 个对象均已完成独立取回复验。此项证据补齐不阻塞 R1 实现，但必须在最终证据报告中关闭或明确保留。

## 11. 硬件资格：明确延期至现场，不在 R1 前置阶段执行

Owner 明确决定：HW-01 至 HW-17 的真实硬件资格不作为 R1 开始或软件实现完成的门槛，统一留待现场执行。

- R0 原矩阵中的 HW-01 至 HW-17 仍保持 NOT_RUN；不将它们改成 PASS、WAIVED 或 NOT_APPLICABLE。
- R1 的 Host、Server SDK、模拟 transport、故障注入和 ESP-IDF 构建照常执行。
- R1 交付状态允许为 IMPLEMENTATION_COMPLETE / FIELD_QUALIFICATION_PENDING；不得标记 FIELD_QUALIFIED、PRODUCTION_QUALIFIED 或 HARDWARE_PASS。
- 现场使用 R1 精确镜像重新绑定硬件、网络、分区、活动槽和测试记录；旧固件的硬件观察不能替代新固件资格。
- 现场发现新问题时，保留首次失败和设备状态，形成同一 R1 工作包内的修复/复验记录；不能覆盖旧证据或盲目重试物理动作。
- 现场操作、生产服务访问、Flash/NVS/eFuse、真实柜门操作仍按当时实际环境和 Owner 授权执行；本文件不提供任何具体烧录或开柜命令。

现场最低验收覆盖：WSS 双向并发；Ethernet/Wi-Fi/Cellular 实际承载与切换恢复；AP 配网连续性；远程诊断与日志取回；ESP32 OTA 更新/健康确认/回滚；40 格物理动作、UNKNOWN 和持久回执；断网/重启恢复与长稳。最终结果绑定 R1 精确镜像 SHA。

## 12. 单一交付物与完成定义

同一个 R1 WorkPackage 一次性提交：

1. 设备端 C/ESP-IDF 全双工 WSS、Network Manager、OTA、远程诊断实现；
2. 配套 Server SDK / 服务端 durable delivery、ACK、OTA 和诊断协议适配；
3. 版本化协议/配置迁移/默认启用策略文档；
4. 完整 Host、Server、Mutation、负控和目标 profile 构建结果；
5. 新固件 ELF/BIN、partition/profile 元数据和 SHA-256；
6. 追加式、可独立复核的机器证据与首次失败记录；
7. 现场升级/回退边界、诊断方法和 HW-01 至 HW-17 的现场采集模板；
8. 一份最终 R1 工程报告，明确已完成、未执行、UNKNOWN、风险和现场待验收项。

### R1 实现完成判定

只有当全双工唯一通道、网络承载与自动切换、默认启用策略、ESP32 OTA 完整性与恢复闭环、远程诊断、业务兼容、Server SDK 适配、软件回归、目标构建和证据链全部达到本文件要求，才可记：

- R1_IMPLEMENTATION=PASS
- R1_FIELD_QUALIFICATION=DEFERRED_NOT_RUN
- R1_DELIVERY=FIELD_CANDIDATE

不得因为硬件测试延期而阻塞软件工作包完成，也不得把软件工作包完成冒充现场资格或生产发布许可。

## 13. 范围外事项与停止条件

明确不纳入本次 R1：全面重构所有 C 模块；与全双工握手无关的完整组织/租户身份系统；未经协议/电气验证的 STC 实际 ISP 写入；未知设备上的分区表迁移或 Factory flash；不可逆 eFuse/安全启动配置；未经 Owner 授权的生产部署。

出现以下情况时停止对应动作并保留证据，不得静默绕过：物理结果 UNKNOWN；身份/密钥或 TLS 验证失败；network/session generation 不一致；配置提交不确定；目标分区/活动槽未知；OTA manifest 字段不合法、target/model/version/counter 不匹配或镜像长度/SHA-256 不符；队列/存储损坏；证据来源或源码 SHA 不匹配。可继续不依赖该项的独立工作，但不得把受阻功能标记为已完成。

**最终原则：一个 R1、一个完整交付候选、一套设备与服务端全双工通信、一套网络权威、一套 OTA 与远程诊断路径；软件工程先完成，真实硬件资格在现场完成。**
