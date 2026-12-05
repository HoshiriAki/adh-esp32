# R0 配置与资格矩阵（五轴，不以开关冒充验收）

## 1. 适用基线与判读规则

静态源码基线：commit `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921`，tree `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f`；PR #23 source `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` 是来源，不是本轮测试执行 SHA。后续仅文档提交不冒充已在其上运行 tests/build。

五轴分别填写，不能横向推导：

1. **IMPLEMENTED**：该精确源码中是否存在生产路径；`PARTIAL` 表示明示边界；不是测试结论。
2. **DEFAULT_ENABLED**：基础 Kconfig/Config Store 缺省是否启用，或仅必需安全策略生效；标明依赖 profile。
3. **DEFAULT_DISABLED**：与上一轴成对列出；`N/A` 表示未实现、无启用开关或必须满足外部资格，不能包装成“已实现但默认关”。
4. **CONFIGURED**：`ARCHIVED_STATIC` 只指公开归档 sdkconfig/overlay；所有实际设备运行配置/NVS、key 注册、固件读回均为 **CURRENT_DEVICE_UNKNOWN**，本轮不读取。
5. **HARDWARE_VERIFIED**：必须分别列 `HISTORICAL_ARCHIVE` 和 `THIS_ROUND`；所有本轮硬件均 **NOT_RUN**。编译 gate 名称含 HARDWARE_CONFIRMED 也只是配置声明，不是本轮验收。

缩写：表中 `E/D` 为 enabled/disabled；`H=…; R=NOT_RUN` 分别是历史公开归档范围、本轮状态；`A=…; C=UNKNOWN` 分别是归档静态值、当前设备未知。源码证据 K 编号在末尾含相对路径和 **pin62**；通信 S 编号链接到 [通信源码索引](R0_COMMUNICATION_BASELINE.md#source-index)。

本轮事实由 [R0 验证](R0_VERIFICATION.md) 与 [证据 JSON](R0_EVIDENCE.json) 统一管理：**25 Host 顶层命令，20 PASS / 5 FAIL；IDF 5.5.6 黄浦 build / artifact / integrity PASS；HW NOT_RUN**。本文未重复运行。完整日志/ZIP 由 Owner 本地保留，公开证据只提供摘要、命令/逐项 exit 和 hash，`remote_uri:null` 表示没有公开远端原始证据可下载；摘要不能消除该可用性限制。

## 2. 上行、承载与会话配置

| 配置/能力及来源 | IMPLEMENTED | DEFAULT_ENABLED | DEFAULT_DISABLED | CONFIGURED | HARDWARE_VERIFIED |
|---|---|---|---|---|---|
| ERP Worker / 远端控制，`CAB_ERP_GATEWAY` [K1](#k1)、[S1](R0_COMMUNICATION_BASELINE.md#s1) | YES；健康确认后 activate | 基础 NO；production/ERP overlay E | 基础 YES | A=E；C=UNKNOWN | H=一次现场 ERP 单格归档；R=NOT_RUN |
| 路由裁决 [S6](R0_COMMUNICATION_BASELINE.md#s6) | YES；唯一 Manager，通用 Ethernet > Wi-Fi > Cell，按资格/退避和候选认证决定 | 策略随已启用接口生效 | N/A（不是三个总为可用的接口） | A=Ethernet > Cell；C=UNKNOWN | H=有线单格，不是完整切换矩阵；R=NOT_RUN |
| W5500 软件 + 硬件 gate，`CAB_ETHERNET_W5500/HARDWARE_CONFIRMED` [K2](#k2) | YES；两 gate 分离，不猜硬件 | NO / NO | YES / YES；普通 profiles 保持关 | A=两项 y；C=UNKNOWN | H=现场有线归档；R=NOT_RUN；gate=y 非测量证据 |
| 现场唯一 fallback，`CAB_ETHERNET_CELLULAR_ONLY` [K2](#k2)、[S6](R0_COMMUNICATION_BASELINE.md#s6) | YES；runtime Wi-Fi epoch=0，STA 不得承载 ERP | NO | YES | A=y；Wi-Fi runtime 禁用；C=UNKNOWN | H=归档描述 Ether/Cell，不证明每个切换用例；R=NOT_RUN |
| Wi-Fi STA [K3](#k3)、[S6](R0_COMMUNICATION_BASELINE.md#s6) | YES；候选/运行资格分离 | 非固定，需凭据及 profile | 非固定；无凭据不是伪在线 | A=现场非 ERP runtime 上行；C=UNKNOWN | H=本现场归档不作 Wi-Fi 验收；R=NOT_RUN |
| ML307R enabled [K4](#k4) | YES；AT TCP + ESP mbedTLS，非 PPP/模组 SSL | NO（缺失 enabled→0） | YES | A=现场说明备用；公开归档不含运行 NVS enabled/key/PDP；C=UNKNOWN | H=归档称备用，不能判完整 TLS/蜂窝长稳 PASS；R=NOT_RUN |
| 当前 HTTP poll + HTTPS 连接复用 [S1](R0_COMMUNICATION_BASELINE.md#s1)、[S4](R0_COMMUNICATION_BASELINE.md#s4) | YES；poll 默认 delay 2500 ms、成功非 Cell 500 ms；有线支持编译时顺序 origin 连接复用，空闲 ≥15 s 释放 | worker/profile 合格才运行；不是无条件网络流量 | N/A（不是 WSS 开关） | A=现场优化归档；C=UNKNOWN | H=单次有线 365 ms，不是 SLA；R=NOT_RUN |
| 双 ACK / 5..120 s lease / 本地 generation [S3](R0_COMMUNICATION_BASELINE.md#s3) | YES；REPORT ACK 才 ready，半 lease 续报 | protocol 缺失→1 | NO；只有显式 protocol=0 旧迁移 | A=protocol 在私有运行 NVS，未公开；C=UNKNOWN | H=无本轮设备 ACK；R=NOT_RUN |
| HTTPS TLS 校验、same-origin/Bearer [S2](R0_COMMUNICATION_BASELINE.md#s2)、[S4](R0_COMMUNICATION_BASELINE.md#s4)、[K4](#k4) | YES；CA chain/date/hostname；redirect 不跟随；Cell ESP-side VERIFY_REQUIRED | 合格传输安全策略强制 | 无 insecure fallback | A=证书 bundle/time 编译开启；key/服务端注册未知；C=UNKNOWN | H=不能以配置或 Host TLS 替代实机；R=NOT_RUN |
| 当前应用续期和网络退避 [S3](R0_COMMUNICATION_BASELINE.md#s3)、[S6](R0_COMMUNICATION_BASELINE.md#s6) | YES；HTTP report 半 lease；Eth/Wi-Fi 1/2/4/8/16/32/60 s；Cell Wi-Fi probe 60 s 独立 | 条件到达生效 | N/A | A=代码策略，不是已读回参数；C=UNKNOWN | H=未给长稳资格；R=NOT_RUN |
| 目标 WSS、WSS TLS/心跳/重连 [K5](#k5) | **NO（R3）**；无生产 WebSocket owner/Upgrade/Ping/Pong 配置实现 | N/A | N/A（不得称为实现后默认关闭） | A=无 WSS profile；参数 **TBD**，不虚构；C=UNKNOWN | H=无 WSS 归档资格；R=NOT_RUN |
| R3 no polling fallback [K5](#k5) | 目标约束；当前仍 poll | N/A | N/A | 未来替换而非双栈兜底；R0 禁止提前改 | H=无；R=NOT_RUN |

### 2.1 W5500 现场引脚不是产品通用默认

[K2](#k2) 与 [K6](#k6) 是两层事实：基础默认所有 GPIO 为 **-1**、software/hardware gate 关闭；现场 overlay 则为 SPI host **2**、SPI **1 MHz**、SCLK/MOSI/MISO **4/5/6**、CS **7**、INT **15**、RESET **16**。无 INT 的基础选项才使用 bounded RX polling（默认 20 ms），**这不是 ERP HTTP polling，也不是 WSS fallback**。资源冲突/供电/电平/最高时钟须按实物核实，不能将 fixture 引脚或归档配置套到未知板。复用 [Ethernet 硬件](ETHERNET_HARDWARE.md)、[runtime](ETHERNET_RUNTIME.md)。

## 3. 身份、配置、物理资源与持久化

| 配置/能力及来源 | IMPLEMENTED | DEFAULT_ENABLED | DEFAULT_DISABLED | CONFIGURED | HARDWARE_VERIFIED |
|---|---|---|---|---|---|
| `device_cfg.device_id/model/hw_rev` + `erp_cfg.base_url/site_id/token` [S2](R0_COMMUNICATION_BASELINE.md#s2)、[S3](R0_COMMUNICATION_BASELINE.md#s3) | YES；预置软件身份与唯一 origin/Bearer；不是硬件身份 | 没有默认身份/key | 缺失 fail closed（不能假填） | A=不含真实 NVS/身份/key；C=UNKNOWN；服务端 key 注册未确认 | H=历史业务记录不披露凭据；R=NOT_RUN |
| 自主 Device Instance ID / enrollment / 领 key / 旋转 [K5](#k5) | **NO（R2）**；boot/session/event 随机 ID 不等于 enrollment | N/A | N/A | A=无；C=UNKNOWN；不得补造注册状态 | H=无；R=NOT_RUN |
| `gateway_cfg/cfg_store/state` schema 2、revision CAS [S2](R0_COMMUNICATION_BASELINE.md#s2) | YES；单 snapshot；失败 uncertain、重启核验；无热切换 | 数据加载/校验强制 | 自动 erase/回退旧 token 不支持 | A=分区布局有；内容/revision 未公开；C=UNKNOWN | H=未作物理断电/串口 apply；R=NOT_RUN |
| 本地维护 token / lab HTTP [K1](#k1)、[S2](R0_COMMUNICATION_BASELINE.md#s2) | YES；独立 64 lower-hex token；HTTP 需编译 lab + private_lab=1 + Cell disabled 等 gate | 基础 lab NO；private_lab 缺失→0 | YES；production/现场 lab 关 | A=lab n；运行 token/private_lab 未读；C=UNKNOWN | H=不据此授权外网明文维护；R=NOT_RUN |
| Wi-Fi 首次/维护配网 [K3](#k3) | YES；可信预置身份，候选验证不是 enrollment；验证时关闭 AP 为既有行为 | 可信store判定Wi-Fi absent且满足窗口安全条件时可进入；缺身份仍可显示门户，但不能完成服务器验证/提交；现场完整wired/cell另有自动窗口抑制；button默认n | 非无条件启动 | A=setup button n；serial credential prototype y；C=UNKNOWN | H=未作本轮门户连断测试；R=NOT_RUN |
| AP密码独立持久化 [AP owner](../main/provision_ap_key.c#L84-L139) | YES；default NVS setup_ap/password_v1；commit及读回后才输出，运行副本可擦除 | 维护需要时加载/首次创建；不是只在RAM | 非远端token；不通过普通业务配置patch更新 | A=原型串口凭据开关y不表示生产加固；密码值未读回；C=UNKNOWN | H=未提供本轮凭据持久化实机资格；R=NOT_RUN |
| ML307 UART/APN/PDP [K4](#k4) | YES；UART2，RX11/TX12，115200 8N1 默认，9600..921600；非空 APN 在 UART 动作前拒绝；只读实际 CGACT?/CGPADDR，无猜 CID/激活写 | enabled=0；空 APN 使用模组既有默认 PDP | 自定义非空 APN 未支持；无 EN/PWRKEY 假定 | A=接线说明 11/12；NVS baud/APN/PDP 实际值未知；C=UNKNOWN | H=不以“备用”证明运营商/信号/串口稳定；R=NOT_RUN |
| UART 资源保留 [K4](#k4) | YES；UART0 调试/烧录，UART2 Cell，UART1 仅未来 ADH ISP 保留 | UART2 仅 Cell enabled 后独占 | UART1 ISP 生产后端未实现 | A=资源约定；C=UNKNOWN | H=无 ISP harness 资格；R=NOT_RUN |
| USB/HX118 身份与 E100 40 格 [S8](R0_COMMUNICATION_BASELINE.md#s8)、[S10](R0_COMMUNICATION_BASELINE.md#s10) | YES；VID/PID/interface 预置，9600 8N1；FC03 身份资格后单次 FC10，10×4 /200 ms | 不提供猜测 USB ID/interface；合格才可控 | 无身份/错误 model/busy 则拒绝 | A=HX118/ADH814E/E100 描述；USB/NVS 实际值未知；C=UNKNOWN | H=一次有线单格；非 40 格本轮资格；R=NOT_RUN |
| ERP journal / ReceiptACK [S5](R0_COMMUNICATION_BASELINE.md#s5)、[S7](R0_COMMUNICATION_BASELINE.md#s7) | YES；64 UUID+expiryWatermark，UNKNOWN 前置 durable；ReceiptACK 只校验 operation.id + terminal status，非 echoed outcome/session 绑定 | ERP 物理路径安全不变量强制 | 无物理自动 replay；不是无限历史去重 | A=无 journal 内容公开；C=UNKNOWN | H=未作掉电/丢 ACK 注入；R=NOT_RUN |
| event outbox [S9](R0_COMMUNICATION_BASELINE.md#s9) | YES；16 durable/8 staged/256-byte payload，独立 event_log；exact EVENT_ACK 仅删 head | 初始化尝试，依赖分区/存储成功及 v1 ready 上传 | 缺 partition 不 fallback default NVS；满则拒绝新记录 | A=现场 OTA table 含 event_log 32 KiB；C=UNKNOWN | H=未作真实 GC/掉电/磨损；R=NOT_RUN |

当前存储层字段范围不能冒充驱动支持范围：例如 `cell_cfg` 存储允许更宽 GPIO/baud，驱动仍只接受 **RX11/TX12 与 9600..921600**。身份 model 的活动存储上限为 **32**，不是旧协议文档依据缓冲区描述的 48。配置完整约束与增量维护流程直接复用 [CONFIGURATION](CONFIGURATION.md)，不复制凭据示例或执行烧录。所有普通配置读取走同一 Config Store；CRC 非防篡改，当前 NVS 不因有 CRC 就变成加密存储。

## 4. OTA、分区、签名、rollback 与 Recovery

| 配置/能力及来源 | IMPLEMENTED | DEFAULT_ENABLED | DEFAULT_DISABLED | CONFIGURED | HARDWARE_VERIFIED |
|---|---|---|---|---|---|
| OTA A/B 布局 [K7](#k7) | YES；opt-in table：factory 1 MiB，ota_0/ota_1 各2 MiB；最低 flash 8 MiB，运行时查容量/双 slot | 基础 table 非 OTA；需 overlay | 基础未选双 slot | A=现场 table=partitions.ota.csv、16 MiB；C=UNKNOWN | H=归档运行 ota_1（0x320000），非本轮读回；R=NOT_RUN |
| OTA manifest 服务和共享流 [S11](R0_COMMUNICATION_BASELINE.md#s11)、[K8](#k8) | YES；strict v1/same origin/Bearer；route/gen/15 min；只写 inactive slot | **NO**，默认 policy empty/0 | YES，直到受控可信 policy 完整 | A=不能从 sdkconfig 推断 key/target/counter 已注入；C=UNKNOWN | H=无真实 OTA/断电资格；R=NOT_RUN |
| 签名/key/版本策略 [K8](#k8) | YES；canonical 392 bytes、RSA≥2048/SHA-256、target/model/counter/size/hash；release floor 是软件编译 counter | 没有默认可信 key/counter | 默认空 key/target、0 model/counter 禁更新 | A=无生产签名 key/已安装 release floor 证明；C=UNKNOWN | H=无发布密钥 provision/现场验签记录；R=NOT_RUN |
| rollback/boot health [K7](#k7)、[K8](#k8) | YES；PENDING_VERIFY 健康确认或回滚；worker 确认健康后 activate | 基础取决 overlay，非无条件 | 没 rollback 则 installer 拒绝 | A=rollback y，anti-rollback n；C=UNKNOWN | H=未作看门狗/掉电/bootloader 实测；R=NOT_RUN |
| Secure Boot / flash encryption / hardware anti-rollback [K6](#k6)、[K8](#k8) | 不提供制造/eFuse 部署；manager 编译拒绝 anti-rollback，以免 health API 操作 eFuse | NO | A 所列开关关闭；不可等同软件签名 | A=secure boot n、flash encryption n、anti-rollback n；C=UNKNOWN | H=无硬件安全烧录资格；R=NOT_RUN |
| factory Recovery [K9](#k9) | YES，独立最小只读 UART 诊断工程；不初始化网络/ADH/NVS，不下载/修复镜像 | 不是生产 runtime 功能开关 | 无远程恢复服务 | A=只知道历史 OTA slot；实际保留 factory 镜像/hash/可启动性未知；C=UNKNOWN | H=未证明 factory 实际可用；R=NOT_RUN |
| ADH ISP [K9](#k9) | 只有包验证/host simulator，**生产编程 NO**，返回 NOT_SUPPORTED | NO | 不可远端 flag 解锁 | A=UART1 仅保留，无已验证 ISP 后端/电路；C=UNKNOWN | H=无；R=NOT_RUN |

固定 OTA table 中 `gateway_cfg`=0x110000/0x6000，`otadata`=0x116000/0x2000，`event_log`=0x118000/0x8000，ota_0=0x120000，ota_1=0x320000；只描述该表，**不得据此对未知设备烧录**。[K7](#k7) 归档应用 1,350,592 bytes 大于 1 MiB factory；能放进 OTA slot 不等于能放进 Recovery。不得使用生产默认 flash target、擦 NVS 或把单 app 当全板迁移包。签名私钥不入设备，普通 patch 不注入信任根；专项的 wired migration、健康/rollback 与 Recovery 资格必须独立完成。复用 [OTA_DESIGN](OTA_DESIGN.md)、[Recovery 说明](../recovery/README.md)。

## 5. 源码、配置与归档索引

<a id="k1"></a>**K1 开关/profile**：[Kconfig](../main/Kconfig.projbuild#L1-L35) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/Kconfig.projbuild#L1-L35)；[production defaults](../sdkconfig.production.defaults) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/sdkconfig.production.defaults)。

<a id="k2"></a>**K2 Ethernet gate/GPIO**：[Kconfig](../main/Kconfig.ethernet#L1-L66) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/Kconfig.ethernet#L1-L66)；[现场 overlay](../release/huangpu-20261205/ethernet.defaults) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/release/huangpu-20261205/ethernet.defaults)。

<a id="k3"></a>**K3 启动/配网**：[main](../main/main.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/main.c)；[Wi-Fi provisioning](../main/wifi_provisioning.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/wifi_provisioning.c)。

<a id="k4"></a>**K4 蜂窝资源/支持边界**：[头文件](../main/ml307_at.h#L11-L45) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ml307_at.h#L11-L45)；[启动校验](../main/ml307_at.c#L385-L411) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ml307_at.c#L385-L411)；[TLS](../main/ml307_tls.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ml307_tls.c)。解释复用 [Cellular](CELLULAR_TRANSPORT.md)。

<a id="k5"></a>**K5 未来能力不是源码已实现事实**：当前实现入口见 [Worker](../main/erp_worker.c#L174-L235) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.c#L174-L235)、[Session 身份读取](../main/server_session.c#L109-L125) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.c#L109-L125)。目标另见 [全双工契约](ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md)、[实现差距](R0_IMPLEMENTATION_GAPS.md)、[移交](R0_MIGRATION_HANDOFF.md)；[RFC 6455](https://www.rfc-editor.org/rfc/rfc6455) 仅为 R3 公开规范参考，不能充当当前 WSS 代码证据。

<a id="k6"></a>**K6 现场静态归档**：[sdkconfig](../release/huangpu-20261205/sdkconfig#L424-L624) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/release/huangpu-20261205/sdkconfig#L424-L624)；[README](../release/huangpu-20261205/README.md#L3-L8) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/release/huangpu-20261205/README.md#L3-L8)。TLS 编译项另见 [sdkconfig:1888](../release/huangpu-20261205/sdkconfig#L1888-L1920) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/release/huangpu-20261205/sdkconfig#L1888-L1920)。

<a id="k7"></a>**K7 分区/rollback**：[基础 defaults](../sdkconfig.defaults) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/sdkconfig.defaults)；[OTA overlay](../sdkconfig.ota.defaults) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/sdkconfig.ota.defaults)；[OTA table](../partitions.ota.csv) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/partitions.ota.csv)。

<a id="k8"></a>**K8 OTA 安全策略**：[release policy](../main/ota_release_policy.h) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_release_policy.h)；[manager 签名/安装](../main/ota_manager.c#L19-L200) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_manager.c#L19-L200)；[service](../main/ota_service.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_service.c)。

<a id="k9"></a>**K9 Recovery/ISP**：[Recovery 源码](../recovery/main/recovery_main.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/recovery/main/recovery_main.c)；[生产 ISP 拒绝](../main/adh_isp.c#L14-L43) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_isp.c#L14-L43)。

平台解释只参考固定 [ESP-IDF 5.5.6 OTA](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/system/ota.html) 与 [NVS](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/storage/nvs_flash.html)。旧专项的历史运行结果不覆盖本轮 20/5 与硬件 NOT_RUN；任何配置复核都不得访问/提交真实凭据或把归档静态值改称当前设备确认值。
