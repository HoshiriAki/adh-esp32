# R0 兼容、恢复与工程交接

> **G0.1 Host Regression = PASS；R0 仍 BLOCKED；Owner 已授权统一 R1 实施，硬件资格延期至现场。** 2026-12-06 的 `62c86ac`（20/25）见[历史索引](R0_EVIDENCE.json)；2026-12-07 的 `28c0726`（25/25，Mutation 5/5，负控及黄浦现场构建 PASS）见 [G0.1 机器索引](G0_1_HOST_REGRESSION_EVIDENCE.json)。[R0 工程包](R0_WORKPACKAGE.md)统一精确源码/Tree 与当前资格。本次只同步文档，未运行 Host、Mutation 或 Build；不授予迁移、修改生产链路或实机操作权限。

## 1. 当前就绪性、责任与执行权限

| 项目 | 真实状态/下一责任 |
|---|---|
| Producer | 本地工程Agent：完成源码映射、文档、既有真实验证摘要和docs-only交付 |
| 文档复核 | 架构/契约并行核源码，集成者检查diff、链接、引用、脱敏、证据hash和远端回读；不冒称独立安全审计 |
| Receiver | 下一工程Agent：先接受精确范围及取得证据，再开始新授权任务；无接收回执不声称已转交责任 |
| Owner | HoshiriAki项目Owner：接受/拒绝本包范围、批准后续修复及硬件/迁移/发布权限；当前验收PENDING |
| 当前授权 | Owner 已授权按 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md)开展一个整包的设备端/服务端实现、软件测试、构建和证据记录；R0 硬件资格延期至现场。该授权不包含现场操作、Flash/NVS/eFuse、生产部署、Merge/Release 或修改 PR23 |
| 写权协调 | 本轮所有写入限文档；下一执行者重读远端和工作区，协调不并发覆盖。仓库未实现 Agent 租约/机器 fencing，交接文本不能强制撤销其他写者 |
| in-flight effects | 本轮无设备/真实 ERP 副作用。未查询现场设备，不推断现场 operation 队列、NVS、运行槽或机械状态为空/确定 |
| 当前阻塞 | R0 仍等待 G0.2 现场硬件资格（NOT_RUN）和 G0.4 Owner 正式验收；不阻塞 Owner 已授权的 R1 软件实现。未来敏感硬件记录需获准保管位置。Factory Recovery/安全迁移仍是发布边界，不得通过默认 factory flash 绕过 |

可以立即继续的是 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md) 明确范围内的固件/Server SDK 实现、软件测试、构建和证据记录。不得把本文件当成开柜、Flash/NVS/eFuse、生产服务操作、Merge、Deploy 或 Release 的许可。

## 2. 兼容性与恢复基线

以下记录现状与未来转换边界。精确现有接口、schema和持久化语义见[通信/存储契约](R0_COMMUNICATION_BASELINE.md)、[配置契约](CONFIGURATION.md)、[ERP去重](ERP_DEDUPLICATION.md)、[事件队列](EVENT_JOURNAL.md)、[OTA](OTA_DESIGN.md)。未实施迁移、未进行生产备份/还原、未访问真实凭据。

| 范围 | Source → Target及消费者 | 单一写权/切换原则 | 恢复与禁止项 | 退役前证据 |
|---|---|---|---|---|
| 模块化R1 | 当前C入口/头文件/FreeRTOS任务→职责清晰C模块；所有caller、host stubs、SDK间接契约 | 每个状态一个owner；先列API/数据/锁/任务和依赖闭包；外部业务/wire不随整理暗改 | 可回退至已验证旧源码版本，不回滚已发生的物理动作；不以改mock掩盖不变量回归 | 正常/负例/并发/故障/完整25命令+相同profile；变化SHA重验 |
| 配置/身份R2 | 手工预置NVS→自主Device Instance ID/enrollment/密钥握手；固件、配置工具、门户、服务器 | 逐项区分设备实例/服务端ID/柜机业务ID/密钥；定义schema与服务器映射；唯一Config Store，不建双写权威 | 更新用增量patch/预期revision，不把init-image用于旧设备；ACK丢失先读revision不盲重补丁；持久化不确定按当前fail-closed | 首次无身份、断网、重复注册、旧凭据/旧schema、轮换/撤销/恢复的正负例与Owner密钥策略 |
| 通信R3 | 当前polling/session-v1/SDK HTTP消费者→WSS唯一生产通道 | 固件+服务器+SDK协调cutover；只一个可提交业务任务的通信owner，不并行poll与WSS取单 | 切换前可整体回到另行批准的旧基线；**新生产WSS运行时不得保留HTTP polling回退**。未知执行先对账，不能靠重连重发FC10 | WSS握手/身份/消息schema/排序/去重/ACK/TTL/取消/心跳/背压/持久恢复设计、host+SDK+真实网络故障证据 |
| 事件/回执 | 当前ERP durable ledger与独立event_log→按阶段受控兼容 | 两类数据不同owner/确认语义；网络切换不改变持久operation身份；序列/水位不复用为新物理执行授权 | 保留未ACK记录及未知状态；满载拒绝/背压，不通过删除未确认数据“恢复”吞吐；重启只恢复报告 | 崩溃窗口、提交不确定、重复/乱序ACK、满载/损坏与磨损边界 |
| OTA/分区R4 | 当前双槽软件签名框架+空release policy→完整签名发布/A-B/可用Recovery | release policy由发布工程受控输入，不由远端配置写入；只写非活动槽，保持配置/ledger权属 | 分区变化不能靠普通app OTA完成；设备物理容量/运行槽/安装布局未知即停；不默认factory flash、不擦NVS、不动eFuse | 真实兼容Recovery≤1MiB及hash、可信签名来源、源/目标分区识别、升级失败/回滚/断电演练 |
| 硬件R5 | 黄浦历史单项能力→指定板/镜像/接线/全40格/网络/长稳资格 | 控制owner不变；设备操作单独授权和安全隔离，机械门实际反馈与Modbus ACK分开 | 物理副作用不可由Git revert补偿；UNKNOWN必须对账/受控人工检查，不自动补发或“反向动作” | [17项真实硬件矩阵](R0_VERIFICATION.md#5-真实硬件验收矩阵)逐项原始证据、Owner验收与维护窗口 |

兼容窗口不能无限期“临时双写”。R3旧路径退役时间/版本目前**未批准**：须先列全部运行设备、服务器、SDK和配置工具消费者，定替代与回退窗口，记录命中/剩余消费者、明确Owner和关闭条件；替代通过后一次受控切换，保留历史解码/证据，不能因静态零引用就删除受支持协议。

## 3. OTA/Flash具体停止边界

[分区表](../partitions.ota.csv)保留nvs 0x9000/0x6000、phy_init 0xf000/0x1000、factory 0x10000/0x100000、gateway_cfg 0x110000/0x6000、otadata 0x116000/0x2000、event_log 0x118000/0x8000、ota_0 0x120000/0x200000、ota_1 0x320000/0x200000；末端0x520000，表声明至少8MiB，黄浦profile为16MiB。配置值不等于本轮实际芯片读回。

当前新应用0x149bc0，大于factory 1MiB；没有合格的小型factory Recovery及完整新机/有线迁移包。**禁止照SDK构建输出的默认flash命令刷factory。** [offline manifest工具](../tests/ota_flash_manifest.py)只是审阅计划生成器，不识别当前设备、不授权执行、不激活槽位，不替代签名OTA manifest。

[release policy](../main/ota_release_policy.h)默认target/key为空、model/counter为0，OTA生产发布未就绪；[OTA manager](../main/ota_manager.c)的软件验签/下载hash/非活动槽写入/健康确认不等于Secure Boot、反物理刷机、eFuse安全或实机掉电资格。[ADH ISP](../main/adh_isp.c)真实生产transport仍受边界限制；不能把模拟编程器当HX118链路可远程刷STC的证明。

未来实际迁移须另包明确：可信备份/加密保管及恢复验证（不在日志输出凭据）、源目标布局/hash/容量/活动槽、Recovery与启动选择、维护窗口/供电、失败停止/恢复负责人、只恢复报告不重放物理动作、迁移后设备/服务器对账。当前没有运行这些操作，不提供可误执行的擦写命令。

## 4. R1 统一工程包路线（Owner 指令，取代旧分阶段拆分）

原 R1 模块化、R2 自主身份、R3 WSS、R4 OTA/Recovery 中与本次目标相关的内容，现合并为一个完整的 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md)。它是唯一实施范围和验收合同，不再分别创建 R1.0.x、R2/R3/R4 子工作包或互相等待的阶段交付。

| R1 内部工作顺序 | 同一工作包内的完整结果 |
|---|---|
| 全双工与服务端 | WSS 唯一生产通道、版本化消息、Server SDK durable delivery/ACK、SYNC、无 polling fallback |
| 网络基础设施 | Network Manager 单一 owner；Ethernet > Wi-Fi > Cellular；三种承载默认启用；自动切换/恢复；会话 fencing；AP 配网连续性 |
| OTA | 默认启用的 ESP32 签名 A/B OTA、健康确认/回滚、WSS 控制与 HTTPS 镜像流 |
| 远程调试 | WSS 认证诊断、结构化日志、只读快照和白名单安全命令 |
| 默认配置与证据 | 旧默认值迁移、不可覆盖的测试/构建/失败证据、完整新 SHA/Tree 与制品绑定 |
| 最终交付 | 一份固件候选、一套服务端兼容实现、一份统一验收报告；现场硬件资格仍待执行 |

上述顺序只用于依赖安排，不形成独立批准或阶段 PASS。全面 C 模块重组不再是目标；只做实现该范围必需的最小边界调整。旧的身份、WSS、OTA 工作内容只在 R1 需要时吸收，不扩大为无关身份系统或未经验证的 STC ISP 实际写入。

### 4.1 R1 前置与完成边界

- R1 已获 Owner 明确授权，可以在 R0 硬件资格未完成时开始软件实现。
- R0 BLOCKED_HARDWARE 和 OWNER_ACCEPTANCE=PENDING 保持原样；R1 授权不追认 R0 PASS。
- R1 实现完成不要求先完成 HW-01 至 HW-17；这些项目统一延期至现场，以 R1 精确镜像重新执行。
- R1 完成状态只能是 IMPLEMENTATION_COMPLETE / FIELD_QUALIFICATION_PENDING 或 FIELD_CANDIDATE，不能标记 FIELD_QUALIFIED、HARDWARE_PASS 或生产发布通过。
- PR #23 继续保持 OPEN / Draft，作为业务兼容基线；不得改写其 Head/Base/历史。

R0_IMPLEMENTATION_GAPS.md 中原 R1–R5 分阶段表保留为历史差距分析；其执行顺序和前置条件由本节及 R1_WORKPACKAGE.md 取代。

## 5. 下一Agent可直接接收的工作单

### 5.1 接收前检查（只读）

1. 从远端指定分支和PR23读回本包版本、精确HEAD/Tree、PR状态；确认PR23 source仍为原d8702c84…且OPEN/Draft。核对本地status/diff，无他人未提交修改或未授权源漂移。
2. 读[当前入口](R0_WORKPACKAGE.md)、[九维架构](ARCHITECTURE.md)、[通信](R0_COMMUNICATION_BASELINE.md)、[配置矩阵](R0_CONFIGURATION_MATRIX.md)、[差距](R0_IMPLEMENTATION_GAPS.md)与[验证总账](R0_VERIFICATION.md)。先分清 [62c86ac 历史索引](R0_EVIDENCE.json)及 [28c0726 最新 G0.1 索引](G0_1_HOST_REGRESSION_EVIDENCE.json)；不要把历史 fd 或 `62c86ac` 快照当当前资格。
3. 按来源识别两个 Owner 保管的原包：历史 R0 原包和 G0.1 原包互不覆盖。两套索引列出对象、方法、预期、实际、exit 和哈希；原始内容必须由获准管道取得并核验，`remote_uri: null` 不能作为可下载链接。拿不到就记录 `UNAVAILABLE`，不得假装取得或已复核。
4. 确认下一任务授权路径、允许操作/禁止动作、Owner/执行者/审查者与接收回执。没有Owner新任务，不把本路线当生产修改许可。

### 5.2 Historical Pre-G0.1 Work Queue — CLOSED

这五项是历史修复队列，不再是待办；仍可追溯到[历史失败与 G0.1 关闭映射](R0_VERIFICATION.md#31-五项失败首错与复现入口)。

| 对象 | 历史已知失败 | 当时的修复边界 |
|---|---|---|
| HOST-02 | 新stack API未被Host声明覆盖 | 固件/测试负责人先核真实API及stub，提出不改变业务断言的最小修复 |
| HOST-05 | 提取worker后time声明缺失 | 测试负责人修正fixture依赖闭包，不能删除新逻辑或断言 |
| HOST-15 | 未变异基线编译失败、内部stderr未暴露 | 测试负责人先取得真实诊断；不能视为mutation成功；输出诊断改动须真实保留 |
| HOST-23 | enum/int sign-compare | 固件/接口负责人核类型所有权；涉及生产源码必须另有许可，禁止全局关闭-Werror |
| HOST-25 | 新HTTPS释放接口未纳入测试链接闭包 | 网络/测试负责人核真实caller与依赖，不注入无条件成功掩盖行为 |

**G0.1 完成记录（2026-12-07）：** 五项均经独立复现与专项复验；在精确 `28c0726` 上全量 Host 25/25、Mutation 5/5、负控和黄浦现场构建均 PASS。见[修复报告](G0_1_HOST_REGRESSION_REPAIR.md)及[机器证据](G0_1_HOST_REGRESSION_EVIDENCE.json)。后续获准变更仍须对其**新**源码/Tree 保存失败依据、修复、正负例、完整 25 项 runner 和现场构建，不能覆盖 `62c86ac` 原记录或借用 G0.1 PASS；涉及协议、物理动作或持久化语义须先提交设计决策，不以测试修复名义提前进入 R3。

### G0.2–G0.4 当前交接

以下是同一 [ADH-R0-CLOSEOUT-20261207](R0_CLOSEOUT.md) 的独立门禁，不另开工作包。**G0.1 已关闭，G0.3 对两个获准公开原包通过；G0.2 / G0.4 未完成，R0 BLOCKED，R1 NOT_AUTHORIZED**。

#### G0.2 — Hardware Qualification

- **对象与范围：** 指定黄浦目标硬件、精确固件与当前可用能力；按 [HW-01 至 HW-17](R0_VERIFICATION.md#5-真实硬件验收矩阵)覆盖 HX118/E100 身份、10×4 坐标、实际开柜与 Modbus ACK 分别观测、UNKNOWN/掉电恢复、W5500 和 ML307R 蜂窝承载、有线到蜂窝故障切换与恢复、适用 OTA/故障恢复、长稳与持续业务。
- **交付：** 逐项绑定设备身份、板卡/接线、镜像 SHA、实测活动槽、网络环境、步骤、预期、实际、日志/摘要和责任人；未执行标 `NOT_RUN`，区分硬件实测与软件构建。不可把历史单项记录转为新固件资格。
- **权限/停止：** 硬件 `NOT_RUN`。Owner 另行明确板卡、隔离环境、窗口、动作风险及恢复方案前，不接柜机或真实服务器，不动 COM、Flash、NVS 或 eFuse；未确认布局/镜像/活动槽即停止相关动作。仍保留 factory 容量警告；R4 小型 Recovery 缺件是发布缺口，G0.2 不授权提前实现 R4。

#### G0.3 — Evidence Custody & Independent Retrieval

- **当前证据：** 历史 R0 与 G0.1 保持分别归档。[Closeout](R0_CLOSEOUT.md#3-证据保管架构与资产)提供已获准并通过匿名取回复验的原件和清单。原 [G0.1 `availability`](G0_1_HOST_REGRESSION_EVIDENCE.json#L1211) 保留当时的 Owner 本地状态，不覆盖旧证据。
- **交付：** 经 Owner 批准存放位置、访问权限、长期保管责任与脱敏边界；将原始日志、构建制品与各自 JSON 路径/大小/哈希关联。记录下一 Agent 获准取得方式、对包及成员的完整性验证、独立下载/访问验收，以及保留与撤销安排。
- **权限/停止：** 不预设 GitHub Release 或公共远端。不得擅自上传完整 ZIP、生产凭据、NVS、密钥或敏感设备信息；如原件不适合远端共享，应记录受控保管、可执行访问程序及对 R0 验收的影响，交 Owner 裁决；不可假称可独立取得。

#### G0.4 — Owner Acceptance

- **前置：** G0.1 PASS；G0.2 已形成真实硬件资格结论；G0.3 已形成证据保管与可取得性结论。
- **交付：** 供 Owner 检查现场业务兼容性、软件回归、硬件资格、证据完整性与取得方式、工程文档、剩余风险、迁移/恢复界限及 R1 进入条件。Owner 正式接受或退回，记录对象/精确版本、依据、限制与理由；若证据不足，保持 PENDING 或退回，不由 Agent 签收。
- **后续：** R1 已由 Owner 另行明确授权，按 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md) 推进；G0.4 R0 正式验收仍独立待定，不因 R1 实施而自动通过。

## 6. 返回回执及责任接收

回执至少填：package_id、executor/reviewer角色、授权来源与scope、输入commit/tree、结果commit/tree、changed_paths、实际测试/构建对象/命令/exit/环境/UTC、原始证据URI/hash和可用性、9项交付判定、未覆盖/阻塞/风险、下一负责人、Owner验收状态、PR链接、远端回读结果、禁止操作是否发生。无实际执行就NOT_RUN，未知就UNKNOWN，不自行签Owner接受。

工程文本不构成机器权限转移。接收者在PR/批准的工作项明确接受范围后才记录责任接收；旧执行者停止该范围写入并协调并发，保留全部历史证据。[G0.1 原 PR23 回执](https://github.com/HoshiriAki/adh-esp32/pull/23#issuecomment-7474088814)仍是既有执行交付记录；本次同步只向目标分支追加 docs-only 提交，不新增 PR 写入，不改变 PR23 Head/Base 或状态，不合并、不部署、不发布、不触发 Actions。
