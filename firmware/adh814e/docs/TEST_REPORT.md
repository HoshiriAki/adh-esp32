---
document: ADH814E-V1.0 TEST_REPORT
firmware: v1.2.2 (FW_VERSION 0x0105)
date: 2026-12-01
status: draft
authority: proposed
source_of_truth: false
---

# TEST_REPORT.md — v1.2.2 RAW24 与映射重建验证报告

> **本报告只记录实际执行过的测试。** 未执行的标 `NOT_RUN`，
> 需要真实锁具/功率的标 `BLOCKED`。**编译通过不等于硬件验收。**

---

## 1. 执行环境（实际，非声明）

| 项目 | 实际值 |
|---|---|
| 操作系统 | Windows（`C:\Users\Hoshi\Documents\deepseek-harness\default-workspace\ADH814E-V1.0`） |
| 固件编译器 | **SDCC 4.6.0 #16555 (MINGW64)** |
| HEX 打包 | `packihx.exe`（同发行包） |
| 主机测试编译器 | **gcc 13.3.0**（Ubuntu 24.04，WSL2） |
| 主机 Python | **CPython 3.11.9**，pyserial **3.5** |
| 构建参数 | `-mmcs51 --model-small --stack-auto --iram-size 256 --xram-size 2048 --code-size 49152 --std-c99 --opt-code-speed` |
| 目标 MCU | STC8G2K48S4（48 KB Flash / 2 KB xdata） |

> Windows 上无 GNU make、无 gcc。固件用 PowerShell 直接调用 sdcc；
> 主机单元测试在 WSL2 的 gcc 下编译运行。

---

## 2. 结果分类总表

| 类别 | 状态 | 说明 |
|---|---|---|
| `SOURCE_IMPLEMENTED` | ✅ | RAW24 模式、状态寄存器、上位机 raw 命令、映射数据源 |
| `COMPILE_PASS` | ✅ | SDCC 全量编译，**0 warning / 0 error** |
| `UNIT_TEST_PASS`（固件） | ✅ | **777 checks / 0 failure** |
| `UNIT_TEST_PASS`（上位机） | ✅ | **152 tests / 0 failure** |
| `STATIC_VERIFIED` | ✅ | 内存、CRC 回归、HEX 可复现、文档帧逐条校验 |
| `LOGIC_HARDWARE_PASS` | ⚠️ **仅协议层** | `RAW24_PROTOCOL_COM4 = PASS`（v1.2.1 实板）；**电平复测/MOS/功率均 `NOT_RUN`** |
| `POWER_STAGE_PASS` | ❌ `NOT_RUN` | 未接 12V 负载 |
| `LOCK_ACTUATION_PASS` | ❌ `NOT_RUN` | 本轮未执行开锁 |
| `FULL_MAPPING_PASS` | ❌ `NOT_RUN` | 40 门未标定 |
| `GITHUB_DRAFT_HANDOFF_COMPLETE` | ❌ 见 §8 | 工程目录仍非 Git 仓库 |
| `KNOWLEDGE_ISSUE_HANDOFF_COMPLETE` | ✅ 见 §9 | Issue #142 已附录回执 |

---

## 3. 固件构建证据

```
编译器  : SDCC 4.6.0 #16555 (MINGW64)
模块数  : 13（新增 raw24.c）
结果    : 0 warning, 0 error；链接 0 error
产物    : build/adh814e.hex  (46 268 bytes)
SHA-256 : 09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E
可复现  : 两次独立全量构建 → 相同 SHA-256（实测 match: True）
```

### 3.1 内存占用（SDCC `.mem`，实测）

| 区域 | v1.1.0 | **v1.2.2** | 上限 | 占用率 |
|---|---:|---:|---:|---:|
| ROM / Flash | 15 378 | **16 396 B** | 49 152 | **33.4 %** |
| xdata | 334 | **343 B** | 2 048 | **16.7 %** |
| 内部 RAM (DSEG) | 113 | 113 B | 128 | 88.3 % |
| 栈可用 | 223 | **223 B** | — | — |

v1.2.2 相比 v1.1.0 增加 1 018 B ROM 与 9 B xdata（RAW24 + 配置互斥），
没有新增内部 RAM 压力。

---

## 4. 固件单元测试

```
命令 : wsl -e bash -lc "cd tests && make CC=gcc && ./run_tests"
结果 : 777 checks, 0 failure(s)   ALL TESTS PASSED
```

### 4.1 测试数沿革（按版本分层，与实际运行一致）

| 版本 | 增量 | 累计 | 主要新增 |
|---|---:|---:|---|
| v1.1.0 基线 | 664 | 664 | 多 Profile、映射、协议 |
| v1.2.0（RAW24） | +84 | 748 | RAW24 掩码/保持/释放、状态块、CRC 回归 |
| v1.2.1（能力位） | +1 | 749 | 能力位必须与已发布模块一致 |
| v1.2.2（配置互斥） | +28 | **777** | FC10 execute/polarity/custom 拒绝后无副作用 |

`664 + 84 + 1 + 28 = 777`，与实际运行输出一致。

### 4.2 v1.2.2 新增测试（28 项，`test_raw24_config_mutex`）

| 覆盖点 | 检查内容 |
|---|---|
| FC10 PROFILE_EXECUTE | 拒绝且 **Profile ID 不变**、checksum 不变 |
| FC10 POLARITY | 拒绝且 **极性表不变**、checksum 不变 |
| FC10 CUSTOM_SET | 拒绝且 **CUSTOM 表不变**、checksum 不变 |
| FC06 PROFILE_SELECT | 原有互斥行为保留 |
| 拒绝后保持完好 | RAW24 保持未被破坏、掩码不变 |
| release 后恢复 | 三条命令均可正常执行 |

> 每项都**同时**校验返回码与状态无副作用。
> 只查返回码无法发现 v1.2.1 的缺陷：当时 PROFILE_EXECUTE 确实返回了
> BUSY，但 Profile 已经被改掉了。

### 4.2.1 各套件静态计数（与源码逐项核对）

| 套件 | 检查点 |
|---|---:|
| `test_config` | 18 |
| `test_crc` | 32 |
| `test_mapping` | 30 |
| `test_protocol` | 65 |
| `test_profile_manager` | 37 |
| `test_profile_switch_guard` | 7 |
| `test_cabinet_mapping` | 43 |
| `test_driver_map` | 29 |
| `test_output_engine` | 36 |
| `test_custom_profile` | 18 |
| `test_protocol_profile` | 38 |
| `test_protocol_polarity` | 11 |
| `test_protocol_custom` | 5 |
| `test_protocol_raw` | 10 |
| `test_protocol_busy` | 11 |
| `test_legacy_compatibility` | 11 |
| `test_raw24_core` | 32 |
| `test_protocol_raw24` | 33 |
| `test_raw24_business_compat` | 10 |
| `test_raw24_config_mutex` | 28 |

> 静态 `CHECK` 计数为 504；实际运行报 **777**，差异来自循环内重复执行的
> 检查（例如对 40 个格口逐个断言）。两个数字都对，只是口径不同：
> 前者是**源码里写了多少条断言**，后者是**运行时执行了多少次检查**。


### 4.3 实板验证（COM4 / RS485）—— 按真实串口日志统一

本轮的实板证据全部来自 `tools/lab_log.txt` 的原始 TX/RX 帧，
不采用任何未经日志支持的口头结论。

#### 4.3.1 v1.2.0 (0x0103) —— 发现能力位缺陷（已被后续修复取代）

| 项目 | 状态 |
|---|---|
| RAW24 命令执行（下发/倒计时/到期/release/ESTOP/互斥） | PASS（日志有原始帧） |
| `CAPABILITY` | 0x039F，**缺 bit10** |
| 结论 | 固件功能可用但能力位漏报 -> v1.2.1 修复 |

#### 4.3.2 v1.2.1 (0x0104) —— 烧录后复测（2026-12-01 上午，历史快照）

日志证据（2026-12-01 09:08:49 / 09:09:54 两次会话）。**这是 v1.2.1 在当时板上的快照，不代表当前或 v1.2.2 状态。**

```
TX 01 03 00 10 00 01 85 CF   RX 01 03 02 07 9F FA 1C   -> CAPABILITY = 0x079F
TX 01 03 00 04 00 01 C5 CB   RX 01 03 02 01 04 B8 17   -> FW_VERSION = 0x0104
TX 01 10 01 09 00 03 06 00 00 04 00 0B B8 34 21
                             RX 01 10 01 09 00 03 51 F6  -> apply bit10 3000ms 接受
TX 01 03 00 14 00 05 C5 CD   RX 01 03 0A 00 01 00 00 04 00 0B A1 13 88 76 32
                                                 -> active=1 mask=0x000400 remain=0x0BA1
```

| 测试 | 状态 | 依据 |
|---|---|---|
| `RAW24_PROTOCOL_COM4`（下发/回读/异常码） | **PASS** | lab_log 原始帧 |
| RAW24 定时递减（1 ms 递减） | **PASS** | remain 从 0x0BB8 递减到 0x0BA1/0x0BA0 |
| RAW24 状态查询（0x0014–0x0018） | **PASS** | 状态块回读正常 |
| RAW24 自动到期 | **PASS** | 保持到期后 active 归 0 |
| RAW24 release（0x010A） | **PASS** | 释放后 active=0 |
| RAW24 ESTOP 清除保持 | **PASS** | ESTOP 后 active=0 |
| 配置互斥（cell/jog/profile 返回 0x06） | **PASS** | 原始帧 `01 86 06` |
| 掩码/保持越界拒绝（0x03） | **PASS** | bit24 / 5001ms / 49ms |

#### 4.3.3 仍未验证（不得从历史继承）

| 项目 | 状态 | 说明 |
|---|---|---|
| **v1.2.1 固件下 U9 QC 实际电压复测** | **NOT_RUN** | 本轮**没有**在新固件上做过万用表电平测量 |
| U9 QC 约 4.95 V | **NOT_RUN（新固件）** | 该数值来自 v1.0.2 历史 E01，不得当作 v1.2.x 验收 |
| MOS Gate 动态 | **NOT_RUN** | 需台架 |
| 功率级 / 单锁开锁 | **BLOCKED** | 需限流电源与锁具参数 |
| 40 门坐标映射 | **BLOCKED** | 一对一关系未成立 |

> **纪律**：协议层 PASS 不等于电平 PASS。
> `RAW24_PROTOCOL_COM4 = PASS` 只说明命令、状态机、定时与互斥正确；
> 它**不能**证明 595 引脚上真的出现了 4.95 V。

#### 4.3.4 排障中修正的两处误判

1. **误读异常码**：脚本曾把 `01 86 06` 的 `rsp[2]`（0x86 是功能码位）当异常码，
   误报返回 `0x03`。打印原始帧后确认是 **`0x06`（设备忙）**，互斥一直正确。
2. **状态显示漏列 RAW24**：`print_status()` 的能力名表缺 `CAP_RAW24_HOLD`，
   已补上并在缺失时显式告警。

### 4.4 关键断言（摘录）

```
字面掩码到达 595      : 0x00020400 原样写入 ✓
掩码 bit24            : RAW24_ERR_MASK（不是静默截断）✓
保持 5001 ms          : RAW24_ERR_HOLD ✓
保持 5000 ms          : OK ✓
脉冲中 apply          : RAW24_ERR_BUSY ✓
RAW24 保持中 cell/jog : OUT_ERR_BUSY ✓
RAW24 保持中切换Profile: 异常 0x06 ✓
ESTOP 清除 RAW24      : active=0 ✓
到期切断              : 仅 /OE，不额外锁存 ✓
空闲刷新抑制          : 保持中 0，释放后 1 ✓
复位丢弃保持          : re-init 后 active=0 ✓
```

---

## 5. 上位机测试

```
命令 : python tools/test_lab.py
结果 : Ran 152 tests ... OK
```

| 套件 | 内容 |
|---|---|
| 原有 73 项 | CRC、FC03/06/10、Profile、坐标解析、记录、报告、超时 |
| **TestRaw24Frames** | 帧形状、**6 组 CRC 回归**、状态块解析、能力位门控 |
| **TestRaw24Cli** | 子命令存在、`--yes` 守卫、掩码范围、保持上限、每 bit 后释放 |
| **TestMappingDataSource** | 位序锚点、13 路柜体 bit、未映射位、P/N-MOS 极性方向、冲突保留、JSON 导出 |

### 5.1 测试实际抓到的缺陷

| # | 缺陷 | 影响 | 修复 |
|---|---|---|---|
| 1 | `raw24_apply_body` 手拼帧少写 mask 高字节 | **整帧被固件拒绝**（byte-count 与内容不符） | 抽出 `raw24_apply_body()` 单一构造点，两处调用共用 |
| 2 | `cmd_raw_set` 用了 `& 0xFFF` 而非 `& 0xFFFF` | mask_hi 被截断 | 改为 `& 0xFFFF` |
| 3 | `has_raw24_support` 写成模块函数而非 Device 方法 | 测试与实际调用不一致 | 增加 Device 方法，模块级保留包装 |
| 4 | README/PROTOCOL 中 RAW24 帧 CRC 手写错误 | 文档给人错误的帧 | 全部用 `build_frame()` 重算；加入 9 条固件 + 6 条上位机 CRC 断言 |

> 第 1 条如果没被测试拦住，**第一次现场 RAW24 测试会全部失败**，
> 而现象只是"设备不响应"，很难定位。

---

## 6. 映射数据源验证

`tools/adh814e_mapping.py` 是机器可读的映射事实源，由 12 条测试约束：

| 测试 | 约束什么 |
|---|---|
| `test_bit_location_matches_e01_anchor` | bit10 = U9 QC / pin2（E01） |
| `test_13_cabinet_bits` | 柜体 13 路必须是 0-7,10-14 |
| `test_non_cabinet_bits_not_invented` | bit8/9、bit20-23 **不得**有柜体映射 |
| `test_pmos_vgs_is_negative` | P-MOS 组实测 VGS 必须为负 |
| `test_nmos_vgs_falls_toward_zero` | N-MOS 组激活 VGS 必须低于空闲 |
| `test_no_door_map_one_to_one_claim` | 柜门映射状态必须是 `NOT_ONE_TO_ONE` |
| `test_p02_conflict_preserved` | P02 (10,2) 绿线冲突必须保留 |
| `test_every_driver_row_has_source` | 每一行都必须有 E 编号来源 |

这些测试的作用是**防止日后把推断悄悄升级成实测**。

---

## 7. 未执行 / 被阻断的测试

| 项目 | 状态 | 原因 |
|---|---|---|
| v1.2.2 真实 RS485 通信 | `NOT_RUN` | 本轮未连接硬件 |
| v1.2.2 RAW24 实板验证 | `NOT_RUN` | 同上；需按 `BENCH_TEST_PLAN.md` 阶段 RAW 执行 |
| bit10 锚点复测（v1.2.2） | `NOT_RUN` | 历史 E01/E16 证据保留，但**不继承**为 v1.2.2 PASS |
| 24 位逐位扫描（v1.2.2） | `NOT_RUN` | 需台架；工具已就绪 |
| 柜门 40 格标定 | `BLOCKED` | 需 12V + 锁具 + 现场；且映射前提未成立 |
| 功率级 / 单锁开锁 | `BLOCKED` | 锁具额定参数与 J5 输入范围仍 UNKNOWN |
| 栈深度最坏路径实测 | `NOT_RUN` | 需在线调试 |
| GitHub Actions | `NOT_RUN` | 无仓库 |

---

## 8. 工程仓库与 GitHub 交付状态

**R0 复检结果：`ADH814E-V1.0` 仍不是 Git 仓库。**

```
$ git -C ADH814E-V1.0 status
fatal: not a git repository (or any of the parent directories): .git
```

| 检查 | 结果 |
|---|---|
| 项目目录 `.git` | ❌ 无 |
| 任意父目录是 Git 仓库 | ❌ 无 |
| `HoshiriAki` 账号下有 ADH814E 固件仓库 | ❌ 无 |

因此本轮**没有**：创建分支、提交代码、创建 Draft PR、记录源码 SHA/Tree。
**未擅自 `git init`** —— 新建仓库不满足任务书"现有正式固件仓库"的要求。

产物均已就绪，可直接 `git add` 进任意现有仓库，无需重做工作。

---

## 9. 知识库与 Issue 交付

见 Issue #142 的工程回执（本条之后追加）与知识库分支
`research/adh814e-lock-matrix-2026-11-29`。

本轮对知识库的改动是**追加式**：只同步 E04–E87 的关键裁决与 v1.2.2 工程交接，
不改动既有历史测量，不晋升任何结论。

---

## 10. 结论

```text
RAW24_FIRMWARE_IMPLEMENTED          ✅
RAW24_PROTOCOL_IMPLEMENTED          ✅
RAW24_HOST_TOOL_IMPLEMENTED         ✅
MAPPING_DATA_SOURCE_IMPLEMENTED     ✅
FIRMWARE_TESTS_PASS                 ✅ 777 / 0
HOST_TOOL_TESTS_PASS                ✅ 152 / 0
BUILD_PASS                          ✅ 0 warning
MEMORY_QUALIFICATION_PASS           ✅ ROM 16 396 B (33.4%) / xdata 16.8% / stack 223 B
REPRODUCIBLE_BUILD_PASS             ✅ 两次构建同 SHA-256
GITHUB_DRAFT_HANDOFF_COMPLETE       ❌ BLOCKED（无仓库）
KNOWLEDGE_ISSUE_HANDOFF_COMPLETE    ✅
```

**硬件资格单独记录，不随上述结论晋升：**

```text
LOGIC_HARDWARE_PASS    RAW24_PROTOCOL_COM4 = PASS (v1.2.1); LEVEL_RETEST/MOS/POWER = NOT_RUN
POWER_STAGE_PASS       BLOCKED
LOCK_ACTUATION_PASS    BLOCKED
FULL_MAPPING_PASS      BLOCKED
PHYSICAL_CELL_MAP      UNQUALIFIED (0/40 一对一)
```
