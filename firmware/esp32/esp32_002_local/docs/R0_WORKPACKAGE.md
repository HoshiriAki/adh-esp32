# ADH-R0-20261206 — 现场基线工程交付 WorkPackage

**当前状态：G0.1 Host 25/25 PASS、Mutation 5/5、现场构建 PASS；硬件 NOT_RUN、Owner 验收 PENDING、R0 整体 BLOCKED；Owner 已另行授权统一 R1 软件实现，硬件资格延期至现场。** 本包是 R0 当前资格、契约、实现、恢复和工程交接的权威入口；软件结果不等于现场资格或发布授权。

## 1. 身份、边界和恢复入口

| 项目 | 冻结值/权威 |
|---|---|
| Repository / 分支 | HoshiriAki/adh-esp32 / esp32-integrated-development |
| 现场来源 | [PR #23](https://github.com/HoshiriAki/adh-esp32/pull/23)，2026-12-05 黄浦；保持 OPEN / Draft，不修改其 Head、Base 或历史 |
| PR23 source SHA | `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` |
| 历史 R0 实测源码 / Tree | `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` / `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f` |
| G0.1 实际复验源码 / Tree | `28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc` / `33d8d2840f7bbad97bed95219db7cf8ce0b4fd7d6b11af395abce2687c590c6a` |
| 归档同步任务输入 HEAD / Tree | `db74c59af705a265446be5ee6ac378bdfdb6e3be416796e2c84e163f4a7f6e44` / `6b84e2f28aceee8c75ac11d290f47ec7494a0bffabc0aaa8cbbd6bfec7052bc8`；是 G0.1 docs-only 交付提交，不是执行对象 |
| 归档同步版本 | 以包含本文件的 Git 提交为准；本次只同步既有结果，Host、Mutation、Build 均 `NOT_RUN` |
| 历史报告 | [FIRMWARE_STATUS](FIRMWARE_STATUS.md)仅是 fd9459d 快照；架构、契约、配置及实现差距材料对 `62c86ac` 的测试描述亦为历史快照，不覆盖最新资格 |
| 事实裁决 | 精确源码/配置 → 对应执行证据 → 归档现场记录；目标设计单独列 gap，不冒称实现 |

新接手 Agent 从[开发入口](../../../../DEVELOPMENT.md)进入本文件，先区分下方两套资格证据及[下一工作包交接](R0_MIGRATION_HANDOFF.md#g02g04-当前交接)，再阅读[架构](ARCHITECTURE.md)、[通信/控制/存储契约](R0_COMMUNICATION_BASELINE.md)、[配置矩阵](R0_CONFIGURATION_MATRIX.md)、[实现差距](R0_IMPLEMENTATION_GAPS.md)与[验证](R0_VERIFICATION.md)。不要将历史失败当作当前阻塞，也不要从旧 PASS 推导另一个源码提交的资格。

## Latest Qualification Update — ADH-G0-1-20261207

| 项目 | 当前结果 |
|---|---|
| 原始 R0 Host（2026-12-06，`62c86ac`） | **历史 20/25**；20 PASS / 5 FAIL，exit 1，[原始机器证据](R0_EVIDENCE.json)原样保留 |
| G0.1 Host（2026-12-07，`28c0726`） | **25/25 PASS**，0 FAIL；五项原失败独立复现后分别复验通过 |
| Mutation | **5/5** 由对应断言检出；未变异基线通过 |
| Negative Controls | **PASS**；编译失败和无关 abort 均未被计为检出 |
| Field Build | **PASS**；ESP-IDF v5.5.6，黄浦现场 profile，exit 0；factory 容量警告保留 |
| Hardware | **NOT_RUN**；G0.2 PENDING |
| Evidence Custody | G0.1 当时仅 Owner 本地；后续 [Closeout](R0_CLOSEOUT.md#3-证据保管架构与资产) 已通过 GitHub 匿名取回两个获准公开原件；不涵盖未来敏感硬件证据 |
| Owner Acceptance | **PENDING**；G0.4 尚未正式验收 |
| R0 Overall | **BLOCKED**；R1 已获 Owner 范围限定的实现授权，HW 资格延期至现场 |

[修复报告](G0_1_HOST_REGRESSION_REPAIR.md)解释根因和变化，[G0.1 机器索引](G0_1_HOST_REGRESSION_EVIDENCE.json)是新执行事实的权威，[验证总账](R0_VERIFICATION.md)分开呈现历史和最新资格。G0.1 追加证据而不覆盖原有执行、日志、镜像身份或硬件记录。

## 2. 需求与现场边界

当前必须保留的业务：经验证的HX118/E100身份和10×4坐标，最后执行guard，Modbus FC10单次物理发出，持久化业务结果与重启恢复；链路/会话失效不得引起自动重复物理动作。网络改造不能降低既有单板蜂窝及柜机业务能力。

| 事实/需求 | 现状和限定 | 证据 |
|---|---|---|
| 设备/控制关系 | 归档YN038 V1.1 / ESP32-S3；USB Host→HX118→ADH814E/E100；不是ESP直连每个机械锁 | [现场归档](../release/huangpu-20261205/README.md)、[硬件资料](../../../../hardware/yn038-esp32s3dev/README.md)、[ADH实现](../main/adh_local.c) |
| Flash/容量 | 归档16MiB，现场配置16MiB；不推断PSRAM具体模组选项或本轮设备实际容量 | [归档sdkconfig](../release/huangpu-20261205/sdkconfig)、[OTA边界](OTA_DESIGN.md) |
| 分区 | 保留factory/gateway_cfg/otadata，引入独立event_log与双2MiB OTA槽；末端0x520000 | [精确分区表](../partitions.ota.csv)、[恢复说明](R0_MIGRATION_HANDOFF.md) |
| W5500 | SPI2/1MHz，SCLK4/MOSI5/MISO6/CS7/INT15/RESET16；静态现场配置非本轮接线验收 | [ethernet.defaults](../release/huangpu-20261205/ethernet.defaults)、[硬件说明](ETHERNET_HARDWARE.md) |
| ML307R | UART2，RX11/TX12，115200/8N1；单AT owner；注册/PDP不等服务器认证 | [现场配置](FIELD_BASELINE_R0.md#32-蜂窝与控制器连接)、[驱动](../main/ml307_at.c)、[承载说明](CELLULAR_TRANSPORT.md) |
| 网络 | 通用Ethernet>Wi-Fi>Cellular；现场Cellular-only overlay为Ethernet>Cellular且关闭STA，维护AP不是业务上行 | [network_manager](../main/network_manager.c)、[main](../main/main.c)、[配置五轴矩阵](R0_CONFIGURATION_MATRIX.md) |
| 实际通信 | 现场旧HTTP任务轮询/HTTPS复用与持久回执；可选session-v1不能推定现场已启用；WSS尚未实现 | [通信现状](R0_COMMUNICATION_BASELINE.md)、[全双工目标](ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md) |
| 身份 | 现场身份/网络凭据由NVS另配；自主Device Instance ID首次注册/密钥握手尚未完成 | [config_store](../main/config_store.c)、[配置契约](CONFIGURATION.md)、[差距](R0_IMPLEMENTATION_GAPS.md) |
| 固件/工具链 | 原镜像版本fd9459d-dirty；IDF5.5.6；镜像sha f3a1c62c…；实测基线不是把版本字符串当Git洁净证明 | [归档README/SHA](../release/huangpu-20261205/README.md)、[证据](R0_EVIDENCE.json) |
| 现场行为/限制 | 一次有线单格365ms是历史记录，非延迟承诺/40格全覆盖；本轮未连接设备 | [归档记录](../release/huangpu-20261205/README.md)、[硬件矩阵](R0_VERIFICATION.md#5-真实硬件验收矩阵) |

当前流程：启动读取配置/持久状态并执行软件健康确认；在当前profile建立可用承载、完成相应服务器认证；通信worker优先投递落盘回执，再按现行协议取任务；任务经校验、持久执行意图和最后授权guard后才可能发FC10；结果落盘后异步重投报告，服务器确认后收敛。具体先后/失败分支按[模块职责](ARCHITECTURE.md)与[完整契约](R0_COMMUNICATION_BASELINE.md)，不以此概览取代代码。

## 3. 完整交付结构与文档责任

以下是七个逻辑交付域，不额外复制一套目录/协议。一个主题有一个当前入口，已有专项继续复用；旧报告标记历史范围。

| 交付域 | 当前资料 | 覆盖内容 |
|---|---|---|
| Architecture | [ARCHITECTURE](ARCHITECTURE.md)、[现场基线](FIELD_BASELINE_R0.md) | 8模块各9维、启动/生命周期/并发/依赖/数据权属 |
| Contracts | [通信基线](R0_COMMUNICATION_BASELINE.md)、[配置矩阵](R0_CONFIGURATION_MATRIX.md) | 身份/接口/协议/物理控制/回执、默认与现场配置、未来WSS差距 |
| Implementation | [实现差距映射](R0_IMPLEMENTATION_GAPS.md)及各节精确源码链接 | 当前代码事实、目标差异、兼容和技术债 |
| Tests | [R0_VERIFICATION](R0_VERIFICATION.md)、[原执行任务](R0_LOCAL_EXECUTION_TASK.md) | 25命令逐项对象/目的/输入/预期/实际/exit及17项硬件验收 |
| Evidence | [历史机器索引](R0_EVIDENCE.json)、[G0.1 机器索引](G0_1_HOST_REGRESSION_EVIDENCE.json) | 按执行源码区分 commit/Tree、UTC、环境、方法、逐项结果、哈希与缺口；原件独立保管 |
| Delivery | 本文件、PR23工程回执 | 完成判定、来源、权限、未完成项、远端readback |
| Migration | [迁移/恢复/交接](R0_MIGRATION_HANDOFF.md) 与 [R1_WORKPACKAGE.md](R1_WORKPACKAGE.md) | 单一 R1 完整目标、数据兼容、唯一写权威、恢复、软件验收与现场延期边界 |

12项最小资料对应：①现场基线→FIELD_BASELINE；②架构→ARCHITECTURE；③差距→IMPLEMENTATION_GAPS；④网络通信→COMMUNICATION_BASELINE；⑤身份配置→CONFIGURATION_MATRIX及[CONFIGURATION](CONFIGURATION.md)；⑥ADH/E100→通信基线及[控制器说明](../../../adh814e/README.md)；⑦存储/事件/回执→通信基线及[ERP去重](ERP_DEDUPLICATION.md)/[Event journal](EVENT_JOURNAL.md)；⑧OTA/分区→[OTA_DESIGN](OTA_DESIGN.md)及迁移文档；⑨构建→VERIFICATION§4；⑩资格矩阵→VERIFICATION；⑪技术债→IMPLEMENTATION_GAPS；⑫路线→MIGRATION_HANDOFF。

### 分离管理

- 源码：Git精确提交及其正常source archive，不能把本地缓存/构建目录/生产NVS/日志包塞入源码树。
- 现场发布归档：现存[huangpu制品](../release/huangpu-20261205/README.md)保持原样，不把新构建覆盖其原BIN。
- SDK：[server SDK](../../../../sdk/server/README.md)已有源码；本包未新生成/发布SDK，也未新增SDK资格，不声称不存在。其HTTP-v1消费者是R3切换盘点对象。
- 新构建应用/ELF与原始证据包：历史索引保留当时状态；[Closeout](R0_CLOSEOUT.md#3-证据保管架构与资产)记录后来获准发布的原包、固定 Git 地址和独立校验。不是 Release，也不是可直接刷机 bundle。

## 4. 权限、责任与停止条件

历史 R0 交付与 G0.1 实测分别按各自工作包授权执行。本次 `ADH-G0.1-R-20261207` 仅核对证据、同步指定五份文档，并向 `esp32-integrated-development` 追加普通 docs-only 提交；不新增对 PR23 的写入，不新增测试、构建、设备或证据上传权限。文档交叉核对不是独立安全审计，Owner 验收仍 PENDING。

禁止改生产源码、改测试期望制造PASS、改PR23原历史、Merge/Deploy/Release/Actions、烧录/擦除/eFuse/COM/真实柜机/生产服务器业务；不得公开凭据或内部参考。正文对未来工作的描述不签发其执行权限。

遇到源/Tree漂移、并发未授权修改、需要真实凭据/密钥/硬件、必须改变物理执行或配置持久化语义、需要重写历史/强推、要求发布或安全绕过，停止该动作，保存已完成证据并提交最小权限/风险问题；安全独立文档工作可继续。严禁为降低阻塞把FAIL变成预期PASS。

## 5. 工程交付判定

| 必答问题 | 本包回答/范围 | 当前判定 |
|---|---|---|
| 设计是否完整记录 | 当前实现与已接受全双工目标分开记录；未来阶段细节仍是显式gap | DOCUMENTED |
| 实际架构是否摸清 | 8模块/数据权属/生命周期/任务/恢复已按指定源码建立基线 | SOURCE_VERIFIED |
| 源码设计映射 | 每模块与差距均定位源码及冻结SHA | SOURCE_VERIFIED |
| 职责是否清晰 | 现有owner与耦合如实记录，不假装已模块化 | DOCUMENTED_WITH_GAPS |
| 协议接口是否明确 | 当前wire/API/副作用语义可定位；WSS/enrollment未实现，不虚构schema | BASELINED_WITH_GAPS |
| 实现差距是否完整 | 本次核查范围内全部已知差距入册；不宣称不存在未知缺陷 | REGISTERED |
| 构建测试是否真实完成 | 历史实测：`62c86ac` 25 项，20 PASS / 5 FAIL，黄浦构建 exit 0；最新资格：`28c0726` 全量 25/25、Mutation 5/5、负控及黄浦构建 PASS，见 [G0.1 报告](G0_1_HOST_REGRESSION_REPAIR.md) | HOST_REGRESSION_PASS / FIELD_BUILD_PASS |
| 制品是否完整可追溯 | 现场归档与本地新应用/ELF摘要完整；独立factory recovery和远端原始证据仍缺 | PARTIAL / BLOCKED_FOR_RELEASE |
| 迁移恢复是否明确 | 已记录边界、禁止项、前提与待交付物，不声称已实机演练 | PLAN_DOCUMENTED / HARDWARE_NOT_RUN |
| 能否进入下一阶段 | 可接手阅读、复核和提出有界修复；可按Owner明确授权进入统一R1软件实现，但不可据此进行生产部署或现场硬件操作 | IMPLEMENTATION_HOLD |

```text
ENGINEERING_DOCUMENTATION=DOCUMENTED_PENDING_OWNER_ACCEPTANCE
ARCHITECTURE_BASELINE=SOURCE_VERIFIED
IMPLEMENTATION_TRACEABILITY=SOURCE_VERIFIED
CONTRACT_BASELINE=SOURCE_VERIFIED_WITH_EXPLICIT_GAPS
G0_1_HOST_REGRESSION=PASS
HOST_REGRESSION=PASS
HOST_TESTS=25/25
MUTATION_DETECTION=5/5
FIELD_PROFILE_BUILD=PASS
ARTIFACT_INTEGRITY=PASS_FOR_ARCHIVE_AND_LOCAL_BUILD_DIGESTS
G0_2_HARDWARE_QUALIFICATION=PENDING
G0_3_EVIDENCE_CUSTODY=PASS_FOR_APPROVED_PUBLIC_ORIGINALS
INDEPENDENT_RETRIEVAL=PASS_FOR_APPROVED_PUBLIC_ORIGINALS
G0_4_OWNER_ACCEPTANCE=PENDING
HARDWARE_QUALIFICATION=NOT_RUN
OWNER_ACCEPTANCE=PENDING
R0_DELIVERY_STATUS=BLOCKED
R1_STATUS=AUTHORIZED_FOR_IMPLEMENTATION_HARDWARE_QUALIFICATION_DEFERRED_TO_FIELD
```

**当前收敛**统一见 [ADH-R0-CLOSEOUT-20261207](R0_CLOSEOUT.md)，以下是独立门禁，不是另开的工作包：

1. **G0.2 硬件资格未运行：** 无已授权台架；按 [HW-01 至 HW-17](R0_VERIFICATION.md#5-真实硬件验收矩阵)取得指定柜机、镜像与环境的实测结论，未授权不接设备。
2. **G0.3 两份获准原包保管/独立取得通过：** 已从固定 GitHub commit 下载并重验。未来敏感实机证据未纳入公开授权，须在采集前确认其受控保管位置。
3. **G0.4 Owner 正式验收未完成：** 基于软件、硬件和证据审查，由 Owner 正式接受或退回。Agent 不代签；R1 已由 Owner 另行明确授权并合并为单一 WorkPackage；G0.4 R0 正式接受仍独立待定，不因 R1 实施而自动通过。

本次归档同步没有增加运行时证据，不是现场完整资格或发布批准。Factory Recovery 容量/缺件是 R4/发布缺口，禁止据此声称已可安全迁移或发布，也**不要求在 R0 提前实现 R4**；风险须如实记录、交接，由 Owner 按 R0 范围裁决，不能形成 R0→R4→R0 的循环前置。
