# R0 实际运行架构与模块边界

## 1. 身份、用途与证据边界

本页是完整 [R0 WorkPackage](<R0_WORKPACKAGE.md>) 的**源码架构部分**，不是另一次验证报告，也不是未来架构已经落地的声明。八模块是对现有 C 文件的逻辑归属；当前未形成八个独立组件、独立服务或统一模块总线。

| 身份 | 精确值 |
|---|---|
| 当前源码 HEAD | `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` |
| 当前 Git Tree | `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f` |
| PR #23 source | `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` |

下文源码相对链接用于工作区定位；各节的 GitHub 链接钉住上述完整 HEAD，防止未来编辑改变本轮含义。本次已逐项核对源码，不继承旧版本报告的实现断言。

资格只引用本轮既有证据：同 SHA 25 项 Host 为 **20 PASS / 5 FAIL，整体 FAIL**；ESP-IDF **v5.5.6** 现场 profile build、归档 artifact 校验及验证前后 worktree 检查 PASS；硬件 **NOT_RUN**，完整 R0 **BLOCKED**。这是既有执行的引用，不是本文作者重跑；文档编辑后的工作区当然含文档差异。原始执行、日志与限制统一见 [R0 Verification](<R0_VERIFICATION.md>) 和 [R0 Evidence](<R0_EVIDENCE.json>)。build PASS 不证明镜像逐字节复现、机械开门、蜂窝安全或新一轮现场资格。

## 2. 运行图与不变量

```text
SystemBoot → StorageEvent / ADH / Network / Maintenance
           → ERP worker（先分配，OTA health 后 activate）
ERP worker → Network.refresh → Session.tick（bootstrap / ready HTTPS）
           → pending receipt ? report : poll → durable UNKNOWN → ADH one FC10
           → durable outcome → immediate result report
           → 无 pending 且 Session ready 才处理 event upload / FirmwareOTA
Maintenance → quiesce ERP → ADH bus lease + Config Store revision lease
            → AP-only / candidate STA verification → commit + reboot 或有界恢复
```

- **当前是 HTTPS Polling**，不是 WSS。目标是 R3 Full-Duplex-Only WSS，**不保留生产 polling fallback**；该目标尚未实现。旧 polling 只作为迁移前回归输入，见 [通信基线](<R0_COMMUNICATION_BASELINE.md>)。
- 网络地址、modem 注册、TLS 握手、应用 Session ready、业务命令授权、控制器 ACK、机械结果是不同事实，不能相互代替。
- `generation`、USB connection generation、boot ID、request ID、session ID、command UUID、event ID、config revision 各有 owner，不得混用。
- 单次物理链：有效命令及 lease → 写 ERP journal 的 UNKNOWN/pending → ADH 总线锁 → fresh FC03 → USB 发送锁下最终授权 guard → **一次 FC10** → 持久化结果 → 只重试回执。UNKNOWN 不能重放动作；ACCEPTED 不表示机械门体已开。
- 一般 event outbox 不授予动作权限；其 RAM staged 成功不等于 durable。配置 CAS、操作 journal、事件 outbox 不是一份通用日志。

## 3. SystemBoot

| 维度 | 当前实现 |
|---|---|
| 职责 | 启动排序、失败封闭、不可变 startup config revision、OTA pending-verify 健康决策和业务激活；不领取业务授权。 |
| 真实公共接口 | IDF 入口 `app_main()`；调用 `runtime_random_init()`、`adh_local_start()`、`erp_worker_start()`/`erp_worker_activate()`、`ota_manager_pending()`/`ota_manager_confirm_health()`。没有 `SystemBoot` 类或独立 health 服务。 |
| 内部依赖 | IDF NVS/event/netif、LED、Config Store、Event Journal、HX118、Wi-Fi/可选 W5500、ERP、serial、provisioning。 |
| 数据权属 | 本地启动结果及捕获的 `startup_revision`；持久配置、操作记录、boot/session ID 各由对应模块拥有。USB tuple 从配置读取，缺失不猜测。 |
| 生命周期 | randomness 在 Wi-Fi/ADC 前初始化；NVS → config/events → ADH/USB → 上行 → parked ERP → console/provisioning → pending health → provisioning/ERP activate；Lab HTTP 也推迟到 health 后。 |
| 任务并发 | `app_main` 同步组织；ERP 通过 task notification 等待，避免 pending-verify 镜像先领单；子模块拥有自己的任务。源码不是通用任务 supervisor。 |
| 错误恢复 | NVS 初始化不自动 erase。config/entropy/OTA 状态等错误停止启动或确认不健康；外设/服务器暂不可达不直接判定软件启动失败。仅 pending 分支执行同步本地健康检查，未实现独立全局 boot-time watchdog/supervisor。 |
| 实现路径 | [main](<../main/main.c#L41-L187>)、[随机源契约](<../main/runtime_random.h#L5-L14>)。 |
| 目标差距 | R1 提取明确的生命周期/依赖契约与资源预算；R4 明确有界 health 超时、故障注入/rollback 验证；R5 实机验证。当前任务分配成功不是运行期健康保证。 |

钉住源码：[启动顺序和激活屏障](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/main.c#L59-L187>)。

## 4. Network

| 维度 | 当前实现 |
|---|---|
| 职责 | 链路资格、默认路由选择、generation、应用可达性、候选恢复探测；Wi-Fi/W5500 驱动和 ML307 AT/TCP/TLS adapter；不解释物理命令。 |
| 真实公共接口 | `network_manager_refresh()`/`post()`/`generation()`/`is_current()`/`server_result()`；`publish_cellular()`、`confirm_ethernet_recovery()`、`confirm_wifi_recovery()`；驱动由各自 `*_link_start()` 与 `ml307_at_start()` 启动，接口见 [Network header](<../main/network_manager.h>)。 |
| 内部依赖 | Wi-Fi session mux → Ethernet state 锁序；IDF netif、SPI/W5500、UART2、ML307 socket、ESP mbedTLS、native HTTPS、Config Store、randomness、Event Journal。 |
| 数据权属 | 每驱动拥有物理 epoch/有效性；Manager 拥有当前 route、generation、authenticated epoch、cell lease/revision 与 backoff；Session 拥有应用 session，不能由 IP 事件直接置 ready。 |
| 生命周期 | 通用可选 Ethernet → Wi-Fi → Cellular；现场 `CONFIG_CAB_ETHERNET_CELLULAR_ONLY=y` 时启动不调用正常 STA，Manager 将 Wi-Fi runtime epoch 视为 0，运行上行是 Ethernet → Cellular。手动物理维护可临时 candidate STA，不可升级成 ERP 上行。 |
| 任务并发 | Manager 选择由 ERP/network worker 顺序调用，Wi-Fi/ETH 回调只发布状态/失效；ML307 AT worker 用租约串行化 UART 命令；W5500 native POST 的单个 idle connection 有 atomic flag，不被候选、诊断或 OTA 共用。 |
| 错误恢复 | Wi-Fi/ETH 应用失败退避 1/2/4/8/16/32/60 秒封顶；cell ready lease 45 秒；Wi-Fi recovery probe 有独立 60 秒时钟。恢复较高优先级需独立候选两阶段 ACK 后原子 promotion，不先切掉有效低优先级。TLS 不降级为 HTTP/PPP；POST 不自动重放。 |
| 实现路径 | [Manager](<../main/network_manager.c>)、[HTTPS](<../main/erp_https.c#L345-L554>)、[Wi-Fi RAM SDK](<../main/wifi_link.c#L263-L284>)、[ML307 clock](<../main/ml307_at.c#L21-L40>)、[现场配置矩阵](<R0_CONFIGURATION_MATRIX.md>)。 |
| 目标差距 | R1 明确 adapter 边界；R3 新增 WSS 的 native/cellular stream 与断线/换网语义，现有 POST adapter 不等于 WebSocket；R5 执行真实网络切换、PDP、证书/时间/hostname 和并发实机资格。 |

PR #23 的细节必须保留：

1. W5500 build 下同 origin、带 Authorization 的顺序 native ERP POST 可复用 HTTP/1.1 TLS connection；host/route/物理 epoch/generation 改变或 idle ≥15 秒会关闭。仅完整 HTTP 200 且未 closed 保留；stale socket 失败不自动重放。非 W5500 分支不是同样的长连接缓存。见 [复用实现](<../main/erp_https.c#L388-L554>)。
2. Wi-Fi SDK 使用 `WIFI_STORAGE_RAM`；**不是持久配置只有 RAM**：Config Store 仍将获准配置写入专用 NVS，启动时加载到 driver RAM，见 [驱动存储选择](<../main/wifi_link.c#L263-L284>)。
3. `ml307_at_parse_clock()` 校验固定 29 字符、日期/闰日/2025–2037 和 zone≤96；依 ML307R 语义**数字本身已是 UTC，后缀只验证，不再加减时区**。只在系统时间不足且 PDP eligible 时用未认证 modem/network CCLK bootstrap；不是可信时间证明，TLS 有效期校验仍必须执行，见 [解析](<../main/ml307_at.c#L21-L40>)、[应用条件](<../main/ml307_at.c#L313-L322>)。

钉住源码：[现场禁 runtime STA](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/network_manager.c#L20-L29>)、[HTTPS 复用](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_https.c#L345-L554>)、[CCLK](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ml307_at.c#L21-L40>)。

## 5. Session

| 维度 | 当前实现 |
|---|---|
| 职责 | v1 两阶段 DEVICE_HELLO / DEVICE_SESSION_REPORT 与关联 ACK、ready lease、换网候选会话；不是注册服务，也不是动作授权引擎。 |
| 真实公共接口 | `server_session_init()`/`tick()`/`ready()`/`generation()`/`command_allowed()`/`id()`/`post()`；维护独占时 `server_session_provision_probe()`。见 [Session header](<../main/server_session.h>)。 |
| 内部依赖 | ERP gateway 唯一 origin/凭据、Network、randomness、Config Store、telemetry；维护 probe 还依赖已同步时间及 candidate Wi-Fi epoch。 |
| 数据权属 | `device_id/model/hw_rev` 来自预先可信配置；RAM boot ID、nonce、request ID、active/candidate session ID、lease/report_at。没有自主 Device Instance ID 首次生成/注册/密钥置换。 |
| 生命周期 | init 读配置 → bootstrap ACK → ready ACK → ready → lease 半程报告/ADH 状态变化报告 → 失效后重建。ADH 不在线仍可诚实报告并完成 session；只有 ADH 合格才允许后续领单。 |
| 任务并发 | 普通会话是单 ERP/network task owner。独立 candidate context 成功前不污染 active；维护 probe 必须先 quiesce ERP，不发布 config 或 active Session。 |
| 错误恢复 | ACK 必须绑定 version/type/device/boot/request/nonce/generation/session ID；ready lease 为整数 5–120 秒。超时/网络 generation 变化失效。`protocol=0` 仅显式 legacy 迁移配置，不自动 fallback；不是未来 WSS 故障后的 polling fallback 许可。 |
| 实现路径 | [读取身份和 ready](<../main/server_session.c#L109-L144>)、[关联 codec](<../main/server_session.c#L187-L248>)、[候选与更新](<../main/server_session.c#L333-L412>)。 |
| 目标差距 | R2 设计自主身份、首次注册、密钥生命周期、断电恢复及旧身份迁移；R3 在 WSS 上承载会话与控制 ACK，保留 replay/lease/世代隔离。当前 portal 不能补写 identity，site 在 probe 中只做本地语法验证，不宣称 ACK 绑定 site。 |

钉住源码：[身份和两阶段 Session](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.c#L109-L248>)；[probe 契约](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.h#L21-L36>)。

## 6. ADH

| 维度 | 当前实现 |
|---|---|
| 职责 | 唯一 E100 身份校验、10×4 坐标映射、总线串行化、固定脉冲与一次 FC10；HX118 负责 USB/VCP 生命周期和发送边界。 |
| 真实公共接口 | `adh_local_start()`/`status()`/`operation_status()`、`adh_open_e100_if(row,column,guard,ctx)`、`adh_open_e100()`；维护 acquire/probe/release；下层 `hx118_exchange_at_generation_guarded()`。见 [ADH header](<../main/adh_local.h>)、[HX118 header](<../main/hx118_host.h>)。 |
| 内部依赖 | HX118 transport、Modbus RTU codec、LED、timer、Event Journal 零等待 submit。ADH 不以 Wi-Fi IP 作为动作许可；ERP/local 调用方提供对应 guard。 |
| 数据权属 | USB owner 持有连接/handle/generation；ADH owner 持有身份资格、busy/cooldown、boot-local last operation/unknown count。操作的 durable UUID/result 属 ERP，不属此 RAM 状态。 |
| 生命周期 | start 建立 bus mutex 和身份任务；连接 generation 变化/周期触发 FC03，动作前再次 fresh FC03；维护 release 清空身份，必须重鉴定。unit=1、FW=0x0105、model=0x0814、capability=0x079f，FC10 从 0x0109 写 3 registers，hold=200 ms。 |
| 任务并发 | `adh_identity` **8192 字节、priority 4**，不是旧栈值；100 ms wake / 10 s probe。非阻塞 bus mutex 覆盖身份+动作/维护；USB transport 锁覆盖 TX/RX/handle，guard 在该锁内、提交前最后检查。维护 acquire/release 必须同 task。 |
| 错误恢复 | busy/cooldown/身份错误拒绝发送；RTU exchange timeout 500 ms。可能发送后的 ACK 丢失或无效响应为 UNKNOWN，不再 FC10；有限异常码为 REJECTED。控制器有效 ACK 是 ACCEPTED，非机械确认。 |
| 实现路径 | [ADH identity/task/lease](<../main/adh_local.c#L88-L189>)、[single-send/outcome](<../main/adh_local.c#L191-L290>)、[RTU 常量/映射](<../main/modbus_rtu.c#L4-L131>)、[200 ms 常量](<../main/modbus_rtu.h#L7-L13>)。 |
| 目标差距 | R1 抽边界不能新增第二 opener、绕过 guard 或改变锁序；R3 delivery ACK 与物理结果必须隔离；R5 全40格、断线/拔插、ACK丢失、电源及机械验收。源码注释的历史确认不算本轮实机证据。 |

钉住源码：[8192 task 与唯一动作路径](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_local.c#L124-L290>)、[RTU wire](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/modbus_rtu.c#L4-L131>)。

## 7. ERP

| 维度 | 当前实现 |
|---|---|
| 职责 | 同一 worker 编排命令 claim/poll、动作授权 guard、持久化、result 重试和启动恢复；复用 ADH，不直接构造第二套 Modbus。 |
| 真实公共接口 | `erp_worker_start()`/`activate()`/`request_quiesce()`/`is_quiescent()`/`pending_receipt()`；客户端 `erp_gateway_poll()`/`report()`/`command_is_current()`；journal load/find/save。见 [worker](<../main/erp_worker.h>)、[gateway](<../main/erp_gateway.h>)。 |
| 内部依赖 | Session、Network、Config Store、UTC clock、ERP journal、ADH、ML307 start、telemetry/OTA service；网关拥有唯一远端 origin/Authorization。 |
| 数据权属 | worker 独占 active journal snapshot、claim guard、quiescence；命令 UUID/expiry/row/column 与本地 generation 分离。journal 拥有 durable receipt/历史与 watermark，服务器必须维持 UUID/expiry 不变。 |
| 生命周期 | start 验证网关/操作存储，分配 parked worker；health 后 activate。每圈先刷新网络和 Session；已有 pending 先补报，否则合格时 poll；动作前写 UNKNOWN，动作后写结果并立即 report；无 pending 才能 event/OTA。 |
| 任务并发 | `erp_worker` stack **12288**、priority 3，HTTP/业务顺序执行；默认 delay 2500 ms，非 cellular poll 成功可 500 ms，成功回执后可 `continue`。quiesce 请求立即进入最终 guard，确认需等待本次执行、落盘及交换完成。 |
| 错误恢复 | 已有 UUID 只报既有结果；expiry watermark 拒绝旧 claim。预写失败不执行并终止 worker；后写失败保留此前 durable UNKNOWN。pending 在 report 成功且后续 journal persist 成功后清除；重启绝不恢复物理动作。 |
| 实现路径 | [guard/execution](<../main/erp_worker.c#L87-L171>)、[loop/receipt priority](<../main/erp_worker.c#L174-L235>)、[start](<../main/erp_worker.c#L239-L266>)、[64-entry journal 契约](<../main/erp_journal.h#L13-L21>)。 |
| 目标差距 | R1 分离 orchestration/transport/command 接口但保留单 owner；R3 删除生产 poll，以 WSS command + durable result 代替，不能将重连/redelivery 变成重复物理动作；R5 验证服务器幂等及断电窗口。有限64 UUID历史不是无限 exactly-once。 |

钉住源码：[预写、回执优先和真实 polling](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.c#L116-L235>)。

## 8. StorageEvent

| 维度 | 当前实现 |
|---|---|
| 职责 | 三种独立持久化域：Config Store 配置/迁移/CAS；ERP journal 安全操作记录；Event Journal 有界 durable outbox。telemetry 取权威快照并上传，不变成控制来源。 |
| 真实公共接口 | `config_store_init()`、`config_store_get_*()`、`config_store_apply_patch()`、`config_store_setup_snapshot()`/`config_store_setup_begin()`/`config_store_setup_commit()`/`config_store_setup_end()`；`erp_journal_load()`/`erp_journal_find()`/`erp_journal_save()`；`event_journal_init()`/`event_journal_submit()`/`event_journal_flush_one()`/`event_journal_append()`/`event_journal_peek()`/`event_journal_ack()`/`event_journal_get_stats()`；`telemetry_snapshot()`/`telemetry_upload_one()`。 |
| 内部依赖 | NVS、mutex/queue、randomness 安装 ID、ERP/Session 认证上传、各 owner 的状态快照。 |
| 数据权属 | `gateway_cfg` 保存 schema2/revision 业务配置和本地/远端独立凭据；default NVS保存ERP记录，以及由独立provision_ap_key owner管理的`setup_ap/password_v1` AP密码；独立 `event_log` 保存事件安装ID/sequence/队列。secret不属于HTTP DTO；一般遥测不含password/key/token/IMEI/ICCID。 |
| 生命周期 | Config init 在消费者前；配置 durable commit 后 ACK，重启才生效。events submit 只 RAM stage → priority-1 writer 落盘 → 网络 peek oldest → exact authenticated ACK 后删除。ERP 持久化遵循动作前后顺序。 |
| 任务并发 | Config 锁和启动 revision lease 排斥并发 console CAS；ERP journal 单 ERP owner；event staging=8、durable=16、payload≤256 bytes，writer stack3072/priority1；控制路径只零等待 submit，非 ISR-safe。 |
| 错误恢复 | 未知 schema/损坏/commit 不确定 fail closed，不自动 erase。事件满拒新、不覆盖未 ACK 历史；存储写失败需重启或服务，events 故障不授予/阻止物理动作；ERP 预写失败必须阻止动作。错/stale/out-of-order event ACK 不删下一条。 |
| 实现路径 | [Config 公共契约](<../main/config_store.h>)、[Event 公共契约](<../main/event_journal.h>)、[ERP journal](<../main/erp_journal.h>)、[Telemetry](<../main/telemetry.c#L14-L105>)、[OTA 分区](<../partitions.ota.csv>)。 |
| 目标差距 | R1 持久数据格式/ownership/version 契约独立化；R2 新 identity/key 的原子状态及迁移；R3 WSS outbox 保留 exact ID 和去重；R4/R5 电源故障/旧固件reader/分区容量与有线迁移资格。不能靠 app OTA 改 partition table。 |

分区偏移是当前 OTA layout 的静态事实：`gateway_cfg=0x110000/0x6000`、`event_log=0x118000/0x8000`，双 2 MiB OTA slot；不是对任一已部署设备实际分区的测量。

钉住源码：[Config ownership/CAS](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/config_store.h#L27-L81>)、[Event staged/durable/ACK](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/event_journal.h#L11-L70>)。

## 9. FirmwareOTA

| 维度 | 当前实现 |
|---|---|
| 职责 | ESP32 signed manifest 编码/校验、同源认证 HTTPS 流、native OTA 写入及 boot selection、boot health/rollback；ADH ISP 只提供独立 preflight/state 边界。 |
| 真实公共接口 | `ota_manifest_encode()`/`verify()`、`ota_digest_verify()`、`ota_manager_install()`/`pending()`/`confirm_health()`；`ota_service_tick()`/`status()`/`parse_manifest()`；`adh_isp_init()`/`cancel()`/`run()`。见 [OTA header](<../main/ota_manager.h>)、[ISP](<../main/adh_isp.c>)。 |
| 内部依赖 | release build policy、RSA/SHA256、IDF app/OTA/rollback API、Session、Network generation、same-origin transport、ADH maintenance lease、Event Journal。无新第三设备凭据。 |
| 数据权属 | release target/model/counter/public key 是可信构建输入，不是 config/manifest 可改；manifest/image 为不可信输入；服务 RAM status 不等于 boot 健康证明。签名私钥不进固件。 |
| 生命周期 | worker 在 ready 且无 pending 时 tick；默认300秒检查，无更新延长到3600秒；验证签名/target/counter/size 后流式下载/验digest/native image，再选 boot slot/restart；下次 main health 确认。**当前默认空 target/key、counter=0，service disabled**。 |
| 任务并发 | 同步占用 ERP worker；ADH maintenance acquire/release 同 task；stream 绑定 immutable network generation，不能借重连改下载对象；候选连接、POST cache 和 OTA stream 分离。 |
| 错误恢复 | 不可信/错误 manifest、digest、generation、长度、native image 失败不提交 boot；已 acquire 的维护锁清理释放；boot commit 不是 boot healthy。生产 `adh_isp_run()` 即使 preflight 通过仍返回 NOT_SUPPORTED，不进入硬件、不发 Modbus；host simulate 不是设备功能。 |
| 实现路径 | [默认空 policy](<../main/ota_release_policy.h#L1-L21>)、[service](<../main/ota_service.c#L194-L250>)、[install](<../main/ota_manager.c>)、[ISP stub](<../main/adh_isp.c#L14-L80>)、[双槽 layout](<../partitions.ota.csv>)。 |
| 目标差距 | R4 才授权配置 release policy、设计/实现 Recovery 和真实 ADH ISP transport/电气入口/恢复流程；R5 验证签名、换网、断电、坏镜像、回滚、恢复。当前含安全代码边界 ≠ 可发布 OTA/ISP 产品。 |

钉住源码：[disabled policy](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_release_policy.h#L1-L21>)、[服务启用判断](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_service.c#L16-L34>)、[生产 ISP拒绝/host仿真隔离](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_isp.c#L14-L80>)。

## 10. Maintenance

| 维度 | 当前实现 |
|---|---|
| 职责 | 有界本地配网、串口配置维护、显式 Lab-only 本地 HTTP、LED/About 诊断；不提供远程shell、自动注册、服务器扫描或第二 Network Manager。 |
| 真实公共接口 | `wifi_provisioning_start()`/`activate()`/`active()`；`config_store_register_console()` 和 UART `config-status`/`config-update`；`serial_console_start()`；ADH maintenance lease；`server_session_provision_probe()`；可选 `local_http_start()`。 |
| 内部依赖 | provisioning owner、button、portal、Wi-Fi 单 driver、randomness、Config Store setup lease、ERP quiescence/pending query、ADH bus、Session codec、LED。 |
| 数据权属 | 临时candidate/保存快照/CSRF/window deadline与AP密码运行副本在owner RAM；业务配置由Config Store持久化，AP密码由独立[provision_ap_key](<../main/provision_ap_key.c#L84-L139>) owner保存于default NVS的setup_ap/password_v1，commit及读回确认后才输出，窗口结束擦除RAM副本。portal不写device identity/protocol；缺身份可以显示门户但不能验证/提交服务器配置。串口token与远端ERP key职责分离。 |
| 生命周期 | valid absent Wi-Fi 可首次窗口；OTA health 后才 activate 物理长按。quiesce → 可选停止 Lab HTTP → ADH lease → startup revision lease → scan/AP-only → 停 AP 再 candidate STA/DNS/TLS/auth/bootstrap/ready → durable CAS+reboot 或恢复。现场已完整配置 Ethernet/Cell profile 不因缺 Wi-Fi 自动进入窗口。 |
| 任务并发 | `wifi_setup` stack16384/priority3，portal stack14336/priority4；command queue=1；ERP完成 in-flight 后才认 quiescent。现有 radio owner 协调 RF/SAR，AP 与 STA 测试不假设 APSTA 信道独立。 |
| 错误恢复 | 无身份显示 identity_missing，不猜身份；未知/损坏 config 不是首次使用。lease revision 不符 freeze/reboot，不向新 revision rebase。pending receipt 时禁止改 origin/site；commit 或 radio outcome 不确定保持 reboot_required，不盲重试。 |
| 实现路径 | [维护入口/lease](<../main/wifi_provisioning.c#L263-L299>)、[现场无WiFi admission](<../main/wifi_provisioning.c#L406-L475>)、[身份不可由setup写入](<../main/config_store.h#L44-L53>)、[serial](<../main/serial_console.c#L24-L43>)、[本地控制边界](<../main/main.c#L133-L185>)。 |
| 目标差距 | R1 明确 maintenance 协议和超时恢复；R2 将自主注册作为新增状态，不伪装成 portal 已有能力；R3 quiescence 需覆盖 WSS reader/writer；R4/R5 维护恢复、真实按钮/AP/RF 与生产隔离实测。 |

钉住源码：[quiesce/maintenance/revision lease](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/wifi_provisioning.c#L263-L299>)、[现场 admission 与任务](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/wifi_provisioning.c#L406-L475>)。

### 10.1 跨模块随机源与RF/SAR资源边界

保留原架构的重要安全说明：[runtime_random公共契约](<../main/runtime_random.h#L5-L14>)要求在Wi-Fi/ADC初始化前用短ESP32-S3 SAR熵窗口为进程级、互斥锁保护的mbedTLS CTR_DRBG播种，返回前关闭SAR。唯一Wi-Fi owner在每次配网RF转换前进入同一串行SAR-off屏障；只有已知RF-off或RF成功启动并处于WIFI_PS_NONE后才报告完成，转换中/未知状态不被视为合格新熵。TLS、session/request nonce、event installation ID与随机凭据使用该检查路径，不以时间戳/常量降级，不假设esp_fill_random在所有状态总有活跃硬件熵。

当前工程没有其他ADC使用者；未来新增ADC必须协调同一所有权，不能与RF并发启用临时SAR。这个约束不表示硬件熵本轮已实测，失败仍须上抛并停止依赖它的操作。固定实现：[runtime_random pin62](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/runtime_random.c>)。

## 11. 后续实施与交接

可执行差距、依赖、验收及停止条件见 [R0 Implementation Gaps](<R0_IMPLEMENTATION_GAPS.md>)；配置值与profile见 [配置矩阵](<R0_CONFIGURATION_MATRIX.md>)，通信承载与协议现状见 [通信基线](<R0_COMMUNICATION_BASELINE.md>)。总入口/Delivery 见 [R0 WorkPackage](<R0_WORKPACKAGE.md>)；跨阶段迁移责任、证据定位与重新授权见 [R0 Migration Handoff](<R0_MIGRATION_HANDOFF.md>)。八模块源码事实不自动授予后续代码、硬件、生产网络、发布或 Git 写操作权限。
