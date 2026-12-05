# R0 兼容、恢复与工程交接

> WorkPackage：ADH-R0-20261206。实现/实测冻结于`62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921`，Tree `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f`。入口[工程交付](R0_WORKPACKAGE.md)，实际结果/原包hash以[证据索引](R0_EVIDENCE.json)为准。本文是计划和受限交接，不是执行迁移、修改生产链路或实机操作许可。

## 1. 当前就绪性、责任与执行权限

| 项目 | 真实状态/下一责任 |
|---|---|
| Producer | 本地工程Agent：完成源码映射、文档、既有真实验证摘要和docs-only交付 |
| 文档复核 | 架构/契约并行核源码，集成者检查diff、链接、引用、脱敏、证据hash和远端回读；不冒称独立安全审计 |
| Receiver | 下一工程Agent：先接受精确范围及取得证据，再开始新授权任务；无接收回执不声称已转交责任 |
| Owner | HoshiriAki项目Owner：接受/拒绝本包范围、批准后续修复及硬件/迁移/发布权限；当前验收PENDING |
| 当前授权 | 仅Owner本次任务中的读取、本地授权验证、文档、指定分支docs-only提交及PR23回执；不是R1–R5生产改造授权 |
| 写权协调 | 本轮所有写入限文档；下一执行者重读远端和工作区、协调不并发覆盖。仓库未实现Agent租约/机器fencing，不能假装交接文本已强制撤销其他写者 |
| in-flight effects | 本次工程任务无设备/真实ERP副作用。未查询现场设备，不推断现场operation队列、NVS、运行槽或机械状态为空/确定 |
| 当前阻塞 | R0：Host五项FAIL、适用硬件NOT_RUN、原始证据仅Owner本地、Owner验收未完成。R4/发布另有小型factory Recovery/安全迁移bundle缺失；R0仅记录交接此gap，不提前实现它 |

可以立即继续的是读取、独立审查、验证摘要和提出有界修复方案。不得把本文件当作默认同意修改生产代码、放宽警告、伪造PASS、开柜、擦写或发布的授权。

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

## 4. R1–R5完整工程包路线

每阶段固定交付链：**设计 → 实现 → 测试 → 构建 → 证据 → 资格 → 交付报告**，每环单独可判定，不继承旧SHA PASS。

| 阶段/前提 | 设计与实现交付 | 测试/构建/证据 | 资格与结束报告 |
|---|---|---|---|
| R0当前 | 现场、架构、接口、实现/配置映射、gap、兼容/恢复、权限/责任文档；不改业务链路 | 已有62精确25项20/5、IDF556 build PASS、archive/hash与完整性；补缺口不得篡改旧证据 | 本包BLOCKED；Owner接受文档不等于现场资格PASS |
| R1，仅R0闭合后另授权 | C模块/接口/状态owner/依赖/锁顺序/任务启动退出设计，最小行为保持重组 | 真实模块单测/消费者编译/并发故障/负例、完整Host及现场profile，新SHA/Tree/源码与制品hash | 行为无回归、资源/生命周期明确；报告哪些职责已迁移/旧入口何时退役 |
| R2，R1交付后 | 设备实例生成/enrollment/key所有权与生命周期、旧NVS迁移、配置入口和服务端接口 | 首次/重试/轮换/撤销/未注册/断电负例，兼容旧配置，构建与独立密钥证据（不提交私钥） | Owner批准身份/信任策略，服务器/设备配对实测；不借现有Bearer冒称自主身份完成 |
| R3，R2交付后 | WSS协议/单owner、上下行完整生命周期、timeout/cancel/幂等/UNKNOWN/背压与旧路径退役 | 固件+server SDK+模拟服务+真实TLS/网络切换，重复/乱序/ACK丢失/断网/重启，新制品与协议版本 | 无生产poll fallback；真实承载和物理不重放验收；未完成不得删除已支持消费者 |
| R4，R3交付后 | 完整OTA签名策略/发布包、A-B启动/Recovery、配置与ledger兼容、回滚/恢复设计 | 签名负例/容量/错误目标/非活动槽/断电、精确Recovery和迁移制品、构建来源与hash | 实机升级/故障/Recovery通过；单独发布授权，不能用镜像hash代替签名与资格 |
| R5，R4交付后 | 完整接线/工装/安全隔离/运维与支持计划、故障分类和监控指标 | 全矩阵、40格持续业务、W5500+ML307切换、资源/长稳、掉电恢复，真实输入与日志hash | 指定柜机/镜像/网络环境FIELD_QUALIFIED；Owner接受后才讨论部署/Release |

R0自身必要硬件验收不能因计划还有R5而被自动豁免；R5是后续完整集成与长稳，不是用未来承诺给当前R0填PASS。当前最多为后续设计提供基线，不自动许可生产改造。

## 5. 下一Agent可直接接收的工作单

### 5.1 接收前检查（只读）

1. 从远端指定分支和PR23读回本包版本、精确HEAD/Tree、PR状态；确认PR23 source仍为原d8702c84…且OPEN/Draft。核对本地status/diff，无他人未提交修改或未授权源漂移。
2. 读[当前入口](R0_WORKPACKAGE.md)、[九维架构](ARCHITECTURE.md)、[通信](R0_COMMUNICATION_BASELINE.md)、[配置矩阵](R0_CONFIGURATION_MATRIX.md)、[差距](R0_IMPLEMENTATION_GAPS.md)、[验证](R0_VERIFICATION.md)及[证据JSON](R0_EVIDENCE.json)。不得将历史fd状态报告当现场现状。
3. 对需要复核的原始证据，取得Owner保管的R0-evidence.zip并校验索引中的完整hash；当前remote_uri为null，若拿不到则记录UNAVAILABLE，不能假装已审阅。索引给出了25个对象/方法/期望/实际/exit/hash，不要求从聊天反推。
4. 确认下一任务授权路径、允许操作/禁止动作、Owner/执行者/审查者与接收回执。没有Owner新任务，不把本路线当生产修改许可。

### 5.2 有界待处理集合（当前只提出，不执行）

| 对象 | 已知失败/缺件 | 建议责任/下一授权 |
|---|---|---|
| HOST-02 | 新stack API未被Host声明覆盖 | 固件/测试负责人先核真实API及stub，提出不改变业务断言的最小修复 |
| HOST-05 | 提取worker后time声明缺失 | 测试负责人修正fixture依赖闭包，不能删除新逻辑或断言 |
| HOST-15 | 未变异基线编译失败、内部stderr未暴露 | 测试负责人先取得真实诊断；不能视为mutation成功；输出诊断改动须真实保留 |
| HOST-23 | enum/int sign-compare | 固件/接口负责人核类型所有权；涉及生产源码必须另有许可，禁止全局关闭-Werror |
| HOST-25 | 新HTTPS释放接口未纳入测试链接闭包 | 网络/测试负责人核真实caller与依赖，不注入无条件成功掩盖行为 |
| 原始证据可取得性 | 当前仅Owner本地 | 工程证据保管者选择获准、脱敏、可长期检索的独立证据存储；不塞进源码包、不借Release绕过禁令 |
| 硬件/Recovery | 资格及关键制品缺失 | Owner另发目标板/隔离/窗口/凭据保管与不可逆操作范围；当前Agent不自行连接 |

修复授权后必须对**新**Source/Tree先留失败依据、真实修复、正负例/行为覆盖、完整25 runner与现场profile构建，保存新证据（不能覆盖62原记录）；只有Owner接受且R0各门禁满足才进入R1。若唯一安全方案要更改协议/物理动作/持久化语义，应先停止提交设计决定，而非以“修测试”带入R3。

## 6. 返回回执及责任接收

回执至少填：package_id、executor/reviewer角色、授权来源与scope、输入commit/tree、结果commit/tree、changed_paths、实际测试/构建对象/命令/exit/环境/UTC、原始证据URI/hash和可用性、9项交付判定、未覆盖/阻塞/风险、下一负责人、Owner验收状态、PR链接、远端回读结果、禁止操作是否发生。无实际执行就NOT_RUN，未知就UNKNOWN，不自行签Owner接受。

工程文本不构成机器权限转移。接收者在PR/批准的工作项明确接受范围后才记录责任接收；旧执行者停止该范围写入并协调并发，保留全部历史证据。本包最终远端提交和PR23回执形成这一次docs-only交付，不改变PR23源历史，不合并、不部署、不发布、不触发Actions。
