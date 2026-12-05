# ESP32 整合开发分支

## 后续工作的入口

**后续固件、SDK、配置页面和相关测试开发统一从 `esp32-integrated-development` 开展。**

- [新开发分支](https://github.com/HoshiriAki/adh-esp32/tree/esp32-integrated-development)
- **[R0 完整工程 WorkPackage / 下一 Agent 接手入口](firmware/esp32/esp32_002_local/docs/R0_WORKPACKAGE.md)**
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

- 精确 PR #23 head 和现场镜像归档已导入。
- 全双工唯一通信架构约束已保留。
- 精确 `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` 已于2026-12-06实际执行25项Host：20 PASS / 5 FAIL；IDF v5.5.6黄浦现场profile构建、镜像校验、前后完整性PASS；硬件NOT_RUN。
- [完整工程包](firmware/esp32/esp32_002_local/docs/R0_WORKPACKAGE.md)已建立架构、契约、实现/配置映射、证据索引及迁移交接。文档提交不冒充该新SHA重跑的资格；原始日志/新构建产物目前Owner本地，公开索引如实记录可用性缺口。
- 当前状态：`DOCUMENTED / HOST_REGRESSION_FAIL / FIELD_BUILD_PASS / HARDWARE_NOT_RUN`，Owner验收PENDING，完整R0仍为BLOCKED。

R0 目标是建立可重复的现场业务回归基线。R0 完成前不开始改变业务执行语义；R1 模块化、R2 自主身份与首次注册、R3 WSS 全双工、R4 OTA/Recovery、R5 整机资格依次推进。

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
