# ESP32 固件现状、设计与默认配置详细报告

**报告日期：2026-12-06（Asia/Hong_Kong）；审计方式：以 `fd9459d` 为精确固件基线进行只读核对。**

> 本文是 `esp32-integrated-development` 新开发分支的起始状态快照，后续开发统一在此分支进行，参见[开发入口与约定](../../../../DEVELOPMENT.md)。文中“最新”及测试结果均指报告日期的固件基线，不会自动成为后续提交的资格证明。创建整合分支与归档文档不代表新一轮实机验收或生产发布。

## 0. 先给结论

当前工程已不只是串口转发或演示界面，而是一套面向 ESP32-S3 的网关固件：包含 ADH/E100 单一控制链路、USB Host、配置事务、手机本地配网、Wi-Fi/蜂窝及可选 Ethernet、服务器会话、执行回执、防重复执行、事件日志与有门禁的 OTA。

但必须将四件事分开：**代码已集成 ≠ 默认启用 ≠ 某块板已配置 ≠ 最新版本已完成整机验收。**

- 来源固件分支对应开发中的 **OPEN / Draft PR22**；本整合开发分支独立于该 PR，不表示已合并或形成量产 Release。
- **此前 ESP32 单板及蜂窝模组的工作能力、参数读回已经得到你的明确确认。** 本报告保留这项历史已验证结果，不会因最近的软件任务写了 NOT_RUN 就否定它。
- 最新代码有主机/消毒器/SDK/交叉构建资格记录；本次汇报没有重跑这些测试，也没有连接设备、查询实际 NVS 或读出当前设备固件版本。
- 因而，**当前实际板子运行哪个提交、实际 SSID/身份/蜂窝开关/波特率是什么，不能从源码默认值推断。**

## 1. 版本与取证范围

| 项目 | 本次核对结果 |
|---|---|
| Repository / PR | [HoshiriAki/adh-esp32 PR22](https://github.com/HoshiriAki/adh-esp32/pull/22)，OPEN / Draft |
| 后续开发分支 | `esp32-integrated-development` |
| 源码来源分支 | `w5500-lite-ethernet-20` |
| 固件代码基线提交 | `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a` |
| 固件基线 Tree | `d0da89f7a90e21a72d10f48fc200f99a80ba9f868ec39322f71f2d7503d6bd27` |
| 直接 Parent | `c7385b2b442be83542418fb47b15e3aecaabcf4d93029d2c231850b93c301689` |
| 最新提交时间 | 2026-12-04 23:16:55 +08:00 |
| 基础分支 | `feature/esp32-softap-provisioning-15`，PR16 基线 `92c77a6…` |
| 本次审计输入 | 从最新提交导出的 ESP32 工程和 SDK 共 252 个文件，逐文件 SHA256 留档 |
| 工作区策略 | 新开发分支使用独立 worktree，完整继承上述固件基线；原分支及工作区保留，不重写历史 |
| 实际设备状态 | 本次未读取，不能断言已烧录最新提交 |

最近的重要演进：`58cbc52` 修复 Wi-Fi 提升边界；`61d64ac` 修复 Ethernet 提升边界；`c7385b2` 统一 Cellular lease 与 native 默认网卡事务；`fd9459d` 保留 CONNECTED 事件之前已经得到的有效 DHCP 证明，避免 GOT_IP 丢失造成错误不可用。

## 2. 总体设计：单一所有者，而不是堆叠多个运行时

```text
Config Store / 已预置身份与凭据
        │
        ├── 手机配网 Owner ── 临时 AP / 扫描 / 候选验证 / 原子保存
        │
        ├── Wi-Fi ──────────┐
        ├── W5500（可选）───┼── Network Manager ── Server Session ── ERP Worker
        └── ML307R UART2 ───┘                         │              │
                                                    │              ├── 执行/回执日志
                                                    │              ├── 事件日志 / 遥测
                                                    │              └── OTA 协调
                                                    │
       实验本地 HTTP ────────────────────────────────┴── 统一控制入口
                                                                   │
                                                       ADH 身份 / bus mutex
                                                                   │
                                                       USB Host → HX118 → ADH/E100
```

这里的“单一”是指控制权不重复：

- **Config Store** 是业务配置快照的唯一活动权威，不混读旧 NVS 形成两套身份。
- **Network Manager** 是路由、统一 generation 和网络认证状态的唯一裁决者。
- **Server Session** 统一主动与候选会话的协议编码、ACK 校验和有限 lease。
- **ERP Worker** 串行推进轮询、会话、回执与恢复，不由每条网络路径直接驱动物理操作。
- **ADH 控制 owner** 负责总线互斥、身份确认及唯一控制出口；本地 HTTP 与 ERP 不能各写一套 Modbus 发包路径。
- **ML307R owner** 独占 AT UART；TLS/OTA 期间不会有第二个 reader 抢数据。
- **配网 owner** 暂停现有消费者并持有维护/写入 lease，不另建第二套永久网络或配置系统。

## 3. 已经集成的业务功能与运行流程

### 3.1 启动不是一上电就取命令开柜

顺序为：安全随机源/LED → 默认NVS与配置分区 → Config Store/Event Journal → 固定startup revision → ADH runtime owner → 根据实际USB tuple启动HX118 → 可选Ethernet及Wi-Fi → 创建但park ERP worker → 串口配置与配网owner → OTA pending-verify本地健康确认 → activate ERP/物理按键 → 条件启动lab HTTP。

有效空配置是可维护的onboarding状态，不用panic或擦NVS掩盖；但缺业务身份/ERP配置时不能取命令。健康确认检查本地软件初始化，不要求服务器可达或ADH已插入；它不是外设/机械验收。首次配置portal可以在健康确认前存在，但实验开柜HTTP与ERP动作不能提前开放。

启动依据：[main装配与激活顺序](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/main.c#L59-L184)。

### 3.2 HX118、ADH与E100物理控制

| 项目 | 已实装设计 |
|---|---|
| USB桥 | ESP32-S3 USB Host直连HX118/VCP；含CH34x/CP210x/FTDI支持；必须配置真实VID/PID/interface，禁USB hub |
| 串口 | HX118下游9600 8N1；与ESP调试串口/蜂窝UART不同 |
| ADH确认 | Modbus unit1；FC03从0x0004到0x0010读13寄存器，CRC/地址/功能码/长度校验 |
| E100资格 | FW=0x0105、MODEL=0x0814、CAPABILITY=0x079F，严格匹配 |
| 控制范围 | 10行×4列共40格；只按E100映射，不向HTTP暴露任意raw24/任意Modbus写入 |
| 唯一动作 | FC10从0x0109写3寄存器，脉冲固定200ms；请求15B、ACK8B |
| 超时/冷却 | RTU500ms；USB TX250ms；可能已发后施加200ms hold+200ms cooldown |
| 资格重验 | 背景每10秒探测，实际动作前仍重新确认；USB generation防止重插继承旧权限 |
| 执行出口 | ERP和lab HTTP都进入同一ADH/bus/USB guard，不存在两个无关开锁driver |
| 结果 | accepted、not_sent、unknown、busy、rejected分别处理；accepted只表示控制器ACK，不表示门已打开 |

guard在身份确认后执行，并在持transport mutex、紧邻唯一USB OUT前再执行。发送前失效则不发；提交后ACK丢失或结果歧义保留unknown，不自动重发脉冲。维护释放会清除ADH资格，后续重新探测。

来源：[Modbus与40格E100编码](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/modbus_rtu.c#L4-L131)、[共享总线与最终发送保护](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/adh_local.c#L124-L282)、[USB传输边界](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/hx118_host.c#L448-L531)。

### 3.3 Session、ERP、持久回执

1. v1会话先 `DEVICE_HELLO → SERVER_HELLO_ACK`，再 `DEVICE_SESSION_REPORT → SERVER_REPORT_ACK`；只得到HTTP200不会变成ready。
2. ACK校验deviceId、bootId、generation、requestId、sessionNonce、sessionId等；服务器lease只接受5000..120000ms，以单调时间计时，半lease续报。SDK默认60000ms，不应把它与Cell45秒资格混淆。
3. protocol默认1；只有明确配置0才走legacy迁移兼容，不会v1失败就降级。ADH离线不妨碍网关认证/报告离线状态，但不允许新控制。
4. ERP循环等待2500ms，优先上报pending receipt。命令校验规范UUID、site相等、E100、hold200、行列、UTC expiry；允许剩余TTL为0以上至17000ms。
5. **FC10之前先durable保存unknown+pending。** 掉电后只补报，不恢复物理动作；控制后再保存精确结果，失败仍保留事先的保守unknown。
6. 单blob维护最近64 UUID、latest claim和expiry watermark；旧UUID只报历史结果，服务器必须保证UUID/expiry不可变、expiry严格单调。不能宣称无限期无条件exactly-once。
7. 当前固件receipt ACK检查id和terminal status集合，**没有额外强制ACK status与本次outcome一一映射**；服务器SDK有正确映射，但不能把设备端校验说得比代码更强。

来源：[会话与候选协议](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/server_session.c#L109-L411)、[提交前unknown与运行循环](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/erp_worker.c#L84-L240)、[64项及watermark持久化](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/erp_journal.c#L46-L150)、[命令及receipt ACK边界](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/erp_gateway.c#L158-L238)。

### 3.4 ESP32 OTA、ADH ISP和Recovery不是同一项功能

| 项目 | 当前实装及默认边界 |
|---|---|
| ESP32 signed OTA | 已有完整manifest解析/canonical/RSA校验/镜像hash/流式写入/切启动槽框架；默认release policy为空/零所以disabled |
| 签名 | RSA公钥至少2048bit，PKCS#1 v1.5 SHA256；签入kind/counter/size/model/target/version/url/hash，可信公钥不从manifest自带 |
| 下载 | 必须同配置origin、Bearer、TLS验证、禁redirect、固定generation；1024-byte buffer流式写；保留15分钟下载授权与逐段stream检查 |
| 安装 | 要求rollback、Flash≥8MiB、两个OTA槽、目标不是运行槽；size/hash/project/version一致后才set_boot_partition，失败abort |
| 策略默认 | target空、model0、counter0、公钥空；双槽/rollback已编译不等于服务已启用 |
| 轮询 | 启用后通常300s查manifest，无更新延至3600s；pending receipt优先，不能一边未结算动作一边随意升级 |
| 发行计数 | 高于当前编译release counter；不是独立不可回退的安全存储水位，依赖每个发行镜像同步提高counter |
| ADH MCU ISP | 有签名/摘要/size/model/供电/输出抑制前检及host simulation，但真实硬件路径明确NOT_SUPPORTED；不能宣称已支持柜板在线刷写 |
| Recovery | 独立小型串口只读程序，仅about/ota-status；没有联网下载、擦除、分区迁移、自动刷写或eFuse命令 |

OTA软件rollback不是Secure Boot、Flash Encryption或eFuse anti-rollback。当前代码刻意不走APP_ANTI_ROLLBACK eFuse烧写路径。新的pending boot仅完成软件本地健康确认后放行业务；这也不证明联网或机械动作成功。

来源：[默认发布策略](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ota_release_policy.h#L1-L21)、[验签/安装与安全边界](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ota_manager.c#L17-L200)、[策略门禁与轮询](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ota_service.c#L16-L250)、[实机ISP封禁](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/adh_isp.c#L14-L81)、[Recovery只读能力](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/recovery/main/recovery_main.c#L6-L51)。

### 3.5 本地实验HTTP与Server SDK

**实验HTTP**仅在lab代码编入、private_lab=1、cell.enabled=0、合法维护token、非配网且健康确认后才启用。提供GET `/`、GET `/api/v1/status`、POST `/api/v1/locker/open`；后两者Bearer认证。限STA本地地址/同IPv4子网/同源，维护lease15分钟；POST只含row/column，body≤96B，queue1，unknown或断线不能自动再POST。**它没有ERP UUID那种跨请求持久幂等键，也不是生产公网TLS管理服务。**

**Server SDK**已实现DeviceServer、Node HTTP(S) adapter、静态Bearer principal认证、双ACK与ready lease、事件去重、命令queued→issued→terminal、result映射、manifest/image provider接口及JSON/canonical/RSA工具。Ethernet新增transport枚举，启用前应升级旧严格SDK。

但是SDK不是完整ERP后台：只提供RAM `MemoryDemoStore`示例，**无已集成的SQL/Redis生产持久adapter**。生产需要实现按principal序列化事务、durable commit/unique/rollback，并由宿主处理TLS终止、连接/速率/请求超时。pending/ready会话应并存，不能用候选握手破坏原会话。命令一旦issued不会因poll响应丢失就自动重新出租，这类不确定需业务处理。

来源：[实验HTTP实现](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/local_http.c#L84-L539)、[SDK协议及命令服务](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/sdk/server/src/server.ts#L5-L97)、[RAM示例与生产存储契约](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/sdk/server/src/store.ts#L4-L45)。



## 4. 网络、蜂窝和最新同步设计

### 4.1 优先级与“在线”的定义

策略为 **Ethernet → Wi-Fi → ML307R → NONE**，但受编译开关、物理链路资格、退避时钟和服务器认证约束。W5500 默认关闭时，实际只剩 Wi-Fi/蜂窝选择。

“网线连接”“取得 DHCP”“SIM 已注册”“PDP 有 IP”“TCP 已建立”“HTTP 200”“SERVER_READY”不是同一层：**必须是当前物理 epoch、当前统一 generation 下的有效应用会话，才具有服务器业务授权。**

统一状态共 10 项：原有 `INITIALIZING / WIFI_CONNECTING / WIFI_ONLINE / CELLULAR_CONNECTING / CELLULAR_ONLINE / SERVER_HANDSHAKE / SERVER_READY / NETWORK_UNAVAILABLE / RECOVERING`，追加 `ETHERNET_ONLINE`。旧 transport 数字保留，Ethernet 追加为 3。

### 4.2 三种不同的时钟

| 项目 | 当前代码 |
|---|---|
| Wi-Fi 独立失败退避 | 1、2、4、8、16、32、60 秒封顶 |
| Ethernet 独立失败退避 | 1、2、4、8、16、32、60 秒封顶 |
| Cell 工作时的 Wi-Fi 恢复候选 | 独立 60 秒机会，不因普通 Wi-Fi epoch 变化随意提前 |
| Cell Manager 资格 lease | 45 秒；过期就失效，过期后重新发布不能复活旧 revision/generation |
| ML307R 后台探测节奏 | 一轮完成后等待 15 秒；不承诺完整周期严格等于 15 秒 |
| 服务器 Session lease | 由 ACK 给出并受固件边界限制，与上面三种网络时钟不同 |

### 4.3 切换与回滚

- 已有有效低优先级会话时，高优先级链路先进行**独立候选**验证，不先破坏现有会话。
- Ethernet 候选完成 HELLO/REPORT 两 ACK，最后复核物理 epoch、旧 route/base、Cell revision，并提交新 generation；成功可直接接纳该候选，不另做第三次握手。
- Wi-Fi 从 Cell 恢复时，遵循既有候选验证与切换后的新 active 会话流程，不能把旧 Cell 授权带到 Wi-Fi。
- native 默认网卡 getter/setter、回滚、日志及网络调用在短锁外；短锁内检查并一致发布字段。
- 锁顺序固定 **Wi-Fi session mux → Ethernet state lock**。Cell lease 发布/过期、generation、授权和路由决策共享边界，避免旧 availability 快照提交。
- 回滚使用切换前捕获的**真实 netif 指针**。恢复失败标记 native default 未确认并拒绝 native 授权，不谎称恢复成功；独立 UART Cell 若仍有效，不因 native 指针问题被无故撤销。
- `UINT32_MAX` 后 generation 进入 0 锁出，不绕回旧授权。
- 这些保证不是“物理断链发生的纳秒就已被应用获知”，而是对已观察到/已发布的链路变化和提交建立一致同步边界。

### 4.4 蜂窝已集成什么

| 模块 | 实装能力 / 限制 |
|---|---|
| AT 与资源 | UART2 单 owner；默认 RX11/TX12，115200 8N1，无硬件流控 |
| 诊断 | `AT / ATE0 / CPIN? / CEREG? / CGATT? / CSQ`，解析 SIM、注册、附着和信号 |
| PDP | 只读 `CGACT?` 和无参数 `CGPADDR`；读取全部实际 CID，CID0 合法；支持状态中的 IPv4/IPv6 地址 |
| 可用资格 | SIM、注册、附着、至少一个 active 且地址有效的 PDP 缺一不可；unknown/inactive/active_without_address 均不授权候选 |
| Socket | 文档确认的 DNS、AT TCP、HEX 二进制收发、分片、URC、缓存读取、关闭与恢复 |
| HTTPS | ESP 端 mbedTLS；证书链、hostname/SNI、有效期校验；无明文或跳过校验回退 |
| 时间 | 合理时间缺失时 CCLK，必要时 MNTP 后重读；这只是未经认证的网络时间引导，不是可信 RTC |
| APN | 只允许空/缺失，即使用模组已有运营商默认 PDP；非空 APN 在安装 UART 前明确拒绝，不偷偷忽略 |
| 不提供 | 自动自定义 APN/CID 重配置、APN user/password 自动拨号策略、任意 UART 引脚切换 |

**身份与蜂窝的关系：**业务身份缺失会阻止服务器 Session/配网验证，但启动代码仍可尝试启动已启用的蜂窝驱动。因此“蜂窝读参已成功”和“业务身份尚未初始化”完全可以同时成立。

### 4.5 W5500 已集成什么

使用 ESP-IDF 原生 SPI Ethernet 组件，不做用户态 TCP/IP、PPP 或第二套 W5500 协议栈。软件与硬件确认双门禁默认关闭，所有 GPIO 未指定；使用独占 SPI host，不接管/释放别人已占用的总线。

- 资格不只等 GOT_IP：native lwIP 回调立即观察地址/掩码/网关变化和零地址区间，避免延迟 LOST_IP 的陈旧授权。
- 最新提交允许 DHCP 在应用 CONNECTED 之前完成，并保留当前有效样本；断链会清理样本，不复用旧租约。
- Wi-Fi/Ethernet native HTTPS 与 OTA 绑定选定接口及物理 epoch；候选请求不临时切全局 DNS/default route。
- 该 native DNS 适配只处理 IPv4 DNS/A、最多 512-byte UDP 和有界 A/CNAME 答案；不提供 TCP DNS、IPv6-only DNS 或跨接口兜底。
- DNS 预算最多 5 秒，native TLS/HTTP 保留 20 秒预算；native OTA 单次读取有 1500ms 上限，并受原有授权总时限约束。
- 芯片 MAC 来自 `ESP_MAC_ETH`，要求不同于 STA；GPIO 与实装模块朝向不能由产品图自动决定。

取证：[Network Manager](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/network_manager.c#L43-L487)、[Cell 驱动](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ml307_at.c#L273-L378)、[Ethernet 驱动](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ethernet_link.c#L70-L165)、[native 传输边界](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/docs/ETHERNET_RUNTIME.md#L25-L31)。

## 5. 手机配置、身份与密码：现在实际是什么设计

### 5.1 页面已经是五页，而不是旧文档标题中的“三步”

1. 选择 Wi-Fi：真实 2.4GHz 扫描结果，可手工填隐藏 SSID。
2. 输入 Wi-Fi 密码。
3. 连接服务器：HTTPS origin、Site ID、Device Access Key；显示只读设备身份，进行预验证。
4. 检查物理设备：展示 ADH 链路/固件/MASK 和蜂窝状态/信号/IP；没有数据应显示未知，CSQ99 不伪造成可用信号。
5. 确认并完成设置：最终提交、重新验证、原子保存、观察结果并重启。

ADH 或蜂窝物理状态展示不是开锁测试，也不是在页面中发动作来证明联网；物理页继续按钮不以 ADH 必须在线强制拦截。

### 5.2 五类身份/密钥不能混淆

| 概念 | 用途 | 配网页面能否代替初始化 |
|---|---|---|
| ESP32 业务身份 `device_id/model/hw_rev/protocol=1` | 服务器识别设备及协议 | 只读，必须经可信本地/生产路径预置 |
| 配网热点密码 | 连到这台设备的维护 AP | 独立持久化，不等于业务身份 |
| Device Access Key | 远端 HTTP Bearer 设备凭据 | 页面填写；必须与服务端授权对应 |
| 本地维护 token | 可信物理配置更新与实验本地入口相关认证 | 与 ERP token 分离，不能当服务器身份 |
| OTA 验签公钥 | 验证发布者的签名 manifest | 不是页面里的 Access Key，私钥不得下发设备 |

ADH 控制板身份又是另一层，用于确认连接的控制器型号/能力，不是 ESP32 的云端 device ID。MAC 也不自动变成受信任的业务身份。

身份不齐时，可以进入配网页面和输入内容，但服务器验证按钮被禁用，后端同样拒绝 PREVERIFY/VERIFY，不能仅靠改前端绕过。

### 5.3 AP 和维护窗口

- SSID：`ADH-Setup-` 加 STA MAC 后三字节的大写十六进制后缀。
- 地址：`192.168.4.1`；WPA2；channel 1；最多 1 个客户端；窗口 600 秒。
- 停消费者/排空的等待上限 30 秒；不是永久开放 AP，也不是 AP+STA 路由器。
- **密码是设备持久化密码。** 已有有效 key 优先加载，不会每次窗口更换。无专用 initializer 时，首次生成 16-byte 随机数转 32 个 hex 字符并存储、读回确认；可信外部 initializer 可提供合法初始密码，但本报告未读取它。
- 密码存于默认 NVS 的 `setup_ap/password_v1`；业务配置在另一个配置快照中。损坏/不确定写入不以“重新换一个密码”掩盖。
- CSRF 每个窗口独立随机，64 个 hex 字符；热点密码持久化不表示 CSRF 固定。
- 当前仓库的原型串口交付开关默认y，每窗口在本地stdout输出一次密码。它虽不进入ESP_LOG/journal/HTTP，也不意味着可安全录制/转发串口；生产应另审交付方式。

### 5.4 怎样进入、验证和保存

只有 Store 有效且 Wi-Fi SSID/password **均缺失**才自动当首次使用；只有一项缺失、CRC 错误、未来 schema 或 uncertain 不是首次使用，不会自动擦除重建。已有完整 Wi-Fi 但 AP 断网，不会因此无条件开放配置热点。

可选物理按键入口默认关闭；打开前需要确认实装板 GPIO0/启动绑带/自动下载电路。配网持有 Config Store RAM 写 lease，暂停 ERP、实验 HTTP 并取得 ADH 维护互斥，不与串口 patch 并发修改身份或服务器目标。

验证依次区分 **Wi-Fi/DHCP、DNS、TLS、设备认证、Bootstrap ACK、Ready ACK** 六项；AP 先停再进入候选 STA，之后恢复 AP 观察结果。`preverify` 不保存；最终 `verify` 重新验证并以 revision CAS 保存，保存成功后重启让各消费者统一采用新值。手机断开热点、HTTP202、排队成功都不是保存成功。

**Site 限制：**当前协议 ACK 不对 Site ID 做完整业务绑定回显，页面只能本地语法检查；不会为了验证 Site 调用会消耗真实命令的 ERP poll。服务端仍须 enforce 凭据与 Site 的业务授权。

取证：[五页界面](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/provisioning.html#L201-L356)、[向导 owner](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/wifi_provisioning.c#L238-L350)、[持久 AP key](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/provision_ap_key.c#L57-L145)。

## 6. 默认配置：必须先区分编译档位、空NVS和已有设备

### 6.1 构建profile（干净矩阵叠加结果）

基础Kconfig的ERP/LAB均n；矩阵会叠加基础defaults、对应profile、最后OTA defaults。不是所有“production”都默认开启Cell/OTA/W5500。

| 矩阵 profile | ERP | 实验本地 HTTP 编译 | W5500 / 硬件确认 | YN038 配网按键 | 串口交付 AP 密码 | 矩阵 Flash/分区 |
|---|---:|---:|---|---:|---:|---|
| production | y | n | n / n | n | y | OTA overlay：8 MiB、双 OTA 表 |
| erp | y | n（Kconfig 默认） | n / n | n | y | 先选 ERP 单槽表，最后 OTA overlay 改为双 OTA 表、8 MiB |
| lab | n（Kconfig 默认） | y | n / n | n | y | OTA overlay：8 MiB、双 OTA 表 |
| combined | y | y | n / n | n | y | OTA overlay：8 MiB、双 OTA 表 |
| recovery | 不编入 | 不编入 | 不编入 | 不编入 | 不编入配网逻辑 | 独立 8 MiB、双 OTA 表；串口只读恢复程序 |

这里“串口交付AP密码=y”是重要的**原型默认**：每次窗口会向本地stdout打印一次SSID/WPA2密码，不经过ESP_LOG/journal/HTTP。不能误写为“仓库默认不输出密码”。生产交付应单独审查标签/QR/安全交付策略、关闭不需要的原型输出，不能持续录制该串口。

编译lab/combined不会把NVS里的private_lab自动改成1；编译ERP也不会自动补设备身份、服务器凭据或打开modem。普通main仍有Wi-Fi/USB/ADH代码，不是production没有USB。

来源：[矩阵叠加顺序](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/tools/build_matrix.py#L9-L41)、[基础feature与原型输出默认](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/Kconfig.projbuild#L1-L34)、[production overlay](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/sdkconfig.production.defaults#L1-L4)、[combined overlay](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/sdkconfig.combined.defaults#L1-L4)。

### 6.2 有效空业务配置时

| 字段 | Store 对完全空白的处理 | 消费者行为/影响 |
|---|---|---|
| `wifi_cfg.ssid/password` | 均保持缺失 | STA 启动返回缺字段；有效 Store 且二者皆缺才触发初配窗口 |
| `local_cfg.token` | 缺失，不自动生成 | 普通 token 授权 patch 不能凭空建立维护身份 |
| `local_cfg.private_lab` | 补 u8 **0** | 即使 lab 固件也没有本地 HTTP 授权 |
| `usb_vid/pid/if/probe` | 缺失 | 不启动控制器写入；不猜描述符 |
| ERP URL/site/token | 缺失 | ERP worker 可以 parked，不能完成远程业务 |
| device_id/model/hw_rev | 缺失 | 初配可展示身份缺失，但不能完成配置 commit |
| `device_cfg.protocol` | 补 u8 **1** | 默认双阶段；只有明确 0 才是 legacy 模式 |
| `cell_cfg.enabled` | 补 u8 **0** | 蜂窝禁用；不会因 production 开 ERP 而自动启 modem |
| cell rx/tx/baud/apn | 缺失 | 仅 enabled=1 后才使用驱动回退值/验证 |

这里说的空配置仍要求分区和Store可正常初始化，不是允许损坏/未来schema继续运行。已有NVS迁移**保留显式原值**；例如以前cell.enabled=1，升级不会因仓库默认0就被清成0。

首次初始化host工具和固件缺配置启动也不一样：工具可交互询问Wi-Fi、随机生成缺失维护token，但不会自动生成业务device_id/model/hw_rev或猜USB tuple；工具自身同样缺省protocol1、cell.enabled0，也不自动写rx/tx/baud。普通空NVS启动不会凭空补维护身份。

来源：[加载迁移及安全补值](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/config_store.c#L157-L187)、[首次生成策略](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/tools/make_local_nvs.py#L132-L180)。

### 6.3 网络、硬件与维护常用默认值

| 项目 | 默认/约束 |
|---|---|
| Wi-Fi国家/功耗 | CN，WIFI_PS_NONE；SDK Wi-Fi参数存RAM，业务凭据只读Config Store |
| Wi-Fi凭据 | 无公开硬编码SSID/password；SSID1–32 UTF8字节、密码8–63；当前配置入口不支持开放网络 |
| STA重连任务 | 循环延迟2500ms，与服务器指数退避不是同一个计时器 |
| 服务器origin | HTTPS DNS origin≤127字节，无IP/userinfo/自定义端口/path/query/fragment/尾斜线 |
| Site | 1–32字母数字或连字符；服务器业务绑定另验 |
| Device Access Key | 设备侧32–192可见非空白ASCII；SDK通用接口下限1不是设备下限 |
| 设备字段 | ID1–64，model/hw_rev各1–32，字母数字/`_.-`；不会由MAC自动注册 |
| 维护token | 64个小写hex，与ERP token不得相同 |
| Cell | 缺省关闭；启用后缺字段fallback为UART2/RX11/TX12/115200 8N1；driver只接受9600–921600 |
| UART用途 | UART0调试/配置；UART1预留未来ISP；UART2唯一modem owner |
| USB | hub关闭；必须真实VID/PID/interface，不能用示例猜测；下游9600不是UART2的115200 |
| 配网按钮 | n；仅确认YN038 Rev1.0后可启GPIO0 active-low；5s长按，10ms采样/30ms消抖/稳定释放100ms才arm |
| 配网服务 | 600s窗口；192.168.4.1/24；HTTP80/DNS53；AP channel1、单客户端、WPA2/CCMP |
| AP key | 默认首次随机32hex并持久；已有有效key优先；可选私有initializer路径默认空表示不链接，而非空密码 |
| 串口REPL | `adh>`、行长8192；config-status/config-update；无持久history不等于无回显/RAM历史 |
| 通用事件 | durable16/staging8/payload256B；不保证staged掉电保留 |
| OTA服务 | 默认disabled：target/key空、counter0；公钥不能靠普通配置patch更换 |
| 实验HTTP | 默认不具备运行授权；lab编译+private_lab1+cell0等全部满足才启动；4 sockets，stack6144，收发2s |

更宽的存储字段校验范围不等于硬件支持：Cell存储可容纳GPIO0–48、baud1200–4000000，但实际driver只允许11/12和9600–921600；旧非空APN可被迁移保留但仍在启动前拒绝。

来源：[Wi-Fi与AP实际设置](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/wifi_link.c#L263-L545)、[UART常量](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ml307_at.h#L10-L34)、[按键FSM](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/provision_button.c#L9-L110)、[控制台](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/serial_console.c#L24-L43)、[实验HTTP参数](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/local_http.c#L470-L502)。

### 6.4 W5500默认值（不是接线建议）

| Kconfig 项 | 默认 / 可配范围 | 准确含义 |
|---|---|---|
| `CAB_ETHERNET_W5500` | n | 软件支持未启用；非W5500 socket offload，而是原生TCP/IP |
| `CAB_ETHERNET_HARDWARE_CONFIRMED` | n | 不确认时不可分配硬件，不能仅开软件就通信 |
| SPI host | 2 / 2–3 | 独占bus，不接管已占用bus |
| SPI clock | **1 MHz** / 1–40 | 保守配置默认不是硬件时钟已验证 |
| SCLK/MOSI/MISO/CS | **-1** / -1–48 | **未配置**；四个必选脚不能以 -1 启动 |
| INT | **-1** / -1–48 | 明确无IRQ，使用SDK有界轮询，不等于GPIO负一 |
| RESET | **-1** / -1–48 | 仅在确认模块复位行为后可不接，由硬件确认把关 |
| RX poll | **20 ms** / 10–1000 | INT=-1时使用 |

INT=-1有明确无IRQ轮询语义；SCLK/MOSI/MISO/CS=-1只是尚未配置、不能启动；RESET不接须先确认模块复位方式。驱动排除0/3/11/12/19/20/43/44/45/46/48及26–37等已占用/绑带/flash资源，并检查输入输出能力和重复脚，不会替你选一组“可用GPIO”。

模块原理图证明3.3V/J1/J2信号，不证明实际ESP32接线。25MHz是模块振荡器，不是已验收SPI频率；产品照片也不代表已装板同批。外部enabled构建中使用的GPIO只是编译fixture，不能复制到实机。

来源：[全部Ethernet默认](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/Kconfig.ethernet#L1-L59)、[引脚/资源检查](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/ethernet_link.c#L185-L205)、[原理图/产品参考与未知项](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/docs/ETHERNET_HARDWARE.md)。

## 7. Flash、分区与刷写边界

**基础defaults为DIO/40MHz/16MiB；标准资格矩阵最后叠加OTA overlay后为8MiB。两者都只是构建配置，不能当成实际Flash容量/PSRAM读数。** Recovery也是独立8MiB配置。不能因开发板名称含N16R8就宣布本报告验证了16MiB Flash或PSRAM。

矩阵的production/erp/lab/combined使用以下OTA分区表；Recovery共享布局但应用能力不同：

| 分区 | 类型 | offset | size | 换算 |
|---|---|---:|---:|---:|
| nvs | data/nvs | 0x9000 | 0x6000 | 24 KiB |
| phy_init | data/phy | 0xf000 | 0x1000 | 4 KiB |
| factory | app/factory | 0x10000 | 0x100000 | 1 MiB |
| gateway_cfg | data/nvs | 0x110000 | 0x6000 | 24 KiB |
| otadata | data/ota | 0x116000 | 0x2000 | 8 KiB |
| event_log | data/nvs | 0x118000 | 0x8000 | 32 KiB |
| ota_0 | app/ota_0 | 0x120000 | 0x200000 | 2 MiB |
| ota_1 | app/ota_1 | 0x320000 | 0x200000 | 2 MiB |


表末为0x520000，不是整块8MiB都被定义使用。基础factory表、旧单OTA ERP表和此双OTA表不是同一张；不能拿历史地址直接写设备。

保留factory槽仅1MiB，完整runtime已有超过该槽的历史资格记录，正常runtime目标为2MiB OTA槽。**本报告没有重新抽取fd的ELF/bin大小，不能据此给刷写适配许可，更不能运行默认runtime flash把它塞进factory。** 分区迁移不是普通OTA的隐式能力，须另行受控读表、布局审核、备份与恢复计划。Recovery只读镜像是否适合factory也应按实际产物大小单独核验。

来源：[基础配置](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/sdkconfig.defaults#L1-L15)、[OTA overlay](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/sdkconfig.ota.defaults#L1-L10)、[精确OTA分区表](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/partitions.ota.csv#L1-L11)、[保留factory与runtime警告](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/docs/ETHERNET_RUNTIME.md#L54-L60)。



## 8. 配置持久化、更新和安全边界

业务配置为 schema 2，活动权威是 `gateway_cfg` 分区中的 `cfg_store/state` 快照。逻辑 namespace 仍有 `wifi_cfg/local_cfg/erp_cfg/device_cfg/cell_cfg`，但建立快照后不会继续混读旧 key 作为第二配置源。

- legacy 已有配置迁移保留；只有缺失的安全默认项才补入，不抹掉已有 Wi-Fi、Token、USB 或已启用的蜂窝值。
- patch 由本地 token、expected revision、字段白名单、类型与完整候选校验约束；成功写完整 blob 并递增 revision，不逐个跨 namespace 半提交。
- 存储写入不确定时，设备端 fail closed；主机未收到成功 ACK 时，不得推断写入失败或盲目重试，应查询 revision，必要时受控重启后核对持久结果。设备并没有“确认主机已收到 ACK，否则自动锁闭”的协议。
- patch 持久成功不等于运行任务已热切换，需受控重启。
- init-image 是完整配置分区镜像，只适合受控新设备初始化；对已有设备重写会丢配置，不能当普通更新工具。
- 常规应用更新/OTA 不应携带或覆盖配置分区，更不能以 erase_flash 作为常规排障。

安全上，CRC 是损坏检测，不是防篡改认证；本实现不因使用 NVS 就提供加密。物理 flash 读取者可能取得凭据。可信物理 REPL 也可能回显/保留命令 RAM 历史，不是端到端加密的秘密通道；不能经明文网络转发。应用 RSA manifest 验签也不能替代硬件 Secure Boot/eFuse/Flash Encryption 的单独配置和验收。

来源：[配置与迁移规范](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/docs/CONFIGURATION.md#L3-L52)。

## 9. 事件、遥测和状态灯

- 遥测区分物理链路和服务器会话，包含实际 heap、网络/generation、ADH、蜂窝缓存状态与 PDP 地址、队列/操作/OTA 等；未知值不能填成成功值。
- 通用事件日志独立于控制回执：8 条 RAM staging、16 条 durable 容量、单条 payload 上限 256 bytes；控制侧 submit 零等待，仅说明暂存，不说明已经落盘。低优先级 writer 写 flash；队满不无限扩容或覆盖已接受 durable 事件。
- 上传重试保留同一事件 ID；只有认证后的精确队首完整 ID ACK 才删除，不用范围 ACK 删除其他事件。
- GPIO48 RGB/WS2812 使用 RMT。配网等待为琥珀色 800ms亮/800ms灭，测试150/150ms，成功绿约2秒，失败有界红色提示。配网覆盖期间用 epoch 丢弃旧业务灯事件，退出不回放旧动画队列。

来源：[事件接口](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/event_journal.h#L11-L69)、[灯状态实现](https://github.com/HoshiriAki/adh-esp32/blob/fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a/firmware/esp32/esp32_002_local/main/led_status.c#L90-L164)。

## 10. 当前验证状态：哪些已证明，哪些没有

| 事项 | 状态与依据 |
|---|---|
| 历史 ESP32 单板蜂窝工作/参数读回 | **已验证（你在本对话明确确认的历史结果）**，不是本报告新测量；未编造具体 CSQ/CID/IP |
| 最新 fd 源码 | 本次按 252 文件快照核对架构/默认/实现，无源码修改 |
| 最新 normal / ASan+UBSan | 最新资格回执各 25/25 runner，通过；含旧18类失败和10000周期 |
| 最新 SDK | 回执20/20，以及实际Node→C解析/canonical/RSA通过 |
| 最新 ESP-IDF | 回执IDF5.5.6，production/erp/lab/combined/recovery及额外W5500-enabled六组完整编译链接通过 |
| 真实锁竞争 | 回执生产路径pthread/stop/fence、mutation失败对照已做；Apple Clang定向TSan通过 |
| 目标 FreeRTOS 实际并发 | **未跑，故ETHERNET_REAL_LOCK_TEST仍为PARTIAL**，不能改写为全硬件PASS |
| W5500 实装 DHCP/default route/DNS/TLS/断链恢复 | 最新资格明确 **NOT_RUN** |
| 最新 fd 与 ML307/W5500 同时运行及长稳 | 未因host模拟而获得实机资格 |
| 当前板子是否已安装 fd、现有NVS各项值 | 本次没有设备读回，**未知** |
| 最新版本完整服务器/控制器/门锁机械/掉电OTA闭环 | 本报告不宣布完成；既有单项历史证明与新版本整机回归分别管理 |

本次没有重新运行测试或逐份校验外部原始日志；软件结果引用[精确 fd 最新资格回执](https://github.com/HoshiriAki/adh-esp32/pull/22#issuecomment-7415810354)，不是复用我之前58cbc52的PASS来替代最新版。该回执中硬件NOT_RUN属于其新增资格范围，不是对整个项目历史单板结果的否定。

回执给出的部分日志SHA256（供原始证据追溯，不表示本报告已重新读取这些log文件）：

| 项目 | SHA256 |
|---|---|
| normal | `93686b89d16c47931ac3911b67c7f1ccb3a7000ff8ad10210a462781dca07b84` |
| ASan/UBSan | `18d2e86a265fe7dc05bee8aeffbffaa6189e55e0184ef308bc3cd27a2c1f1206` |
| 定向TSan | `e42b915a789589bf378c4ac9c057626899dead877879af6687615af58b481299` |
| SDK cross | `9aede06b8de6e51ccf62c13194cc623d7558f36f52a0e2cc38b50f577f19962a` |
| IDF matrix | `ca6879c5c3db61920410019736e8c7ffb5ee5dd763a231b5996c0ec9d8f7a959` |
| W5500 enabled | `4bdfd70090805227d21a4e67aa8a990c882acafebc7358746d68f3a3b4093b9a` |

## 11. 仍需明确保留的产品边界

1. **不是所有已实现功能默认开启。** 尤其Cell、W5500、实验本地HTTP、OTA策略与ADH ISP，不能只看源码存在就当板上已启用。
2. **没有设备注册/领养协议。** 配网页面不是工厂身份初始化器，不能用MAC替代可信设备身份。
3. **没有任意APN自动修复。** 当前只利用模组现有默认PDP，自定义APN被明确拒绝。
4. **无完整exactly-once机械保证。** 控制器ACK不证明门开；不确定提交保留unknown，不自动重发物理脉冲。服务端也必须正确去重、保留会话和持久化。
5. **Ethernet DNS适配有明确IPv4/UDP/A限制。** 不把它描述成任意企业网络/IPv6-only兼容实现。
6. **实验HTTP不是生产公网管理服务。** token跑在HTTP上不等于TLS；native listener为ANY，accept后STA检查不等于SYN防火墙。
7. **硬件W5500内部OOM边界仍在。** IDF5.5.6原生构造器极端内部semaphore失败可能残留SPI资源，应用保留所有权、fail closed，重试可能需要重启；不声称所有底层SDK资源都能无损回收。
8. **栈own-frame不是全调用图上界。** 目标栈高水位、IRQ/SDK/libc开销与长稳必须实测。
9. **时间引导不是认证时间。** SNTP/CCLK/MNTP不能取代受保护RTC或可信时间策略。
10. 配网页面动画/布局的独立Issue21不能因为网络PR通过就视为全部修复；本报告不增加UI验收结论。

## 12. 后续实际验收建议（本次未执行）

- 先只读确认设备app版本/分区/NVS revision与各功能启用情况，记录脱敏状态；不要用源码默认替代读回。
- 保留已经完成的蜂窝单板基线，针对最新版本重测SIM/注册/附着/PDP及IP；再单独验证TLS与业务双ACK，最后做切换/超时/长稳。
- 身份、服务端凭据和受控配置齐全后做无执行器联网验证；接入HX118/ADH前先确认业务队列及pending/unknown回执，避免误动作。
- W5500先核实实际GPIO/供电/方向/INT/reset/时钟完整性，确认前保持双门禁关闭，不复制compile fixture GPIO。
- 真正的FC10动作、OTA/掉电回滚、硬件ISP、机械结果及生产安全配置另列验收计划；本报告不提供刷写、开锁或部署授权。

**报告审计边界：**原报告阶段仅查询仓库元数据、fetch、导出源码并读取生成报告，未操作设备。当前归档到新整合分支的提交只增加开发文档，不改变运行代码、默认配置、分区或密钥，不代表新增固件/实机资格；没有操作串口/Flash/eFuse、连接业务服务器或驱动物理设备。
