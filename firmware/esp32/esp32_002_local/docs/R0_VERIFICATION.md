# R0 测试、构建与资格矩阵

> **当前资格：** [Latest Qualification](#latest-qualification--2026-12-07)记录 G0.1 在 `28c0726` 上的 Host 25/25、Mutation 5/5、负控 PASS 和黄浦构建 PASS。硬件仍 `NOT_RUN`、Owner 验收 `PENDING`、R0 整体 `BLOCKED`。本次 Owner 指令已授权统一 R1 软件实现；HW-01 至 HW-17 仍 NOT_RUN 并延期至现场，不作为 R1 软件实现前置。
>
> **历史证据：** [Historical Execution](#historical-execution--2026-12-06)保留 `62c86ac` 当日 20 PASS / 5 FAIL 的逐项事实与诊断。两套记录各有独立的机器索引；文档提交不是任一运行时实测 SHA。

## 1. 资格层级和证据范围

| 标签 | 只证明什么 | 不证明什么 |
|---|---|---|
| SOURCE_VERIFIED | 指定源码具有所述结构/逻辑 | 编译成功、网络/机械可用 |
| HOST_TEST_PASS | 表中某命令在给定Host环境exit0 | 目标板、所有内部负例、后续SHA |
| BUILD_PASS | 指定IDF/profile完整编译链接exit0 | 镜像可安全刷factory、已运行、硬件资格 |
| HARDWARE_PASS | 具体板/接线/用例实际测量 | 全矩阵或其他板/其他SHA |
| FIELD_QUALIFIED | 经Owner接受的精确镜像/环境整套资格 | 自动授权Release/部署 |

执行证据由本地工程 Agent 产出，哈希、源码及文档核验不等于独立第三方审核或 Owner 签收。当前软件资格仅绑定 G0.1 实测源码；硬件 NOT_RUN，Owner 接受 PENDING，R0 BLOCKED。R1 已获范围限定的软件实现授权，但发布与部署仍未授权。

## Latest Qualification — 2026-12-07

**ADH-G0-1-20261207** 的实际执行对象是 `28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc`，Tree `33d8d2840f7bbad97bed95219db7cf8ce0b4fd7d6b11af395abce2687c590c6a`。交付 HEAD `db74c59af705a265446be5ee6ac378bdfdb6e3be416796e2c84e163f4a7f6e44` 及本次档案同步提交均只承载证据或文档，不是新的运行时执行对象。

[原修复报告](G0_1_HOST_REGRESSION_REPAIR.md)记录独立复现、根因及修复。下表只是[原机器证据](G0_1_HOST_REGRESSION_EVIDENCE.json)的导航和摘要，不另建日志、退出码或执行清单；如需逐项核验，以所链接字段为准。

| 证据字段 | 本轮采用的最新资格摘要 |
|---|---|
| [`host_full`](G0_1_HOST_REGRESSION_EVIDENCE.json#L342) | 完整 25 项重新执行；预期 25、实际 25、25 PASS / 0 FAIL |
| [`targeted_retest`](G0_1_HOST_REGRESSION_EVIDENCE.json#L218) | 五项原失败均有独立专项复验，全部 PASS |
| [`mutation`](G0_1_HOST_REGRESSION_EVIDENCE.json#L751) / [`mutation.negative_controls`](G0_1_HOST_REGRESSION_EVIDENCE.json#L802) | 两个未变异基线通过；对应断言检出 5/5；编译失败与无关 abort 两类负控 PASS |
| [`field_build`](G0_1_HOST_REGRESSION_EVIDENCE.json#L827) | ESP-IDF v5.5.6 黄浦现场 profile PASS；保留 factory 超限警告，构建不授予刷写许可 |
| [`availability`](G0_1_HOST_REGRESSION_EVIDENCE.json#L1211) | G0.1 执行时仅 Owner 本地，`remote_uri: null` 原样保留；后续固定提交下载和校验见 [Closeout 独立取得](R0_CLOSEOUT.md#4-独立取得与证据审查) |
| [`status`](G0_1_HOST_REGRESSION_EVIDENCE.json#L1221) | G0.1 Host PASS；Hardware NOT_RUN；Owner PENDING；R0 BLOCKED |

G0.2 硬件资格、G0.4 Owner 正式验收仍 `PENDING`；G0.3 通过范围只包含 [Closeout 已实际取得的两份获准原包](R0_CLOSEOUT.md#4-独立取得与证据审查)。未来实机证据另需获准保管位置。R1 已获 Owner 范围限定的软件实现授权；硬件资格延期至现场。

## Historical Execution — 2026-12-06

历史执行对象：`62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921`，Tree `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f`。当日 06:15–06:18 +08 的已记录执行中，Host 预期/实际均为 25 项，20 PASS / 5 FAIL，总 exit 1；现场构建 PASS。原始方法见[原任务](R0_LOCAL_EXECUTION_TASK.md)，执行明细以[原始 R0 机器索引](R0_EVIDENCE.json)为准。原历史退出码及日志范围保持不变，不代表当前资格。

## 2. 历史执行输入、环境与预期集合

- 源码、PR23祖先及358 tracked files在Windows与WSL独立副本逐项核验；执行前后clean，HEAD/Tree不变。输入现场归档位于[release](../release/huangpu-20261205/README.md)，sha256sum -c为OK。
- Ubuntu24.04/WSL2、Python3.12.3(IDF已有venv)、GCC13.3.0、glibc2.39、OpenSSL3.0.13、cryptography44.0.3。IDF v5.5.6 / Xtensa GCC14.2.0 / CMake3.30.2 / Ninja1.13.2.git.kitware.jobserver-pipe-1。
- CJSON_DIR使用IDF cJSON；ML307_MBED_BUILD使用已有IDF mbedTLS3原生库；MBEDTLS_SOURCE为已有2.28.9源码。OTA测试按原代码下载公开cJSON v1.7.19；执行日志未为这次临时下载另记内容摘要，不能宣称全依赖bit-reproducible。
- `CFLAGS`、`CONFIG_STORE_SANITIZERS`未额外设置；原内置ASan/UBSan保留；独立全sanitized、TSan、额外SDK测试NOT_RUN。第23项带sanitizer编译失败，不能计sanitizer运行通过。
- 预期集合来自[任务](R0_LOCAL_EXECUTION_TASK.md)与[runner](../tests/run_all.py)，预先固定25顶层命令，非从成功项反推。每项输入为该精确源码/其原fixture及上列环境，预期exit0；下表目的限定覆盖范围。
- 系统Python前置检查缺cryptography、exit1，runner为0项；保留host.log和其hash，改选**已有**IDF venv后第一次实际执行25项，没有安装依赖或重跑失败测试。

## 3. 历史全部 25 项结果与方法

2026-12-06 实际入口 `python tests/run_all.py`。下表只记录该次执行，每项对应当时源码的原脚本，未改期望、stub、警告或超时。原runner顺序执行并继续累计失败，最后HOST RESULT: FAIL，5个FAILED均exit1；确认25标记和最终终态完整，才按其逻辑将未列FAILED项记exit0。逐项日志来自同一次完整日志分段，非分开重跑。

| ID | 对象/命令脚本 | 目的 | 预期exit | 实际exit/结果 | 原始日志定位 |
|---|---|---|---:|---|---|
| HOST-01 | [tests/run.sh](../tests/run.sh) | E100帧/40坐标向量/身份/ACK与HTTP安全策略 | 0 | 0 / PASS | `host-01.log` / full:41–47 |
| HOST-02 | [tests/test_adh_runtime.sh](../tests/test_adh_runtime.sh) | 真实ADH运行时最后guard及UNKNOWN不重发 | 0 | 1 / FAIL | `host-02.log` / full:48–57 |
| HOST-03 | [tests/test_hx118_guard.py](../tests/test_hx118_guard.py) | 真实HX118锁/世代/ACK不确定性 | 0 | 0 / PASS | `host-03.log` / full:58–59 |
| HOST-04 | [tests/test_boot_sequence.py](../tests/test_boot_sequence.py) | 启动健康确认及业务激活顺序 | 0 | 0 / PASS | `host-04.log` / full:60–66 |
| HOST-05 | [tests/test_erp_journal.py](../tests/test_erp_journal.py) | ERP持久化与执行恢复 | 0 | 1 / FAIL | `host-05.log` / full:67–90 |
| HOST-06 | [tests/test_event_journal.sh](../tests/test_event_journal.sh) | 独立事件队列断电/错误/容量 | 0 | 0 / PASS | `host-06.log` / full:91–100 |
| HOST-07 | [tests/test_config_store.py](../tests/test_config_store.py) | 配置存储/迁移/补丁/校验 | 0 | 0 / PASS | `host-07.log` / full:101–136 |
| HOST-08 | [tests/test_server_config_contract.py](../tests/test_server_config_contract.py) | 服务器配置契约 | 0 | 0 / PASS | `host-08.log` / full:137–139 |
| HOST-09 | [tests/test_network_session.sh](../tests/test_network_session.sh) | 网络候选/会话世代失效 | 0 | 0 / PASS | `host-09.log` / full:140–148 |
| HOST-10 | [tests/test_ml307.py](../tests/test_ml307.py) | ML307 AT/socket/TLS与时钟 | 0 | 0 / PASS | `host-10.log` / full:149–257 |
| HOST-11 | [tests/test_ota_isp.py](../tests/test_ota_isp.py) | OTA签名/镜像/ISP边界 | 0 | 0 / PASS | `host-11.log` / full:258–268 |
| HOST-12 | [tests/test_runtime_random.py](../tests/test_runtime_random.py) | 随机标识/DRBG fail-closed | 0 | 0 / PASS | `host-12.log` / full:269–277 |
| HOST-13 | [tests/test_provision_ap_key.py](../tests/test_provision_ap_key.py) | 配网AP密钥生成 | 0 | 0 / PASS | `host-13.log` / full:278–281 |
| HOST-14 | [tests/test_mock_device_server.py](../tests/test_mock_device_server.py) | loopback模拟服务器协议 | 0 | 0 / PASS | `host-14.log` / full:282–297 |
| HOST-15 | [tests/test_mutations.py](../tests/test_mutations.py) | 安全mutation探测能力 | 0 | 1 / FAIL | `host-15.log` / full:298–309 |
| HOST-16 | [tests/test_provision_button.py](../tests/test_provision_button.py) | 配网物理按键 | 0 | 0 / PASS | `host-16.log` / full:310–316 |
| HOST-17 | [tests/test_provision_wifi.py](../tests/test_provision_wifi.py) | Wi-Fi配置生命周期 | 0 | 0 / PASS | `host-17.log` / full:317–321 |
| HOST-18 | [tests/test_provision_portal.py](../tests/test_provision_portal.py) | 门户接口 | 0 | 0 / PASS | `host-18.log` / full:322–336 |
| HOST-19 | [tests/test_provisioning_ui.py](../tests/test_provisioning_ui.py) | 门户UI安全 | 0 | 0 / PASS | `host-19.log` / full:337–344 |
| HOST-20 | [tests/test_provisioning_controller.py](../tests/test_provisioning_controller.py) | 配网控制器状态机 | 0 | 0 / PASS | `host-20.log` / full:345–353 |
| HOST-21 | [tests/test_provisioning_local_http.py](../tests/test_provisioning_local_http.py) | 本地HTTP认证与门禁 | 0 | 0 / PASS | `host-21.log` / full:354–358 |
| HOST-22 | [tests/test_ethernet_link.py](../tests/test_ethernet_link.py) | W5500生命周期fakeSDK | 0 | 0 / PASS | `host-22.log` / full:359–378 |
| HOST-23 | [tests/test_ethernet_https.py](../tests/test_ethernet_https.py) | native HTTPS世代/连接约束 | 0 | 1 / FAIL | `host-23.log` / full:379–392 |
| HOST-24 | [tests/test_ethernet_session.py](../tests/test_ethernet_session.py) | Ethernet session并发集成 | 0 | 0 / PASS | `host-24.log` / full:393–408 |
| HOST-25 | [tests/test_wifi_linearization.py](../tests/test_wifi_linearization.py) | Wi-Fi线性化并发集成 | 0 | 1 / FAIL | `host-25.log` / full:409–433 |

全部顶层命令的便携规范化表示、逐项摘要hash、完整日志hash/UTC/退出码详见[索引](R0_EVIDENCE.json)。索引标记command_representation=NORMALIZED_TEMPLATE：python替代执行端已有venv的绝对executable，TMPDIR/RUN替代已展开的本机路径；原始逐字argv留在Owner原日志，不把模板冒充逐字执行字符串。24/25内部helper的完整commands.log和源manifest也保留在原证据包；内部子用例未运行不能按顶层命令数量冒称已覆盖。

### 3.1 五项失败：首错与复现入口

下表左侧是 2026-12-06 的历史诊断，右侧是 G0.1 的关闭记录。历史执行未修复这些问题，且未借用 G0.1 的诊断来改写当时可见的输出。

| ID | 历史失败：实际首错/边界 | 当次不能得出的结论 | 当前状态 |
|---|---|---|---|
| HOST-02 | [历史 adh_local.c:136](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_local.c#L136) 调用 `uxTaskGetStackHighWaterMark`，历史 Host SDK stub 未声明，`-Werror` 隐式声明 | 内部运行时断言已通过 | [CLOSED / G0.1](G0_1_HOST_REGRESSION_REPAIR.md?plain=1#L19) |
| HOST-05 | 提取的 `worker_execute.h` 调用 `time(NULL)` 无声明；编译器提示 `<time.h>` | 目标固件也必然编译失败 | [CLOSED / G0.1](G0_1_HOST_REGRESSION_REPAIR.md?plain=1#L20) |
| HOST-15 | [历史 mutation 基线](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/tests/test_mutations.py#L43-L45) 未变异 ADH 编译 exit 1，尚未进入五个 mutation 循环；第 29 行 `capture_output` 未输出内部 stderr | 编译失败是成功检出 mutation；或臆造当次未输出的内部诊断 | [CLOSED / G0.1](G0_1_HOST_REGRESSION_REPAIR.md?plain=1#L21) |
| HOST-23 | [历史 erp_https.c:392](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_https.c#L392) route enum 与 `int` 比较，`-Werror=sign-compare` | sanitizer 二进制已运行 | [CLOSED / G0.1](G0_1_HOST_REGRESSION_REPAIR.md?plain=1#L22) |
| HOST-25 | `network_manager_post` 链接找不到 `https_release_idle_connection` | Wi-Fi 并发行为通过；helper 默认 `DIRTY iteration` 标签也不等于 Git 工作区变脏 | [CLOSED / G0.1](G0_1_HOST_REGRESSION_REPAIR.md?plain=1#L23) |

**HOST-05 是历史 Host 提取器的依赖诊断，不是生产固件编译缺陷。** 生产 worker 的标准库头未被提取进测试片段；原始现场构建和 [G0.1 精确源码的现场复建](G0_1_HOST_REGRESSION_EVIDENCE.json#L827)均通过，不应推断目标固件也缺 `<time.h>`。HOST-15 的独立根因确认另见 G0.1 修复报告，而非当次捕获缺失的 stderr。

历史复现使用同环境的表中脚本/索引 command；先锁源码和输出目录。原 HOST-23 脚本的 `HTTPS_TEST_OUTPUT` 默认指向历史外部目录，未遵循 `TMPDIR`，但使用唯一 `TemporaryDirectory` 且自动清理；没有覆盖旧产物，完整输出保留于历史证据。此偏离原样披露；后续获准的新 run 须显式指定专用变量，不覆盖旧日志。

### 4. 历史构建说明与制品

以下构建过程、警告和产物摘要属于 2026-12-06 的 `62c86ac`；G0.1 产物另见[机器记录](G0_1_HOST_REGRESSION_EVIDENCE.json#L827)。现成环境由执行端已有IDF导出脚本激活，版本实际检查为ESP-IDF v5.5.6；依赖不就绪即记BLOCKED，不能删除用例/关闭TLS或-Werror。下列为**复现模板而非本次新执行声明**；RUN须在仓库外且不存在，先确定可信IDF/Host依赖，记录版本/日志。源码副本必须精确checkout执行SHA且clean；不要在有文档WIP的共享目录运行要求clean的recorder。

```sh
# 在精确执行源码的app目录；RUN为新建的外部run目录，APP为当前app绝对路径。
export PYTHONDONTWRITEBYTECODE=1
APP="$(pwd)"
mkdir "$RUN" # 必须原先不存在；父目录已准备且处于仓库外
export TMPDIR="$RUN/tmp"
export HTTPS_TEST_OUTPUT="$RUN/https" # 新run显式隔离；不改变已归档那次执行事实
mkdir "$TMPDIR" "$HTTPS_TEST_OUTPUT" "$RUN/field-config"
export CJSON_DIR="$IDF_PATH/components/json/cJSON"
# MBEDTLS_SOURCE/ML307_MBED_BUILD必须是已核实版本的外部依赖；确切版本见索引。
unset CFLAGS CONFIG_STORE_SANITIZERS
python tools/record_validation.py --output "$RUN/host.json" -- python tests/run_all.py
cp release/huangpu-20261205/sdkconfig "$RUN/field-config/sdkconfig.huangpu"
python tools/record_validation.py --output "$RUN/field.json" -- \
  python "$IDF_PATH/tools/idf.py" -B "$RUN/field-build" \
  -D "SDKCONFIG=$RUN/field-config/sdkconfig.huangpu" \
  -D "SDKCONFIG_DEFAULTS=$APP/sdkconfig.defaults;$APP/sdkconfig.erp.defaults;$APP/sdkconfig.ota.defaults;$APP/release/huangpu-20261205/ethernet.defaults" build
```

不要因Host exit1在shell -e下丢失后续构建任务，应独立调度并记录实际exit，不能用`|| true`冒充通过。本次两条recorder独立并行；实际command完整保存于Owner原记录，模板改用便携变量，非原命令逐字复制。

输入归档sdkconfig与初始外部副本SHA相同，均`280dfed0dd957652f4dac893337c847dac125854c33ebd819e6873ae2f0ac4a0`。四个DEFAULTS顺序不变：base→ERP→OTA→huangpu ethernet。构建输出独立仓库外field-build，exit0；有效配置副本/ELF/BIN及bootloader/分区bin在Owner证据包，所有大小/hash在索引。原归档镜像1350592B/hash f3a1c62c…；新应用1350592B/hash 0b85445d…，**不声称二进制相同**。

**factory警告：** 0x149bc0应用超过0x100000 factory槽0x49bc0=302016B，不能直接执行默认flash建议。[分区](../partitions.ota.csv)的OTA槽各2MiB；它能装下不等于安全部署、正确当前槽或Recovery已资格。没有进行28个对象去调试重比，没有刷写设备/分区/NVS/eFuse。

## 5. 真实硬件验收矩阵

输入必须绑定板卡版本、接线、设备身份/镜像/hash/槽位、网络和故障夹具；记录命令/预期/实测/日志hash/责任人/未覆盖范围。当前没有本轮设备输入和硬件日志，全部NOT_RUN；Owner明确授权实机后才可执行，不能由本文推导设备操作许可。

| ID | 目标/目的 | 预期与观察 | 本轮实际 | 下一责任 |
|---|---|---|---|---|
| HW-01 | 设备归档身份 | 只读设备版本/运行槽与归档记录一致；不得假定仍在ota_1 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-02 | 现场构建 | 软件构建证据已单独BUILD_PASS；未读取目标设备 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-03 | HX118冷启动重连 | 枚举、VCP、RX、generation及拔插 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-04 | E100资格 | FW/model/capability及错误型号/非法应答 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-05 | 40格映射 | 10×4每个实际格与坐标一一对应 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-06 | 单格动作 | FC10、ACK、机械表现分别记录 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-07 | UNKNOWN | 丢失/破损ACK持久化UNKNOWN，不重发FC10 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-08 | 掉电 | FC10前后故障窗口；只恢复报告不恢复物理动作 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-09 | W5500上线 | PHY/link、DHCP、DNS、TLS服务器认证 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-10 | 有线失效 | 拔线、地址变化、DHCP丢失后转Cellular | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-11 | 有线恢复 | Cellular工作时先有线认证再提升 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-12 | 蜂窝真实承载 | SIM/注册/附着/PDP/地址/DNS/TLS/握手 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-13 | 蜂窝时钟 | 正负偏移、无效时间与TLS日期验证 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-14 | 长稳 | 旧现场模式任务栈/堆/连接资源，非宣称WSS长稳 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-15 | 配网中断 | 当前AP关闭/恢复实况；后续持续可用目标另验 | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-16 | OTA故障 | 非活动槽、校验、断电/断网、回滚/Recovery | NOT_RUN | 目标硬件负责人；另行授权 |
| HW-17 | 40格持续业务 | 多轮柜门、并发消息、事件与回执一致性 | NOT_RUN | 目标硬件负责人；另行授权 |

HW-02的软件BUILD_PASS单独成立，不把整机矩阵改为HARDWARE_PASS。历史Owner确认的蜂窝单板能力/参数读取和PR23单格365ms现场记录继续保留为历史证据；它们既不被本轮NOT_RUN否定，也不能填补本轮W5500+ML307整机、40格、掉电和长稳资格。

## 6. 证据保管、失效与验收

原索引中的本地保管标记属于其记录时点。后续 [Closeout 保管与独立取得](R0_CLOSEOUT.md#4-独立取得与证据审查)在 Owner 对确切范围的公开许可下保管并实际从 GitHub 匿名取得两份原包，验证大小、哈希和成员关联；不是只回读索引。未来敏感实机证据不适用此公开许可。

摘要/哈希不是真实性签名或 Owner 签收。源码、测试、依赖、工具链或 profile 变化须按受影响范围重新资格验证，新 SHA 不能继承旧 PASS；本轮文档提交仅引用既有证据，Host/Mutation/Build 均 `NOT_RUN`。R0 仍 `BLOCKED`；G0.2–G0.4 的责任及权限见[交接](R0_MIGRATION_HANDOFF.md#g02g04-当前交接)，R1 已获 Owner 范围限定的软件实现授权；硬件资格延期至现场。
