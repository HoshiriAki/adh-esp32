# ESP32 整合开发分支

## 后续工作的入口

**后续固件、SDK、配置页面和相关测试开发统一从 `esp32-integrated-development` 开展。**

- [新开发分支](https://github.com/HoshiriAki/adh-esp32/tree/esp32-integrated-development)
- [固件状态、设计、实装功能与默认配置完整报告](firmware/esp32/esp32_002_local/docs/FIRMWARE_STATUS.md)
- [固件架构](firmware/esp32/esp32_002_local/docs/ARCHITECTURE.md)
- [配置与迁移边界](firmware/esp32/esp32_002_local/docs/CONFIGURATION.md)
- [构建矩阵入口](firmware/esp32/esp32_002_local/tools/build_matrix.py)
- [完整主机回归入口](firmware/esp32/esp32_002_local/tests/run_all.py)
- [Server SDK](sdk/server/README.md)

## 起始基线

本分支直接从已核实的完整固件提交建立，不是重新拼装部分文件，也没有新建第二套运行时：

| 项目 | 值 |
|---|---|
| 创建日期 | 2026-12-06（Asia/Hong_Kong） |
| 来源分支 | `w5500-lite-ethernet-20` |
| 固件代码提交 | `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a` |
| 固件基线 Tree | `d0da89f7a90e21a72d10f48fc200f99a80ba9f868ec39322f71f2d7503d6bd27` |
| 原 PR | [PR22](https://github.com/HoshiriAki/adh-esp32/pull/22)，创建时 OPEN / Draft，保留不改写 |
| 首次整合提交范围 | 仅本开发入口与详细状态报告；固件/SDK/测试/默认配置/分区不变 |

基线已经包含该提交历史中的配网、配置事务、ADH/HX118/E100、服务器会话、回执、蜂窝、可选 W5500 和 OTA 框架，以及最新 Wi-Fi/Ethernet/Cellular lease/default route/DHCP 时序修复。继承已有实现不等于实现了报告中明确缺失的功能，也不自动合入其他分支的未整合工作。

## 后续开发约定

1. 当前会话使用本分支的独立 worktree；后续修改留在新分支，不继续写原 `w5500-lite-ethernet-20`。原工作区的未提交内容不会自动迁入。
2. 普通追加提交，不 force/rebase/重写已有 PR 历史；不擅自修改 PR16 或将来源 PR 标记为已合并。
3. 代码、默认配置、设备 NVS 与硬件资格分别记录。来源报告是固定基线快照；后续功能变化要更新文档，并为修改后的精确提交重新生成相应资格，不把旧 PASS 改名复用。
4. 保留单一配置/Network Manager/Session/ERP worker/ADH 控制 owner。修改控制前守卫、generation、回执、网络切换或维护互斥时，保留旧回归及失败对照。
5. 保留此前已确认的 ESP32 单板蜂窝工作/参数读取证明；不要将当前任务的 NOT_RUN 扩大成历史全部未验证，也不能用历史成功替代最新固件/W5500/整机验收。
6. 不提交实际 Wi-Fi、Access Key、维护 token、热点密码、私有 initializer、NVS 导出或签名私钥；不因源码能编译就打开硬件确认门禁或猜 GPIO。
7. 未获明确授权，不 Merge/Deploy/Release，不触发 Actions，不操作 Flash/COM/eFuse、真实业务服务器或物理执行器。常规代码合并不包含配置分区擦写许可。

## 当前资格如何理解

[基线最新资格回执](https://github.com/HoshiriAki/adh-esp32/pull/22#issuecomment-7415810354)绑定 `fd9459d`：normal 与 ASan/UBSan 各 25/25、SDK20及 Node→C、六组 IDF 构建等见完整报告。目标 FreeRTOS 并发、W5500 实装和最新整机项目仍须按原范围单独验收。

建立新分支的文档提交只做文档差异、链接和运行代码与基线一致性检查，**不宣称重跑固件构建/主机测试或产生新一轮硬件资格**。本分支也不改变 GitHub 仓库默认分支；如需调整仓库级默认分支，单独确认。
