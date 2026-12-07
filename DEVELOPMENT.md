# ESP32 整合开发分支

## 后续工作的入口

**后续固件、SDK、配置页面和相关测试开发统一从 `esp32-integrated-development` 开展。**

- [新开发分支](https://github.com/HoshiriAki/adh-esp32/tree/esp32-integrated-development)
- **[R0 完整工程 WorkPackage / 下一 Agent 接手入口](firmware/esp32/esp32_002_local/docs/R0_WORKPACKAGE.md)**
- **[R1 统一工程 WorkPackage：全双工通信、网络、OTA 与远程调试](firmware/esp32/esp32_002_local/docs/R1_WORKPACKAGE.md)**
- **[R1 实施和资格报告](firmware/esp32/esp32_002_local/docs/R1_IMPLEMENTATION_REPORT.md)**：当前正式 YN038 无签名 OTA 的[软件资格与制品证据](firmware/esp32/esp32_002_local/docs/R1_UNSIGNED_OTA_EVIDENCE.json)；现场候选仅通过软件资格，硬件未执行。旧签名版记录单列保留。
- **[ADH-R0-CLOSEOUT-20261207：唯一交付报告、公开原件与硬件门禁](firmware/esp32/esp32_002_local/docs/R0_CLOSEOUT.md)**
- [R0：PR #23 现场固件业务基线与回归资格](firmware/esp32/esp32_002_local/docs/FIELD_BASELINE_R0.md)
- [R0 本地执行任务：Host 回归与现场 profile 构建](firmware/esp32/esp32_002_local/docs/R0_LOCAL_EXECUTION_TASK.md)
- [ADH Full-Duplex-Only 通信架构约束](firmware/esp32/esp32_002_local/docs/ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md)
- [历史固件状态、设计与默认配置快照（基于 fd9459d）](firmware/esp32/esp32_002_local/docs/FIRMWARE_STATUS.md)
- [固件架构](firmware/esp32/esp32_002_local/docs/ARCHITECTURE.md)
- [配置与迁移边界](firmware/esp32/esp32_002_local/docs/CONFIGURATION.md)
- [构建矩阵入口](firmware/esp32/esp32_002_local/tools/build_matrix.py)
- [完整主机回归入口](firmware/esp32/esp32_002_local/tests/run_all.py)
- [Server SDK](sdk/server/README.md)

## 基线谱系

本开发分支先从 PR #22 的完整固件基线建立，再将 PR #23 的现场固件提交作为第二父提交导入。PR #23 本身继续保持 OPEN / Draft；本操作没有合并到默认分支。

| 项目 | 值 |
|---|---|
| 原始代码基线 | `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a` |
| 原始基线 Tree | `d0da89f7a90e21a72d10f48fc200f99a80ba9f868ec39322f71f2d7503d6bd27` |
| 原 PR22 | [PR #22](https://github.com/HoshiriAki/adh-esp32/pull/22)，保持原状态 |
| 现场基线来源 | [PR #23](https://github.com/HoshiriAki/adh-esp32/pull/23)，OPEN / Draft |
| PR23 精确 Head | `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` |
| 现场镜像 SHA-256 | `f3a1c62c766ab764c4d65dec2bf64dadd600b8bf5a3e11e9f033a35d407ba4bc` |
| 现场镜像大小 | 1,350,592 bytes |
| 基线导入提交 | `2dca6c0791a5a70370290e2ee18a23a1ddf2ffbb5b822eb19b92f09ab6af5ffd` |
| 入口/报告恢复提交 | `2c8f1ebbfcc3555450a9e5b8e2bfce4ee3168ae1c7387a7daaa1f4efb03146f4` |
| R0 资格文档 | `firmware/esp32/esp32_002_local/docs/FIELD_BASELINE_R0.md` |

`FIRMWARE_STATUS.md` 是原始 `fd9459d` 的历史快照，不是 PR #23 的逐文件现状报告。PR #23 的现场差异、镜像身份、测试范围和当前 R0 资格，以 `FIELD_BASELINE_R0.md` 及其引用的精确源码/制品为准。

## 当前阶段

**R0 — Field Baseline Import / Regression Qualification**

- **G0.1 软件资格已通过，R0 整体仍 BLOCKED。** 2026-12-07 在精确源码 `28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc` 重新执行全部 25 项 Host，25 PASS / 0 FAIL；Mutation 5/5、负控通过，ESP-IDF v5.5.6 黄浦现场 profile 构建通过。见 [G0.1 正式修复报告](firmware/esp32/esp32_002_local/docs/G0_1_HOST_REGRESSION_REPAIR.md)与[机器证据 JSON](firmware/esp32/esp32_002_local/docs/G0_1_HOST_REGRESSION_EVIDENCE.json)。
- **历史实测保留：** 2026-12-06 在精确 `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` 的原始执行为 20 PASS / 5 FAIL（25 项），当日黄浦构建、镜像校验及工作区完整性检查通过；新资格没有覆盖这份[历史证据](firmware/esp32/esp32_002_local/docs/R0_VERIFICATION.md#historical-execution--2026-12-06)。
- [R0 工程包](firmware/esp32/esp32_002_local/docs/R0_WORKPACKAGE.md)是现态权威入口；架构、契约、配置及实现差距材料中的 `62c86ac` 结果是该次执行的快照。G0.1 的交付 HEAD `db74c59af705a265446be5ee6ac378bdfdb6e3be416796e2c84e163f4a7f6e44` 与本次 docs-only 同步均不是运行时复验源码；这些文档或保管提交并非新的 Host、Mutation、构建执行。原始日志/制品的已批准公共取回入口及其限制见 [Closeout 报告](firmware/esp32/esp32_002_local/docs/R0_CLOSEOUT.md)。

```ini
G0_1_HOST_REGRESSION=PASS
HOST_REGRESSION=PASS
HOST_TESTS=25/25
HOST_TESTS_EXPECTED=25
HOST_TESTS_ACTUAL=25
HOST_TESTS_PASS=25
HOST_TESTS_FAIL=0
MUTATION_DETECTION=5/5
FIELD_PROFILE_BUILD=PASS
G0_2_HARDWARE_QUALIFICATION=PENDING
G0_3_EVIDENCE_CUSTODY=PASS_FOR_APPROVED_PUBLIC_ORIGINALS
INDEPENDENT_RETRIEVAL=PASS_FOR_APPROVED_PUBLIC_ORIGINALS
G0_4_OWNER_ACCEPTANCE=PENDING
HARDWARE_QUALIFICATION=NOT_RUN
OWNER_ACCEPTANCE=PENDING
R0_DELIVERY_STATUS=BLOCKED
R1_STATUS=AUTHORIZED_FOR_IMPLEMENTATION_HARDWARE_QUALIFICATION_DEFERRED_TO_FIELD
```

下一步按 Owner 已批准的 [R1 统一工程 WorkPackage](firmware/esp32/esp32_002_local/docs/R1_WORKPACKAGE.md)推进：在一个整包内完成 WSS 全双工、Ethernet > Wi-Fi > Cellular 网络基础设施、默认启用、无发布者认证的 ESP32 OTA（SHA-256 仅做镜像完整性检查）和远程诊断，并完成设备端/Server SDK 的软件验证与构建。R0 仍因硬件 NOT_RUN 和 Owner Acceptance PENDING 保持 BLOCKED；HW-01 至 HW-17 延期到现场，不标记 PASS，也不再作为 R1 开工前置条件。R1 软件实现完成后仅交付 FIELD_CANDIDATE，现场资格另行记录。旧 R1 模块化、R2 身份、R3 WSS、R4 OTA 的分阶段计划已合并进该统一工作包。PR23 仍是业务兼容基线且保持 OPEN / Draft。

## 后续开发约定

1. 后续修改留在本分支，不继续写原 `w5500-lite-ethernet-20`；原工作区未提交内容不会自动迁入。
2. 普通追加提交，不 force/rebase/重写已有 PR 历史；不擅自修改 PR16，也不将来源 PR 标记为已合并。
3. 代码、默认配置、设备 NVS 与硬件资格分别记录。历史 PASS 绑定其精确提交；不能把旧 PASS 改名复用为新提交资格。
4. 保留单一 Config Store、Network Manager、Session Manager、通信运行时、ERP 业务协调和 ADH 物理控制 owner。
5. PR #23 的现场业务行为是兼容基线；其 polling 仅作为旧行为回归输入，生产目标必须遵守 Full-Duplex-Only 约束，不保留 HTTP polling fallback。
6. 不提交实际 Wi-Fi、Access Key、维护 token、热点密码、私有 initializer、NVS 导出或签名私钥；不因源码能编译就打开硬件确认门禁或猜 GPIO。
7. 未获明确授权，不合并到默认分支、不 Deploy/Release、不触发 Actions、不操作 Flash/COM/eFuse、真实业务服务器或物理执行器。开发分支内部的源码导入不构成生产部署许可。

## 资格规则

- Host test PASS 只证明对应 Host 测试范围。
- ESP-IDF build PASS 只证明指定 profile 的构建与链接。
- 模拟、注入 transport 和 fake SDK 不等于真实网络/模组/柜机验收。
- 目标 FreeRTOS、W5500、ML307R、HX118、40 格物理动作、掉电 OTA/Recovery 必须按各自硬件矩阵独立记录。
- 未执行的项目必须是 `NOT_RUN`；证据不足的项目不得标记 PASS。
