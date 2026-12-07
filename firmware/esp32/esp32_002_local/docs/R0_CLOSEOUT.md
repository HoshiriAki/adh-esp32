# ADH-R0-CLOSEOUT-20261207 — R0 工程资格与交付记录

**结论：既有软件资格有效，已授权原始证据的保管与独立取得通过；R0 整体仍 BLOCKED。** Owner 已确认本轮没有已确认或授权的隔离台架，HW-01 至 HW-17 均未执行。验收材料已整理，不提交为正式 R0 验收通过；本报告形成时 R1 尚未启动，后续 Owner 授权见 §7。本文是本 WorkPackage 的唯一交付报告；各提交是同一工作包的检查点。

## 1. 精确基线与谱系

| 对象 | Commit | Tree / 说明 |
|---|---|---|
| 输入集成分支 | `f9dd9f85863bb8d7d8e8bd96a971a1852f78c9f25b6cc6519fd8b0c1d955e013` | `593c0e53b744837f51da674be1b603972092a7cf4f2cdfc909215054b539cc65` |
| PR23 现场归档源 | `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` | `c60fb80c490908d748ce1717e38f5157045b1e0d79f6796fb87fd0af260c12b7`；[PR23](https://github.com/HoshiriAki/adh-esp32/pull/23) 保持 OPEN / Draft |
| PR23 Base | `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a` | `w5500-lite-ethernet-20`，不向该分支或 PR23 fork 写入 |
| 历史 R0 实测 | `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` | `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f` |
| G0.1 修复前复现 | `0eedd507849de7875e113fd7a47e5207c789d6b43b036cfa9e26b36bd7f416a8` | `a496a825d2ed964d9771d5ab4acc12f0be296970b4d82699b8cfa9c7e6ede2e5`；不是 G0.1 PASS 的主体 |
| 最新已测源码 | `28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc` | `33d8d2840f7bbad97bed95219db7cf8ce0b4fd7d6b11af395abce2687c590c6a` |
| 已发布 G0.1 证据提交 | `db74c59af705a265446be5ee6ac378bdfdb6e3be416796e2c84e163f4a7f6e44` | 非实测源码；[已核验回执](https://github.com/HoshiriAki/adh-esp32/pull/23#issuecomment-7474088814) |
| 本包原件写入检查点 | `ccd0ad0f6fb4802e86678057699ec9c973757c6cc5bdb4a3e99cbef711f7cc4c` | `164be16b0558e825153a6b8ad7c32e8282e38d6771b461506acb41df3e6a81e4`；保管工具、证据对象和实验计划，不是固件执行 |

最终文档/证据提交是承载本文的普通追加提交，精确身份可由 Git 查询。生产源、固件回归测试、现场配置、分区与原发布归档未改；**没有给文档或保管提交附会软件 PASS**。在现场看到的运行版本/槽位仍未知。

## 2. 软件资格、构建与故障记录

| 主体 | Host | Mutation / 负控 | 黄浦 Field Profile |
|---|---|---|---|
| `62c86ac`，2026-12-06（历史） | 25 项，20 PASS / 5 FAIL，exit 1 | 历史失败不覆盖 | ESP-IDF v5.5.6，exit 0 |
| `28c0726`，2026-12-07（当前有效软件证据） | 重新执行 25/25，exit 0；五项专项均 exit 0 | 5/5 对应断言；故意编译失败、无关 `SIGABRT` 被拒绝 | ESP-IDF v5.5.6，黄浦归档 sdkconfig，base→ERP→OTA→Ethernet defaults，exit 0 |
| 本 Closeout 执行 | 固件 Host **NOT_RUN** | 固件 Mutation **NOT_RUN**；证据工具单元测试 11 项 PASS，非固件回归 | **NOT_RUN**；未修改生产源码，无新应用制品 |

两套机器记录 [历史 R0](R0_EVIDENCE.json)和 [G0.1](G0_1_HOST_REGRESSION_EVIDENCE.json)逐字节保留。具体失败、修复和复验见[原 G0.1 工程报告](G0_1_HOST_REGRESSION_REPAIR.md)：FreeRTOS 栈水位 stub、ERP worker 提取器 `<time.h>`、Mutation 基线编译诊断、native HTTPS 枚举类型、线性化 fixture 的释放边界五处。硬件没有实际执行，因此没有可报告的硬件故障、根因或修复。后续发现问题要在同一 WorkPackage 保留原始失败并复现；设计、物理语义、身份、协议或持久化策略不得以普通修复名义自行更改。任何新生产源码 SHA 都重新绑定 25 项 Host、5 项 Mutation 与负控、现场 profile 和受影响硬件。

G0.1 应用 **1,350,592 B**，SHA-256 `cd7544f38e25f7dce1282e0ec9959316cd0a48f429288a6cccfa7e241de69eaa`。这不是 [PR23 历史镜像](../release/huangpu-20261205/README.md)（SHA-256 `f3a1c62c766ab764c4d65dec2bf64dadd600b8bf5a3e11e9f033a35d407ba4bc`）。BIN、ELF、bootloader、partition-table 的完整元数据见 [G0.1 构建索引](G0_1_HOST_REGRESSION_EVIDENCE.json#L827)。

**Factory 风险：** 应用超过 1 MiB Factory 槽 **302,016 B**。严禁按默认 factory 刷写；能装入 2 MiB OTA slot 不代表设备可安全刷写或恢复。未确认已安装布局、活动/非活动槽、签名、尺寸与真实 Recovery 之前不运行故障 OTA，不自动擦除 Flash/NVS/eFuse。小型 factory Recovery/迁移包缺件保留为 R4/发布缺口，不在 R0 提前实现。

## 3. 证据保管架构与资产

Owner 在本包中选择已存在的 **Public GitHub 仓库**；批准范围仅限两份已经筛查的 Host/Build 原包及本包审计对象。**没有发布生产凭据、密钥、NVS 或真实设备记录。** 两个压缩包没有合并、改写或换行转换。批准时知道原始日志可能保留非秘密路径与工具链信息；扫描对私钥、常见 Token、带凭据 URL、典型设备标识和可疑配置赋值无命中，不声称启发式扫描能证明所有字节无秘密。任何未来敏感设备证据须保存在受控位置，不自动享有公开授权。

| 独立原件 | 大小 / 成员 | SHA-256 | 执行绑定 |
|---|---:|---|---|
| [R0-evidence.zip 原始字节](../../../../evidence/adh-r0-closeout-20261207/objects/sha256/a5/a5d9bfca3fffcccf8204e700c630283ab9d2369cee1fe3bf3f61560e5054f934) | 5,537,342 B / 60 | `a5d9bfca3fffcccf8204e700c630283ab9d2369cee1fe3bf3f61560e5054f934` | `62c86ac`，历史日志、制品、环境和完整性记录 |
| [G0_1_raw_evidence.zip 原始字节](../../../../evidence/adh-r0-closeout-20261207/objects/sha256/40/4069039ef78f9c06d5ab35ad33310b9ded009cf599a7e6338f08a42dc6cb011f) | 5,480,201 B / 82 | `4069039ef78f9c06d5ab35ad33310b9ded009cf599a7e6338f08a42dc6cb011f` | `28c0726` 复验及 `0eedd50` RED；内含 Host、Mutation、构建和相关日志/制品 |

- 存储根是仓库独立的 `evidence/adh-r0-closeout-20261207/`，不进入固件构建路径。`objects/sha256/<前两位>/<SHA-256>` 保管原始字节，`manifests/sha256/<SHA-256>.json` 保管清单。Git 路径固定到对象写入时的 commit，不依赖 Owner 电脑在线或当前分支指向；公开分发不需要 Release、CI 或新账户。GitHub Public **不提供私有读取 ACL**，仅写入受仓库权限控制；这一方案不适用于受限证据。单对象超过 GitHub 普通 Git 文件限制时应另选获准存储，不自动启用 LFS 或付费服务。
- 工具 [r0_evidence.py](../tools/r0_evidence.py) 将两份已固定 SHA 的公共机器索引、两包的大小/哈希、recorders 的 commit/Tree/时间/退出码/日志关联纳入验证。每成员的证据 ID、source/test、工作包、环境、执行者、大小与 SHA 可追溯；**成员的独立 UTC 未记录时保持 null**，可关联 recorder 时间但不冒充原始采集时刻。18 组相同内容保留各自证据 ID，未经授权不当成同一次执行。
- `generate` 原样入库；`verify` 重算对象及关联；`retrieve` 使用独立可信的清单摘要，HTTPS 默认验证证书、不接受重定向、损坏或缺失对象，全部核验后才写清单。`append-custody`、`append-hardware` 用新摘要记录追加，保留父清单；报告不覆盖。工具输出 `qualification_decision=NONE_BY_TOOL`，不会把清单声明变成资格。硬件附件/敏感身份仅保存在获准的独立位置。
- 历史索引和初始清单中的 `OWNER_LOCAL_CUSTODY`、`remote_uri: null` 是**当时状态**，不重写；本包的公开许可与 Git 固定位置是追加证据。保管责任归项目 Owner/指定维护者；不得覆盖或重写原件，需按项目保留政策复核链接、哈希和备份。没有承诺 GitHub 永久保留或禁止管理员删除。

## 4. 独立取得与证据审查

- 同机 Windows 保管 → 干净 WSL 接收目录的 TLS 演练真实转移两包，录入 **142 个成员、18 组内容重复**。无凭据、错误 CA、缺失、同长度篡改、重定向、来源错配六个负控均拒绝；随后离线本地校验通过。这是演练，不单独证明远端持久性。
- 在新建的 WSL ext4 目录，禁用凭据、代理及用户配置，从固定 GitHub SHA 获取验证程序和两个冻结索引，再经公开 HTTPS 读取 Manifest 和对象；目录及下载不依赖 Owner 工作区或本地 ZIP。执行后再离线验证。**这是从外部存储、干净环境独立取得；第二台物理机器未使用。** 初次公开历史镜像探测的跨 Shell 参数导致输出错位，未计入 PASS；隔离产物后用 POSIX 脚本复核公开镜像的 1,350,592 B/hash，成功。
- 发布前白名单核对、`git diff --check`、CAS 文件 basename SHA 校验、GitHub 完整 Tree 及内容回读独立记录。审计材料包含实际执行、可访问范围、原始对象引用和限制，不包含实机结论。当前公共软件/保管证据审计与全 R0 最终审计分开：没有硬件证据时不得签后者。

### 复验入口

- 已在 GitHub 匿名取得并核验的第一代发布清单：[a70f96c3…](../../../../evidence/adh-r0-closeout-20261207/manifests/sha256/a70f96c30ab9da50143ca84c57b96b28dbc7ce4c9662c1d27d0291290f1470a2.json)。
- [最新追加清单 `66435f25…`](../../../../evidence/adh-r0-closeout-20261207/manifests/sha256/66435f25d15c39196dfbfa6d586fdf32fb53a34cf9c68db3d823c4b07b841056.json)收录 `CUSTODY-PUBLIC-READBACK`：2026-12-07 07:34:43–07:34:50 UTC 从固定外部 GitHub 提交，HTTPS 匿名下载 **9 个对象**（两个原包及七个审计对象），同步核验 **两包、142 个成员、18 组相同内容、一个审计记录**，随后离线复核 PASS。返读证明、两次审计报告及其大小/摘要均从该清单解析。

任意干净机器取得固定提交的工具及两份 Evidence JSON，核对来自此报告的 pin 后在仓库外执行；`--store`/`--report` 必须指向新目录或新文件，不读取 Owner 原包：

```sh
C=ccd0ad0f6fb4802e86678057699ec9c973757c6cc5bdb4a3e99cbef711f7cc4c
M=a70f96c30ab9da50143ca84c57b96b28dbc7ce4c9662c1d27d0291290f1470a2
U="https://raw.githubusercontent.com/HoshiriAki/adh-esp32/$C/evidence/adh-r0-closeout-20261207"
unset ADH_EVIDENCE_READ_TOKEN
python3 -I -B r0_evidence.py retrieve --indexes ./indexes --store ./received --report ./retrieve.json --manifest-sha256 "$M" --remote "$U"
python3 -I -B r0_evidence.py verify --indexes ./indexes --store ./received --report ./recheck.json --manifest-sha256 "$M"
```

最新清单可在**包含它的交付提交**上以同样方式替换 `C`/`M`；固定第一代重验 pin 不因此改变。读校验器入口前核对其来源，不执行从 ZIP 中获得的脚本/二进制。受控环境如需继承令牌，只在批准 URL 与 TLS 上通过环境注入，不在审计输出或命令中写入；本次 GitHub 匿名路径不需要。

## 5. 真实硬件资格（当前无台架）

Owner 确认暂无已确认或授权的台架。没有查询真实串口、台架、设备标识、生产 ERP 或运行槽，未刷写、未做物理或网络故障注入。[HW-01 至 HW-17 原矩阵](R0_VERIFICATION.md#5-真实硬件验收矩阵)完整保留；[本包机器计划与采集模板](R0_CLOSEOUT_HARDWARE.json)不是填好的观察记录。

| ID | 待取得的证据 | 当前 |
|---|---|---|
| HW-01 | 真设备、已安装布局、版本/镜像与活动槽的只读观察 | NOT_RUN |
| HW-02 | 将构建制品与授权设备运行身份核对；软件 PASS 单列 | NOT_RUN |
| HW-03 | HX118 冷启动、重连、USB/VCP/RX/generation | NOT_RUN |
| HW-04 | E100 固件、型号、能力与错误响应拒绝 | NOT_RUN |
| HW-05 | 40 个格逐一观察，ACK、板状态、机械反馈分开 | NOT_RUN |
| HW-06 | 单格命令及真实机械结果 | NOT_RUN |
| HW-07 | 已可能发出但无 ACK，UNKNOWN 持久化且不自动复发 | NOT_RUN |
| HW-08 | 掉电恢复与报告，不重放业务动作 | NOT_RUN |
| HW-09 | W5500 PHY、DHCP、DNS、TLS、应用认证 | NOT_RUN |
| HW-10 | 有线失效后真实蜂窝接管及会话废止旧授权 | NOT_RUN |
| HW-11 | 有线恢复后认证、提升顺序与会话连续性 | NOT_RUN |
| HW-12 | ML307R SIM、PDP、IP/信号与真实认证数据承载 | NOT_RUN |
| HW-13 | 蜂窝时钟偏移与 TLS 日期/证书判定 | NOT_RUN |
| HW-14 | 长稳：任务栈、堆、连接、断网恢复及事件 | NOT_RUN |
| HW-15 | 配网中断、权限/配置恢复 | NOT_RUN |
| HW-16 | 分区、签名、双槽、中断/回滚及可用 Recovery | NOT_RUN |
| HW-17 | 多轮 40 格机械操作、并发消息及持久化回执 | NOT_RUN |

进入实测前先确认台架别名、权限和目标，确认供电及测量方法、隔离网络/服务、布局/槽及恢复方案。执行方法必须由获准的实机条件决定，计划不授权任何动作。每条 Observation 关联实际时刻、执行者、设备与接线、精确源/镜像、步骤、预期/实际和对应原件；采集电气档位/量程/表笔、网络及物理分层字段。若设备结果不明，记 `UNKNOWN` 并人工对账，绝不把缺失 ACK 当未发送、盲重发或强行宣称通过。历史蜂窝单板能力及一次 365 ms 现场记录仍是历史事实，不是本轮资格。

## 6. 工程索引、Owner 材料与下一步

- 现场与身份：[现场基线](FIELD_BASELINE_R0.md)、[归档布局和发布记录](../release/huangpu-20261205/README.md)、[R0 工程包](R0_WORKPACKAGE.md)。设备检验前不得将归档型号/接线当作本轮读回。
- 功能/实现：[架构与职责](ARCHITECTURE.md)、[通信/控制/存储契约](R0_COMMUNICATION_BASELINE.md)、[配置矩阵](R0_CONFIGURATION_MATRIX.md)、[差距](R0_IMPLEMENTATION_GAPS.md)。PR23 基线仍是旧 polling；Ethernet 优先、Cellular 回退的黄浦配置及 FC10 守卫、UNKNOWN/持久化回执设计没有在本包改变；未来 WSS 仍非现行实现。
- 回归与复现：[资格总账](R0_VERIFICATION.md)，包含 25 项历史、G0.1 和 HW-01…17 证据边界；[迁移与恢复](R0_MIGRATION_HANDOFF.md)保留 R1–R5 和 Factory/OTA 边界。
- Owner 待审材料：本报告的精确源码/Tree、原件与 Manifest、失败及修复、公开独立取得证明、逐项硬件占位与风险、兼容/迁移限制。**材料已整理，但缺 17 项实机结论，不能提交为正式 R0 验收。** 后续在同一 WP 记录真实硬件、失败及新资格；经过软件/硬件/证据审查后由 Owner 正式接受或退回。不预设任何 Owner 例外或 `NOT_APPLICABLE`。

```ini
ADH_R0_CLOSEOUT=BLOCKED_HARDWARE
SOFTWARE_QUALIFICATION=PASS_G0_1_EXACT_SOURCE
FIELD_PROFILE_BUILD=PASS_G0_1_EXACT_SOURCE
HARDWARE_QUALIFICATION=NOT_RUN
EVIDENCE_CUSTODY=PASS_FOR_APPROVED_PUBLIC_ORIGINALS
INDEPENDENT_RETRIEVAL=PASS_FOR_APPROVED_PUBLIC_ORIGINALS
RESTRICTED_FUTURE_HARDWARE_CUSTODY=NOT_ESTABLISHED
ENGINEERING_DOCUMENTATION=PASS_FOR_CURRENT_SCOPE
FINAL_EVIDENCE_AUDIT=BLOCKED_BY_MISSING_HARDWARE_EVIDENCE
OWNER_ACCEPTANCE_PACKAGE=PREPARED_NOT_SUBMITTED
OWNER_ACCEPTANCE=PENDING
R0_DELIVERY_STATUS=BLOCKED
R1_AUTHORIZATION=AUTHORIZED_BY_OWNER_WITH_HARDWARE_QUALIFICATION_DEFERRED_TO_FIELD
```

下一步仅在有经授权的隔离台架后补齐 G0.2，必要时先批准未来敏感证据的私密保管位置。不重复建包，不重跑不受影响的 G0.1，不转入 R1。即使 Owner 以后正式接受 R0，也必须另外批准 R1。


## 7. Owner 后续指令 — 2026-12-07

本节是原 Closeout 之后的追加决策，不改写前述 R0 执行事实、原始证据或历史资格。

Owner 明确调整并授权 R1 按 [R1 统一工程 WorkPackage](R1_WORKPACKAGE.md)实施：

- 一个完整 R1，不拆成 R1.0.x 或多个相互等待的工作包；
- 目标为 WSS 全双工唯一生产通信、完善 Ethernet > Wi-Fi > Cellular 网络基础设施、正式功能默认启用、ESP32 OTA 安全闭环、远程诊断调试，以及必要的 Server SDK/服务端适配；
- 保持 PR #23 的柜机业务、物理执行、UNKNOWN、去重和持久回执语义；
- R0 HW-01 至 HW-17 不作为 R1 开始/软件实现完成的前置门槛，延期至现场使用 R1 精确镜像验收；
- 不得把延期的硬件项目标记为 PASS、WAIVED 或 FIELD_QUALIFIED。

**状态解释：** R0 仍为 BLOCKED_HARDWARE，Owner Acceptance 仍为 PENDING；本授权是允许在 R0 未完成硬件资格的情况下开展指定范围 R1 实现，不是追认 R0 PASS，也不是发布、部署、烧录或现场操作授权。R1 软件完成后只能记 FIELD_CANDIDATE，硬件资格与现场接受另行判定。

### 7.1 已知证据计数限制

最终 Manifest 66435f25d15c39196dfbfa6d586fdf32fb53a34cf9c68db3d823c4b07b841056 的证据树包含 13 个对象记录；既有 CUSTODY-PUBLIC-READBACK 审计记录报告实际下载 9 个对象。现有记录因此不能证明最终 13 个对象全部完成独立取回复验。原始两份 ZIP 的既有哈希/成员复核事实不因此撤销；最终 Manifest 的完整对象取回复验仍需追加记录，不得把 9 个对象写成 13 个。该证据补齐不阻塞 R1 软件实现，但须在最终证据报告中明确关闭或保留。
