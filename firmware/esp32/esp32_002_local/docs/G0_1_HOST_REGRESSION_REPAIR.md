# ADH-G0-1-20261207 — Host regression repair and requalification

**G0.1 PASS. R0 field qualification remains BLOCKED.** No hardware operation, deployment, release, merge, Actions, real business endpoint or device state change was authorized or performed. This document appends evidence; it does not rewrite the previous [R0 verification](R0_VERIFICATION.md) or [R0 evidence](R0_EVIDENCE.json).

## A. 精确基线

| 对象 | Commit | Tree |
|---|---|---|
| 历史 R0 原始实测（20/25） | `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921` | `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f` |
| 冻结执行起点／本工作包 RED | `0eedd507849de7875e113fd7a47e5207c789d6b43b036cfa9e26b36bd7f416a8` | `a496a825d2ed964d9771d5ab4acc12f0be296970b4d82699b8cfa9c7e6ede2e5` |
| 最终实际 Host / field 执行对象 | [`28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc`](https://github.com/HoshiriAki/adh-esp32/commit/28c072618eff1115c13f1451ee573b54bebdea2a39a7c6cce01dfff680cca4bc) | `33d8d2840f7bbad97bed95219db7cf8ce0b4fd7d6b11af395abce2687c590c6a` |

分支 `esp32-integrated-development`。冻结时工作区洁净、远端 HEAD 与本地相同，历史实测至已交付起点仅文档变更。PR23 来源 `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc` 是祖先，OPEN / Draft。按 Owner 对远端范围的确认，只推集成分支，在 [PR23](https://github.com/HoshiriAki/adh-esp32/pull/23) 追加回执，不改其 fork/head/base。新资格绑定上述源提交；本文件另行 docs-only 提交，不能冒称其自身做了运行时复验。完整交付提交 SHA 与远端回读在 PR23 回执中。

## B. 真实根因与最小改动

| ID | 独立 RED 根因 | 修改路径与修复 | 行为保留 / GREEN |
|---|---|---|---|
| HOST-02 | `uxTaskGetStackHighWaterMark` 隐式声明。IDF v5.5.6 真实 API 为 `UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t xTask)`（目标头还有 `PRIVILEGED_FUNCTION`）。 | [Host task stub](../tests/adh_runtime_stubs/freertos/task.h) 补匹配类型，[Host runtime harness](../tests/test_adh_runtime.c) 提供显式不可用实现；若误调用就断言，测试不伪造栈水位。 | 普通 pthread/guard、USB 世代、维护互斥、UNKNOWN 等断言及 `ADH_RUNTIME_WHITEBOX` 实际源码饱和断言均执行，exit 0。生产栈观测未改。 |
| HOST-05 | 从 `persist` 到 `report_pending` 之间提取的真实代码调用 `time(NULL)`，丢失源文件的 `<time.h>`。 | [提取器](../tests/test_erp_journal.py) 只在生成头部加标准头，原生产体逐字追加，未复制业务实现。 | 持久化/UNKNOWN/恢复/回执原断言通过，exit 0。 |
| HOST-15 | 原 runner 编译未变异 ADH 失败且捕获未展示 stderr；同生产 TU、同 stub、同 flags 独立编译证实与 HOST-02 一样。 | [Mutation runner](../tests/test_mutations.py) 分离基线、编译、运行、特定断言检测；[E100 fixture](../tests/test_adh_e100.c) 与 [Runtime fixture](../tests/test_adh_runtime.c) 仅增加原坏 CRC/已发送丢 ACK 用例的目标选择器。 | 原五处语义变异逐一在独立临时文件替换；默认 suites 全部原断言照跑；5 份已编译变异由指定断言终止，runner exit 0。 |
| HOST-23 | `int selected_route` 与 [权威路由枚举](../main/network_manager.h) 的 `network_transport_t` 比较触发 `-Werror=sign-compare`。调用者只有常量 Wi-Fi/Ethernet 或已校验的枚举。 | [erp_https.c](../main/erp_https.c) 的内部 `post_native` 参数使用枚举并移除无效转换；唯一生产改动是这两行类型对齐。 | 不动路由、候选/世代、复用、TTL 或超时；真实生产 C 的 DNS/TLS/interface、复用/失效/释放及 OTA transport ASan/UBSan 仍执行通过，exit 0。 |
| HOST-25 | 为线性化而构建的 Manager 引用 `https_release_idle_connection()`；未链接完整 HTTPS，原测试缺强符号边界。 | [Wi-Fi fixture](../tests/test_wifi_linearization.c) 增加显式计数 seam，复用原有 Cell transport；在 Cell 派发前断言恰调用一次，Wi-Fi/Ethernet 实际请求断言零次。 | 所有原事件交错、generation/授权撤销、Cellular ABA、恢复场景保持；真实 cleanup 由 HOST-23 测，本 seam 不伪装清理。exit 0。 |

没有删除顶层命令、放宽警告、改写原断言的预期或给测试二进制写入虚假 PASS。旧 20 PASS 不继承；所有 25 项重新实际执行。旧 R0 raw 未用，本包 RED 在冻结起点重新得到，不覆盖历史。

## C. 复现、复验与变异证据

执行环境：Ubuntu 24.04 WSL2，Python 3.12.3（已有 IDF venv），GCC 13.3.0/glibc 2.39，ESP-IDF v5.5.6、Xtensa GCC 14.2.0、CMake 3.30.2、Ninja 1.13.2。原 py/SDK/mbedTLS 依赖复用，不安装也不升级。`CFLAGS` 等覆盖未设置，不关闭 sanitizer。测试原有公开依赖抓取和 loopback fixture 不是真实 ERP。

| 检查 | RED 实际 | GREEN 实际 | 结果 |
|---|---|---|---|
| HOST-02 | 1 | 0，including white-box saturation | PASS |
| HOST-05 | 1 | 0 | PASS |
| HOST-15 | 1 | 0，baseline + 5/5 | PASS |
| HOST-23 | 1 | 0，ASan/UBSan | PASS |
| HOST-25 | 1 | 0，link + Cell/native boundary + races | PASS |
| 完整 Host | 历史 20/25（非本包重跑 RED） | 25/25，runner exit 0 | PASS |
| 编译及无关 abort 拒绝负控 | — | 2/2，外部诊断校验 exit 0 | PASS |
| 黄浦 Field Build | 历史 PASS | exit 0 | PASS |

重新执行入口见 [25 项原 runner](../tests/run_all.py) 和 [证据 JSON](G0_1_HOST_REGRESSION_EVIDENCE.json)。在仓库外 clean clone 与全新 TMPDIR 执行，日志由未改动的 [recorder](../tools/record_validation.py) 捕获，前后确认 HEAD/Tree/工作区。`python tests/run_all.py` 的 25 个实际标记完全匹配固定顺序，无 `FAILED:`、尾行 `HOST RESULT: PASS`；依原 runner 聚合逻辑，25 项 exit 0（逐项行范围在 JSON 中）。专项各自单独记录原实际 exit。

Mutation 首先将**未变异生产源码**分别编译/运行两个完整基线及两个定向用例；再生成并成功编译五份变异后依次执行。各变异均是 GCC compile 0，执行 `-6`（Python 直接等待进程获得 `SIGABRT`），且 `LC_ALL=C` 的 stderr 精确匹配下列函数及断言表达式，而非仅检查 return code：

| ID | ✓ 检测到的原断言 |
|---|---|
| M1 CRC | `test_ack_rejections`：损坏 ACK 必须返回 `RTU_BAD_CRC` |
| M2 FW | `test_identity`：匹配的 firmware identity 必须被认可 |
| M3 坐标 | `test_all_field_vectors`：生成帧必须与原 40 格向量相等 |
| M4 授权 | `test_guard_and_wifi_independence`：拒绝的授权只走 `IG`，没有物理写入；变异点是外层 guard，未冒称变异了 USB 锁内 guard |
| M5 UNKNOWN | `test_unknown_no_retry_and_cooldown`：已经可能发出、ACK 丢失必须是 `ADH_OPEN_UNKNOWN` |

附加负控在独立外部测试脚本中模拟编译器失败（exit 86，stdout/stderr 均保留，未运行变异）和无关断言 `SIGABRT`（未误计通过）。生产源码/实际资格没有注入这些负控。断言文本识别覆盖本轮 Linux/glibc 格式；macOS 和其他环境本轮未实测。Host 不调度真实 FreeRTOS 任务、不测栈水位，不代表任何硬件验收。

## D. 构建、哈希与可取得性

ESP-IDF v5.5.6；[完整现场 sdkconfig](../release/huangpu-20261205/sdkconfig) 复制到源码外；defaults 明确按 **base → ERP → OTA → Ethernet**；源码外独立 `field-build`。输入哈希、真实 argv、IDF 版本和完整日志在索引/证据包。归档 BIN `sha256sum -c` 通过，SHA-256 `f3a1c62c766ab764c4d65dec2bf64dadd600b8bf5a3e11e9f033a35d407ba4bc`；本次应用摘要不同，不宣称 bit-for-bit 复现。

**保留链接/制品容量警告：应用 `0x149bc0` 大于 `factory` 的 `0x100000`（超出 `0x49bc0` / 302,016 bytes）。不得执行默认 factory 刷写建议。未刷写、未发布任何固件。**

| 新产物（证据根相对路径） | Bytes | SHA-256 |
|---|---:|---|
| `artifacts/esp32_002_local.bin` | 1,350,592 | `cd7544f38e25f7dce1282e0ec9959316cd0a48f429288a6cccfa7e241de69eaa` |
| `artifacts/esp32_002_local.elf` | 12,509,632 | `295dde083421303cad40b6aa069138ea853116f5ed58f1d17ffc3af34b8c66f0` |
| `artifacts/bootloader/bootloader.bin` | 20,544 | `e43a84efcbf761c2ac5bdd1501643240016925380f2795c6c082ecbf1c2c1dc3` |
| `artifacts/partition_table/partition-table.bin` | 3,072 | `df46353112f6b7c4b3fe26aa2212f5cf2682c775c362ad33f2fb610e9d95b6bb` |

| 主要日志（证据根相对路径） | SHA-256 |
|---|---|
| `before/HOST-02.log` | `fa8c114dc6ae3008d73c89f4393aa31966b9baa748a074e021a401930e1d1c4a` |
| `before/HOST-05.log` | `54da851c80aa2ee789fec0e0b91e9295623971555818cfce86994f776cfa0b5a` |
| `before/HOST-15.log` | `393dd2d581239664e8a87cd67020153f20020f61a3c2d0d358853636936b1862` |
| `before/HOST-23.log` | `1d3db4d339c3c4c8852b5e3334ce0c65b663153d947344f41450ea284ebf04e4` |
| `before/HOST-25.log` | `0bdc75d4977d66d47ef3eba937f23d0dbd0162e62fdf994bd975dc5fb1b0dda5` |
| `before/HOST-15-baseline-compiler.log` | `2b689f5738cdce73207ea3deaabd4789e43cf873184a49827ed9ae41a6fb3bba` |
| `after/HOST-02.log` | `3359ece35143994981f1b7e7ad3dc9a1994f1ee0a4390ad22a943bf782a10769` |
| `after/HOST-05.log` | `d74d56fb20a8d186935e66b18d5512fcac326d10cdfe9fa36e419c3d58656fb4` |
| `after/HOST-15.log` | `b2e663d2cd00db9deff45f2c40757a63b93cc4bb9e857dbaff095a3021907022` |
| `after/HOST-23.log` | `5b9e55620882d7705a09f3f7e2d6e16cf57b4ef78962e70071867942c8526ef3` |
| `after/HOST-25.log` | `e7084146369d1e30edb3ca16f5c4d6b3ba403cdfedaba94aaf320986845d2e9f` |
| `full/HOST-ALL.log` | `93499d786dae004a0d4c24183292907680657a784e4322ad8fcb3b227c8a028b` |
| `field/FIELD.log` | `ba00501915de110ca76f026661260e6d4ffcf51d92615d33e592d08e3786b847` |
| `diagnostics/MUTATION-FAILURE-REPORTING.log` | `bb16a59f5dcda3be5dcba2cbf65140e29a22c79dc83746f93088c6e51c3b1222` |

原始环境/源码检查、嵌套 Wi-Fi/Ethernet helper logs 和其它文件 hash 详见 [G0.1 Evidence JSON](G0_1_HOST_REGRESSION_EVIDENCE.json)。`G0_1_raw_evidence.zip`，5,480,201 bytes，SHA-256 `4069039ef78f9c06d5ab35ad33310b9ded009cf599a7e6338f08a42dc6cb011f`。原始日志/构建制品在**独立 Owner 本地证据区**，远端地址为 `null`；仓库仅持久化脱敏命令模板、结果和摘要，不能当成已经远端上传原件。日志和独立运行制品不放进源码仓库。

## E. 结论与交接

```text
HOST-02=PASS HOST-05=PASS HOST-15=PASS HOST-23=PASS HOST-25=PASS
HOST_TESTS_EXPECTED=25 HOST_TESTS_ACTUAL=25 HOST_TESTS_PASS=25 HOST_TESTS_FAIL=0
MUTATION_BASELINE=PASS MUTATION_DETECTION=5/5 HOST_REGRESSION=PASS
G0_1_STATUS=PASS
G0_1_HOST_REGRESSION=PASS
FIELD_PROFILE_BUILD=PASS
HARDWARE_QUALIFICATION=NOT_RUN
OWNER_ACCEPTANCE=PENDING
R0_DELIVERY_STATUS=BLOCKED
```

只关闭 G0.1 软件回归项。G0.2、G0.3、G0.4 及 R0 整体资格不在本次授权内，仍不提前进入 R1。历史蜂窝单板能力不被本轮 `NOT_RUN` 否定，也不能替代新源码目标设备资格。
