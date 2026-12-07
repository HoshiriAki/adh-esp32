> **Owner 指令更新（2026-12-07）：** 本文原有 R1–R5 分阶段执行顺序已被 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md) 取代。下文保留的旧阶段内容只用于追溯设计差距和实现约束，不得据此重新拆包或要求 R0 硬件资格先于 R1 软件实现。

# R0 实现差距、阶段工作包与停止条件

## 1. 定位与精确基线

本文是 [R0 WorkPackage](<R0_WORKPACKAGE.md>) 的实施输入，不是功能完成报告。实际八模块、九维接口与 ownership 已在 [Architecture](<ARCHITECTURE.md>) 逐一展开；本页将**现有实现、目标差距、可执行工作、进入/退出条件和证据缺口**分开。原 R1 模块化 → R2 身份 → R3 WSS → R4 OTA/Recovery 的分阶段拆分已由 Owner 2026-12-07 指令合并为单一 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md)：全双工、网络、默认启用、OTA、远程调试及必要 Server SDK 适配。R0 硬件资格延期至现场，不作为 R1 软件实现前置；R0 仍 BLOCKED，R1 已获范围限定的实现授权。

| 字段 | 值 |
|---|---|
| 当前源码 | `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` |
| 源码 Tree | `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f` |
| PR #23 source | `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` |
| 本轮实际资格 | 既有同SHA Host 25项：20 PASS/5 FAIL、整体FAIL；IDF v5.5.6现场profile build / artifact / 验证前后worktree PASS；硬件NOT_RUN；完整R0 BLOCKED；Owner验收PENDING。 |

文档编辑没有重跑 tests/build、没有修代码、没有连接设备或业务服务。上述为 Root 汇集的真实本轮既有执行，非其他历史版本资格。细目、精确退出码、摘要及脱敏方式只以 [Verification](<R0_VERIFICATION.md>)、[Evidence](<R0_EVIDENCE.json>) 为准。原始日志/ZIP 当前仅 Owner 本地持有，不能伪造 remote URL 或声称交付者均可访问；**证据可取得性仍是交接缺口**。

## 2. 能力状态：不得将边界代码写成产品能力

| 事项 | 62c86ac 当前事实 | 未实现/未证明部分 |
|---|---|---|
| 模块化 | 多 C 文件、逻辑 owner 与锁，见 [八模块](<ARCHITECTURE.md#3-systemboot>)。 | 没有已独立交付的八组件管理层/统一生命周期与资源预算。 |
| 网络 | 现场 Ethernet → Cellular；禁正常 runtime STA；显式维护 candidate STA 仍存在，见 [启动条件](<../main/main.c#L102-L117>)、[Manager过滤](<../main/network_manager.c#L20-L29>)。 | 不是所有profile都禁Wi-Fi；AP维护不等于Wi-Fi ERP上行。链路/DHCP不等于业务ready。 |
| HTTPS | W5500 native ERP 顺序 POST 条件复用、接口/epoch/generation绑定、15s idle过期，见 [复用](<../main/erp_https.c#L345-L554>)。 | 不是WSS；不是ML307 TLS自动具有同一缓存；失败POST不自动重放。 |
| Session | HTTP bootstrap/ready与严格关联ACK，预先配置device身份，见 [身份加载](<../main/server_session.c#L109-L125>)。 | 无自主Device Instance ID、首次enrollment、密钥签发/轮换/吊销闭环。 |
| ERP | 生产worker仍调用 `erp_gateway_poll()`，先持久化UNKNOWN再单次动作、优先补报，见 [worker](<../main/erp_worker.c#L116-L235>)。 | 目标WSS Full-Duplex-Only未实现；禁止用legacy配置为未来polling fallback背书。 |
| ADH | `adh_identity`栈8192、ERP栈12288；fresh FC03、guard、一次FC10、固定200ms，见 [ADH](<../main/adh_local.c#L124-L259>)、[ERP task](<../main/erp_worker.c#L239-L265>)、[RTU](<../main/modbus_rtu.h#L7-L13>)。 | 未完成本轮40格/机械/断电/拔插实测；ACCEPTED不证明机械状态。 |
| Storage | 专用NVS保存配置；Wi-Fi SDK为RAM storage；事件staging与durable分离，见 [SDK RAM](<../main/wifi_link.c#L263-L284>)、[Event contract](<../main/event_journal.h#L31-L69>)。 | RAM SDK不等于断电丢配置；16条事件及64条UUID历史不是无限可靠队列/exactly-once。 |
| CCLK | 日期/格式/后缀校验；数字已UTC，不扣时区；未认证modem clock仅启动TLS时间，见 [parser](<../main/ml307_at.c#L21-L40>)、[应用](<../main/ml307_at.c#L313-L322>)。 | 不是可信时间证明，不可绕过证书time/hostname/chain校验。 |
| ESP32 OTA | 签名/digest/native OTA/health代码已存在。 | 默认release policy为空/0所以service disabled；尚无本轮设备OTA资格，见 [policy](<../main/ota_release_policy.h>)、[enabled](<../main/ota_service.c#L16-L34>)。 |
| ADH ISP | preflight/state及host simulation。 | 生产run在验证后NOT_SUPPORTED，无真实ISP电路/transport/恢复闭环，见 [stub](<../main/adh_isp.c#L14-L80>)。 |

以上源码的固定基线：[worker回执优先/当前polling](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.c#L116-L235>)、[ADH8192](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_local.c#L124-L159>)、[HTTPS](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_https.c#L345-L554>)、[CCLK](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ml307_at.c#L21-L40>)。其余各模块固定范围见 [Architecture](<ARCHITECTURE.md>)，不能随分支HEAD漂移解释本轮事实。

## 3. G0：先关闭R0资格与交接缺口

**Owner角色：** R0集成负责人协调测试负责人/证据保管人；Owner决定是否授权修复，不由文档作者自动实施。

| 缺口 | 已知事实 / 禁止推断 | 下一步与退出证据 |
|---|---|---|
| G0.1 Host失败 | 25项中#2 `uxTaskGetStackHighWaterMark`未声明；#5提取片段的`time`声明问题；#15未变异ADH基线编译失败、内部capture未输出stderr，**根因未知**；#23 enum/int sign-compare；#25 `https_release_idle_connection`未定义。 | 另行获准后原样复现、取得完整compiler/linker stderr，分离Host shim/提取测试与真实生产缺陷；每一项有修复评审与同新SHA重跑证据。不因IDF build成功把Host失败改PASS，不在本次文档任务中修测试。 |
| G0.2 硬件NOT_RUN | 现场归档历史不等于本轮目标设备验收。 | Owner授权、明确设备/接线/工装/安全观察后执行 [现场基线矩阵](<FIELD_BASELINE_R0.md>)；逐项输出PASS/FAIL/NOT_RUN和原始证据，不跨层级替代。 |
| G0.3 证据可取得性 | 原始日志与ZIP仅Owner本地，公开脱敏摘要/hash不等于原始附件可下载。 | 证据保管人提供受控可访问位置、权限、hash/保留期或明确交接限制，验证接收者能取得；不得公开秘密或伪造URL。 |
| G0.4 验收/变更授权 | R0资料可交付不表示Owner已验收，更不表示准许进入R1或发布。 | Owner分别确认资料验收、残余风险、代码修复任务和后续阶段授权；完整R0继续BLOCKED直到全部适用门槛满足。 |

**R1 当前前置条件（Owner 2026-12-07 修订）：** 已具备精确 PR23 业务兼容基线、G0.1 软件资格和获准原始证据；Owner 明确授权在 R0 硬件资格未完成时开展 [统一 R1 WorkPackage](R1_WORKPACKAGE.md)。HW-01 至 HW-17 延期到现场，不标记 PASS，也不阻塞 R1 软件实现。R0 正式验收仍 PENDING；R1 软件完成不等于 R0 PASS 或生产发布许可。

## 4. 旧 R1 模块化计划（已合并至统一 R1；仅保留为实现约束）

| 工作项 | 涉及模块 | 实施交付与退出条件 |
|---|---|---|
| G1.1 生命周期 | SystemBoot/全部 | 定义init/start/activate/quiesce/stop/failed状态和依赖，保留health-before-command屏障。给每模块明确owner/错误返回/线程调用契约；不得增加第二Wi-Fi/Modbus owner。 |
| G1.2 接口和数据 | Network/Session/ERP/ADH/StorageEvent | 从现有真实header提取边界，配置/操作journal/event schema分别版本化。保留native epoch/generation与USB generation独立，preserve前后persist及final guard。用接口级故障注入证明无重复FC10。 |
| G1.3 并发预算 | 全部 | 记录任务栈、优先级、队列容量、阻塞点、锁序和时限；保留ADH8192与PR23高水位诊断，不用未经实测的“缩栈优化”破坏基线。证明控制路径不等待事件flash/network。 |
| G1.4 等价回归 | 集成/测试 | 获准后对新的精确SHA跑25项、现场profile构建及受控业务兼容回归；独立审查diff。静态分析不能替代既有失败关闭和实机资格。 |

钉住前置契约：[ERP激活/维护边界](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.h#L6-L18>)、[ADH final guard契约](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/hx118_host.h#L23-L46>)。

## 5. 旧 R2 身份计划（仅将全双工所需的最小握手纳入统一 R1）

**当前起点：** [Session init](<../main/server_session.c#L109-L125>)读取可信预配置identity；[setup commit](<../main/config_store.h#L44-L53>)不能写identity/protocol。不能把portal验证现有Access Key称为enrollment。

| 工作项 | 模块/依赖 | 实施交付与退出条件 |
|---|---|---|
| G2.1 身份模型 | Session/StorageEvent/SystemBoot；依赖R1 | 定义自主Device Instance ID的生成、持久化、唯一性、factory/reset/更换主控语义；使用合格随机源，不能混用USB序列、event installation ID、boot ID。给出原子首次创建和断电恢复状态机。 |
| G2.2 首次注册/凭据 | Session/Network/Maintenance；需服务端契约 | 定义bootstrap信任、注册请求/响应绑定、密钥交付/保存/轮换/吊销、重试幂等及绑定冲突；没有服务端实现与可控环境时保持BLOCKED，不能测试真实业务服务器。 |
| G2.3 旧身份迁移 | StorageEvent/ERP/Maintenance | 设计已有device配置/凭据迁移和失败回退，pending receipt不能漂移到其他origin/site或新业务主体；旧journal仍可读，不重新执行旧UUID。 |
| G2.4 验收 | 测试/Owner | 提交schema/协议/威胁与密钥生命周期评审；完成新装、重复注册、断电、身份冲突、错误绑定、撤销和迁移测试。公开交付只含脱敏证据，不含secret。 |

钉住起点：[预配置身份](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.c#L109-L125>)、[setup不能写identity](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/config_store.h#L44-L53>)。

## 6. 旧 R3 WSS 计划（已整体并入统一 R1）

**当前起点：** [worker loop](<../main/erp_worker.c#L174-L235>)仍是HTTPS轮询；[Session codec](<../main/server_session.c#L187-L248>)为HTTP交换；[POST接口](<../main/network_manager.h#L47-L53>)不提供WebSocket帧/stream能力。目标契约与基线比较见 [Communication Baseline](<R0_COMMUNICATION_BASELINE.md>)。

| 工作项 | 模块/依赖 | 实施交付与退出条件 |
|---|---|---|
| G3.1 Native/cell transport | Network；依赖R1/R2 | 实现证书/hostname/time验证WSS、bounded upgrade/framing/read/write、ping/pong、backpressure、最大帧/深度/队列、超时；ML307继续唯一UART/TCP owner，不借modem未证实TLS或HTTP降级。 |
| G3.2 Session和换网 | Session/Network | 每次断线/route generation变化作废旧会话授权；候选恢复前不切断有效上行；明确active/candidate WSS连接资源和提交点，不能照搬当前idle POST cache当WSS已完成。 |
| G3.3 命令/回执/outbox | ERP/ADH/StorageEvent | server push →鉴权/lease/UUID→durable UNKNOWN→fresh身份/final guard→one FC10→durable result→确认；delivery ACK与physical result分离。事件exact ACK删除、pending回执优先于普通telemetry/OTA，保留重启与换网重试ID。 |
| G3.4 移除polling | ERP/Session/构建/测试 | 删除生产周期poll和pollfallback入口，不以协议协商、legacy mode、环境变量或隐藏重试重开poll。旧polling只保留非生产兼容测试输入；缺WSS服务应明确不可用，不回退领单。 |
| G3.5 验收 | 测试/集成/服务端Owner | 可控服务端验证双向push、重复/乱序/过期帧、ACK丢失、重连、换网、cell socket失败、quiescence、持久化故障。新SHA证据和静态检查证明生产无poll调用，非单纯“能连上WSS”。 |

钉住不可丢语义：[worker预写及优先result](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.c#L116-L235>)、[exact event ACK](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/telemetry.c#L77-L104>)。

## 7. 旧 R4 OTA / Recovery / ADH ISP 计划（OTA 并入统一 R1；物理 ISP 仍受限）

| 工作项 | 模块/依赖 | 实施交付与退出条件 |
|---|---|---|
| G4.1 Release信任输入 | FirmwareOTA/发布Owner；依赖前序门槛 | 对精确板型/硬件版本核准target/model/key/counter/max size；明确签名与配置授权分离、离线签名与公钥轮换。**不得在本次R0中填空policy或启用OTA**。 |
| G4.2 ESP32 OTA闭环 | FirmwareOTA/SystemBoot/StorageEvent/ERP | 保留pending结果优先、独占维护、stream generation绑定、digest/native验证后才commit boot；补明确健康超时、失败回滚及旧reader兼容，不把boot committed报告成boot healthy。 |
| G4.3 Recovery/分区迁移 | SystemBoot/FirmwareOTA/StorageEvent；需目标设备布局 | 确认实际Flash/分区及容量，形成有线迁移、救援镜像、不可启动/坏NVS恢复方案和操作停止/回退程序；不能让app OTA重写partition table，不能假定仓库layout就是现场实测。 |
| G4.4 真实ADH ISP | FirmwareOTA/ADH/Maintenance；需协议、电气与目标确认 | 单独提供ISP协议/boot-entry/引脚/供电/输出抑制、identity、erase/write/verify/reboot、断电恢复与可恢复失败状态；继续共享maintenance owner。host simulation不能关闭此缺口。 |
| G4.5 验收 | 测试/硬件/发布Owner | 受控签名错误/target错误/digest失败/长度不符/旧counter/断网换网/断电/rollback/recovery矩阵；若ISP入口未确认，ISP保持NOT_SUPPORTED而不是猜GPIO或重发控制。 |

钉住起点：[空policy](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_release_policy.h#L1-L21>)、[OTA维护和服务](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_service.c#L194-L250>)、[生产ISP stub](<https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_isp.c#L35-L45>)。

## 8. 现场整机资格（延期至统一 R1 交付后）

**依赖：** 前序阶段实现和证据在其精确SHA可重现；测试执行、风险接受、发布授权分别签认。

- Network：目标柜机W5500/ML307实际线束、DHCP/PDP资格、Ethernet↔Cell切换恢复、长稳/弱网；保持现场profile禁runtime STA，AP维护与ERP上行隔离；验证CCLK/TLS拒绝案例而非只看注册状态。
- ADH/ERP：40格全覆盖，USB拔插/身份变化/ACK丢失/重复UUID/重启、前写失败与后写失败；记录ACCEPTED和机械观察分别结果，不以HTTP/WSS ACK替代。
- StorageEvent：有界队列满、flash提交不确定、精确ACK、pending回执跨断电恢复、schema迁移；证明操作安全不依赖普通event队列是否可用。
- FirmwareOTA/SystemBoot：双槽真实布局、健康检查/回滚、有线恢复及ADH ISP单独资格；未实现功能继续NOT_SUPPORTED/NOT_RUN，不用测试仿真覆盖。
- Maintenance：按钮确认、AP-only及STA候选转换、revision冲突、pending目标变更、取消/超时/失败恢复、生产profile无控制HTTP入口、无secret泄漏。
- 交付记录至少绑定source SHA/Tree、profile/工具链、artifact hash、设备/硬件版本、逐项命令与退出码、原始证据位置和访问限制、差距/停止条件、接收人验收。发布/硬件操作仍需Owner显式授权。

## 9. 全阶段停止条件与责任交接

任一条件发生即保留现场证据、报告Owner，不绕过、不静默降级：

1. 源码SHA/Tree/profile不匹配、未确认的用户并发源码改动，或证据实际来自其他版本。
2. 操作journal不可读/预写失败、可能发送FC10后的结果不明、旧UUID要求再次执行、pending回执的目标将被改变。
3. 身份/lease/generation不一致，网络/TLS/时间条件不满足；严禁转HTTP、PPP或polling fallback掩盖目标WSS不可用。
4. 配置commit或radio恢复不确定、revision lease冲突；不得自动erase、rebase配置快照或盲重试提交。
5. 硬件接线/ISP入口/分区布局未确认、需要生产凭据或生产服务、超出明确批准的测试设备/安全窗口。
6. 原始证据不可取得、失败根因未确定或Owner未验收；可以交付带缺口的资料，不能签成完整R0 PASS。

实施人员交回：精确差异、真实执行日志/状态、未关闭风险及下一owner；验证人员独立记录可复现性和证据资格；Owner单独接受残余风险并授权下一阶段。更完整交接、Delivery与文档逻辑目录映射见 [R0 WorkPackage](<R0_WORKPACKAGE.md>) 和 [Migration Handoff](<R0_MIGRATION_HANDOFF.md>)。Owner 已授权在 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md) 范围内进行代码、配置、测试、构建、证据和必要 Git 交付；本授权不包含现场硬件操作、生产服务器业务操作、Flash/NVS/eFuse、Merge、Deploy 或 Release。
