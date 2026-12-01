---
document: ADH814E-V1.0 HANDOFF
firmware: v1.2.2 (FW_VERSION 0x0105)
date: 2026-12-01
status: draft
authority: proposed
source_of_truth: false
issue: https://github.com/HoshiriAki/talos-knowledge/issues/142
---

# HANDOFF.md — ADH814E V1.0 RAW24 与 24 位映射重建

> 目标：**另一个对话或工程师，不重新问用户任何已记录过的测量，
> 就能直接继续工作。**

---

## 1. 三十秒摘要

| 项目 | 状态 |
|---|---|
| 固件版本 | **v1.2.2**，寄存器 `FW_VERSION = 0x0105` |
| 包标识 | **R1.1**（仅文档修订；固件与测试未变，HEX 哈希不变） |
| HEX | `09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E`（46 268 B） |
| 固件测试 | **777 checks / 0 failure** |
| 上位机测试 | **152 tests / 0 failure** |
| 实板验证 | ⚠️ **v1.2.1 (0x0104)** 于 2026-12-01 上午在 COM4 实测 RAW24 协议层；**v1.2.2 (0x0105) 尚未烧录**，其配置互斥修复目前**只有单元测试证据** |
| 已修复缺陷 | v1.2.0 的 `CAPABILITY` 漏置 bit10（**v1.2.1 已补**，实板回读 0x079F） |
| 编译 | SDCC 4.6.0，**0 warning / 0 error**，可复现 |
| 内存 | ROM 16 396/49 152 B（33.4%）、xdata 343/2 048 B（16.8%）、栈 223 B |
| 映射覆盖 | bit→595 **24/24**；bit→ULN **21/24**；bit→Gate **13/24**；bit→柜体线 **13/24** |
| 柜门映射 | **0/40 一对一**（E09–E13 多门响应，未裁决） |
| 硬件资格 | **R1.1 本轮未上电**；功率/开锁/全映射全部 `NOT_RUN`/`BLOCKED`。注：L27 的 v1.2.1 实板结果属 2026-12-01 上午那次会话，与「本轮未上电」不冲突 |
| Git | ❌ **工程目录仍非 Git 仓库**，无分支无 PR |

**一句话**：RAW24 固件、工具、映射数据源与文档全部完成并测试通过；
**硬件一行未验**；**Git 交付仍被"目录不是仓库"卡住**。

---

## 2. 本轮做了什么

### 2.1 RAW24 诊断模式（任务书 §五）

| 要求 | 实现 |
|---|---|
| 接受完整 24-bit 掩码 | `CMD_RAW24_APPLY 0x0109`，FC10 qty=3 `[mask_hi, mask_lo, hold_ms]` |
| bit=1 → 595 逻辑高 | 字面写入，无极性转换（`raw24.c: hc595_write(s_mask)`） |
| 不走业务行列映射 | 完全绕过 `address_resolver` / `driver_map` / `profile` |
| 有限保持，默认 1000 ms，上限 5000 ms | `BOARD_RAW24_HOLD_*` |
| 到期自动释放 | `raw24_tick()` 挂在 Timer0 ISR，中断内 `/OE` 禁能 |
| 保留 ESTOP | `0x0102` 同时清除 RAW24 |
| 状态查询 | `0x0014`–`0x0018`（active / mask_hi / mask_lo / remain / hold_max） |
| 与业务 Profile 互斥 | 双向：RAW24 保持中业务命令 `0x06`；脉冲/冷却中 RAW24 `0x06` |
| 释放不用"全零=安全" | 释放 = `/OE` 禁能 → 锁存空闲图案 → 重新使能 |
| 旧命令兼容 | P01 默认，`0x0100`–`0x0105`、`0x0110` 行为不变 |

**寄存器选址依据**：`0x0100`–`0x0108` 已占用，`0x0110` 为脉宽。
选 **`0x0109` / `0x010A`**（连续未用），只读块接在 `0x0013` 之后的
**`0x0014`–`0x0018`**。

### 2.2 上位机（任务书 §六）

```powershell
raw set <mask> [--hold-ms N] [--yes]
raw release
raw status
raw sweep [--bits ...] [--measure] [--yes]
```

`raw sweep` 每次只置一个 bit，**每次之后立即释放**，逐条追加到 JSONL，
字段包含：固件版本、bit、mask、595 芯片/输出/脚、测点、LOW/HIGH 读数、
导线、人工判断、Modbus TX/RX、时间戳、原始实验编号。

### 2.3 统一映射数据源（任务书 §六末）

`tools/adh814e_mapping.py` —— 三层机器可读数据源：

| 层 | 内容 |
|---|---|
| `BIT_TO_DRIVER` | bit → 595 → ULN → MOS Gate/Drain，含 path 性质与实测 VGS |
| `BIT_TO_WIRE` | bit → 连接器 → 线号 → 颜色 → MOS 漏极端点 |
| `DOOR_MAP` | 已被实测的组合与观察结果（**不做坐标推断**） |

每行都带 `evidence` 与 `source_ref`（E 编号）。可导出 JSON：

```powershell
python tools\adh814e_mapping.py --export build/mapping.json
```

---

## 3. 24 位映射基线（完整表）

| bit | 595 | ULN | MOS Gate | 路径 | 空闲→激活 VGS | 柜体线 | 证据 |
|---:|---|---|---|---|---|---|---|
| 0 | U8 QA/p15 | U12 OUT7/10 | Q4 G2/4 | resistor | (未录) | W8-01 红 | E62 |
| 1 | U8 QB/p1 | U12 OUT6/11 | Q4 G1/2 | resistor | 0 → −1.80 | W8-02 黑 | E63 |
| 2 | U8 QC/p2 | U12 OUT5/12 | Q5 G2/4 | resistor | 0 → −1.80 | W8-03 灰 | E64 |
| 3 | U8 QD/p3 | U12 OUT4/13 | Q5 G1/2 | resistor | 0 → −1.82 | W8-04 黄 | E65 |
| 4 | U8 QE/p4 | U12 OUT3/14 | Q6 G2/4 | resistor | 0 → −1.82 | W8-05 绿 | E66 |
| 5 | U8 QF/p5 | U12 OUT2/15 | Q6 G1/2 | resistor | 0 → −1.81 | W8-06 橙 | E50 |
| 6 | U8 QG/p6 | U12 OUT1/16 | Q7 G2/4 | resistor | 0 → −1.81 | W8-07 棕 | E56 |
| 7 | U8 QH/p7 | U13 OUT7/10 | Q7 G1/2 | resistor | 0 → −1.81 | W8-08 粉 | E67 |
| 8 | U9 QA/p15 | U13 OUT6/11 | **UNKNOWN** | — | — | 未用 | E21 |
| 9 | U9 QB/p1 | U13 OUT5/12 | **UNKNOWN** | — | — | 未用 | E20 |
| 10 | U9 QC/p2 | U13 OUT4/13 | Q9 G1/4 | direct | 2.14 → 0.46 | W5-01 黑白 | E16/E45 |
| 11 | U9 QD/p3 | U13 OUT3/14 | Q9 G2/2 | direct | 2.13 → 0.43 | W5-02 绿白 | E69 |
| 12 | U9 QE/p4 | U13 OUT2/15 | Q10 G1/4 | direct | 2.13 → 0.64 | W5-03 紫白 | E70 |
| 13 | U9 QF/p5 | U13 OUT1/16 | Q10 G2/2 | direct | 2.13 → 0.60 | W5-04 棕白 | E71 |
| 14 | U9 QG/p6 | U14 OUT7/10 | Q11 G1/4 | direct | 2.14 → 0.65 | W5-05 蓝白 | E48 |
| 15 | U9 QH/p7 | U14 OUT6/11 | Q11 G2/2 | — | — | 未用 | E42 |
| 16 | U10 QA/p15 | U14 OUT5/12 | Q12 G1/4 | — | — | 未用 | E42 |
| 17 | U10 QB/p1 | U14 OUT4/13 | Q12 G2/2 | — | — | 未用 | E42 |
| 18 | U10 QC/p2 | U14 OUT3/14 | Q13 G1/4 | — | — | 未用 | E42 |
| 19 | U10 QD/p3 | U14 OUT2/15 | Q13 G2/2 | — | — | 未用 | E42 |
| 20 | U10 QE/p4 | **无** | — | — | — | 未用 | E29/E30 |
| 21 | U10 QF/p5 | **无** | — | — | — | 未用 | — |
| 22 | U10 QG/p6 | **无** | — | — | — | 未用 | — |
| 23 | U10 QH/p7 | U14 OUT1/16 | **UNKNOWN** | — | — | 未用 | E29/E31 |

### 3.1 关键电气事实

```
P-MOS（bit0-7）  : 空闲约 0 V   → 激活约 -1.8 V   （bit=1 朝导通）
N-MOS（bit10-14）: 空闲约 2.13 V → 激活 0.43-0.65 V（bit=1 朝关断）
ULN→Gate        : P-MOS 约 8.8-9.4 kΩ 电阻路径；N-MOS 低阻直连
```

**两组方向相反。不得跨通道推广极性。**

### 3.2 不得补齐的位

- **bit20、bit21、bit22**：无任何 ULN 通道响应记录。**不得按编号规律赋予用途。**
- **bit8、bit9**：ULN 通道已确认，但对应哪颗 MOS 未知。**不得赋予柜体用途。**
- **bit15–bit19**：N-MOS 静态映射有记录，但**不被当前柜体线束使用**。

---

## 4. RAW24 完整指令表

> 全部帧由 `build_frame()` 生成，并有 **9 条固件 + 6 条上位机** CRC 断言。
> 地址 `0x01`；换地址只改首字节（CRC 需重算）。

### 4.1 状态查询

| 功能 | 帧 | 应答 |
|---|---|---:|
| 完整状态（25 寄存器） | `01 03 00 00 00 19 84 00` | 55 B |
| v1.1.0 块（20 寄存器） | `01 03 00 00 00 14 45 C5` | 45 B |
| v1.0.1 兼容（16 寄存器） | `01 03 00 00 00 10 44 06` | 37 B |
| RAW24 块（5 寄存器） | `01 03 00 14 00 05 C5 CD` | 15 B |

### 4.2 RAW24 下发（`0x0109`，FC10 qty=3）

| 用途 | 帧 |
|---|---|
| bit2，保持 1000 ms | `01 10 01 09 00 03 06 00 00 00 04 03 E8 73 2C` |
| **bit10（E01 锚点），1000 ms** | `01 10 01 09 00 03 06 00 00 04 00 03 E8 33 DD` |
| bit0，1000 ms | `01 10 01 09 00 03 06 00 00 00 01 03 E8 63 2D` |
| bit0，最短 50 ms | `01 10 01 09 00 03 06 00 00 00 01 00 32 E2 46` |
| 全部 24 位，最长 5000 ms | `01 10 01 09 00 03 06 00 FF FF FF 13 88 2B 35` |
| 掩码 `0x000401`，默认保持 | `01 10 01 09 00 03 06 00 00 04 01 00 00 62 A3` |

### 4.3 释放与关断

| 用途 | 帧 |
|---|---|
| **RAW24 释放** | `01 06 01 0A 00 01 69 F4` |
| ESTOP（同时清 RAW24） | `01 06 01 02 00 01 E8 36` |
| 广播 ESTOP | `00 06 01 02 00 01 E9 E7` |

### 4.4 业务命令（不变）

| 用途 | 帧 |
|---|---|
| 选 P02 | `01 06 01 04 00 02 48 36` |
| P02 开 (1,1) | `01 06 01 01 01 01 19 A6` |
| 点动 bit10 | `01 06 01 03 00 0A F8 31` |

### 4.5 异常码速查

| 码 | 含义 | RAW24 相关触发 |
|---|---|---|
| `0x03` | 非法数据值 | 掩码 bit24+ 置位；hold 不在 50–5000 |
| `0x04` | 设备故障 | 映射非法 |
| `0x06` | 设备忙 | 脉冲中/冷却中下发 RAW24；RAW24 保持中发业务命令 |

---

## 5. 上位机使用说明

### 5.1 安装

```powershell
python -m pip install pyserial
```

### 5.2 RAW24 命令

```powershell
python tools\adh814e_lab.py --port COM4 raw status
python tools\adh814e_lab.py --port COM4 raw set 0x000400 --hold-ms 3000 --yes
python tools\adh814e_lab.py --port COM4 raw release

# 扫描：默认只打印计划
python tools\adh814e_lab.py --port COM4 raw sweep
# 真正执行并逐位记录
python tools\adh814e_lab.py --port COM4 raw sweep --yes --measure `
    --node "U9 pin2 QC" --raw-ref "复核 E01"
```

### 5.3 映射数据源（离线，不需要串口）

```powershell
python tools\adh814e_mapping.py                    # 24 位总表
python tools\adh814e_mapping.py --bit 10
python tools\adh814e_mapping.py --export build/mapping.json
```

### 5.4 安全默认值

| 行为 | 默认 |
|---|---|
| `raw set` | 需要输入 `yes`（除非 `--yes`） |
| `raw sweep` | **只打印计划**，`--yes` 才执行 |
| `raw sweep` 每 bit 后 | **立即 release**，不依赖超时 |
| 掩码越界 | 本地拒绝，不发给固件 |
| 保持越界 | 本地拒绝 |
| 业务 `cell` / `calibrate` | 仍需确认 / `--yes` |

---

## 6. 编译与测试

### 6.1 固件

```powershell
$SDCC = "C:\Program Files\SDCC\bin\sdcc.exe"
$FILES = "main","hc595_matrix","timer_safety","matrix_map","profile",
         "address_resolver","driver_map","output_engine","raw24",
         "modbus_crc","modbus_slave","rs485_link","board_io"
$CFLAGS = "-mmcs51","--model-small","--stack-auto","--iram-size","256",
          "--xram-size","2048","--code-size","49152","--std-c99",
          "--opt-code-speed"
New-Item -ItemType Directory -Force build | Out-Null
foreach ($f in $FILES) { & $SDCC $CFLAGS -c -o "build/$f.rel" "$f.c" }
$RELS = $FILES | ForEach-Object { "build/$_.rel" }
& $SDCC "-mmcs51" "--model-small" "--stack-auto" "--iram-size" "256" `
        "--xram-size" "2048" "--code-size" "49152" `
        "--out-fmt-ihx" -o "build/adh814e.ihx" @RELS
& "C:\Program Files\SDCC\bin\packihx.exe" "build/adh814e.ihx" > "build/adh814e.hex"
```

### 6.2 测试

```bash
wsl -e bash -lc "cd tests && make CC=gcc && ./run_tests"   # 777 checks
python tools/test_lab.py                                    # 152 tests
```

### 6.3 期望结果

```
固件 : 777 checks, 0 failure(s)   ALL TESTS PASSED
上位机: Ran 152 tests ... OK
HEX  : 09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E
```

> HEX 不匹配但测试全过 → 先确认 SDCC 仍是 **4.6.0**。
> 不同版本的代码生成会让 HEX 变化，这是正常的。

---

## 7. 仍然未知的硬件信息

| # | 未知项 | 影响 |
|---|---|---|
| 1 | **「595 空闲图案」是否等于物理关断** | **进入功率测试的硬前置**（E01: Q9 空闲 VGS ≈2.13 V） |
| 2 | 锁具 `DWDC4018CR-41CM-A` 额定电压/电流 | 无法设定限流与脉宽 |
| 3 | J5 允许输入范围 | 能否用 12 V |
| 4 | RP14 偏置网络 / N-MOS 10 kΩ 网络拓扑 | 解释空闲不关断的原因（E87 已暂停反推） |
| 5 | bit8/9、bit23 对应哪颗 MOS | 用途不明 |
| 6 | bit20–22 驱动什么 | 无任何响应记录 |
| 7 | 13 根柜体线 → 40 个物理门的分配 | **0/40 一对一** |
| 8 | 每通道最大持续电流 | 功率预算 |
| 9 | `反馈10` 电气规格与 10 路映射 | 无门状态读取 |
| 10 | 这份固件应放进哪个 Git 仓库 | **阻塞 Draft PR** |

### 7.1 必须保留的历史冲突

| 冲突 | 内容 |
|---|---|
| **P02 (10,2)** | 曾打开最下面最左门，观察到**绿色**导线；候选公式解析为**5芯蓝+8芯橙**。不一致，**未裁决**。 |
| **Q9 OUT4/OUT6** | 早期记录 U13 Pin11(OUT6) 与 Q9 G1 蜂鸣；后续确认 OUT4。E75 交叉测量支持 OUT4，但历史记录保留。 |
| **E53 U14 OUT7↔Q11 G1 9.710 kΩ** | 与 E79 双向低阻冲突；采用新版矩阵，原因未明。 |
| **U12 OUT6 原始 JSONL 缺口** | E29 指出无记录；用户现场 PASS 报告保留，但数据瑕疵不掩盖。 |

---

## 8. 下一阶段（依赖顺序）

| # | 任务 | 前置 | 产出 |
|---|---|---|---|
| 1 | **Owner 决定 Git 仓库归属** | — | 真实 SHA、可开 Draft PR |
| 2 | **RAW.1：bit10 锚点校准**（约 5 分钟，只需 5V） | 任务 1 不必等 | `RAW24_BASELINE = PASS` |
| 3 | 需要时 RAW.2 逐位补测 | 任务 2 | 更新映射表 |
| 4 | I.3：**空闲态物理关断确认** | 限流电源 | 决定 `CAP_IDLE_VERIFIED` |
| 5 | I.4：单通道限流验证 | 任务 4 | 功率预算 |
| 6 | J：单把锁开锁 | 任务 5 + 锁具参数 | 首次 `LOCK_ACTUATION_PASS` |
| 7 | L：40 门标定 | 任务 6 + 单 bit→单门确证 | `FULL_MAPPING_PASS` |

**任务 1 需人决策；任务 2 现在就能做，不需要 12V，不需要接锁。**

---

## 9. 用户下一次到台架只需做的事

**20 分钟的 bit10 锚点校准：**

1. 板子接 5V 逻辑供电，**J5 12V 不接，两个锁具线束拔下**。
2. 万用表直流 20 V 档，**黑表笔接 GND，红表笔接 U9 pin2**。
3. 运行：
   ```powershell
   python tools\adh814e_lab.py --port COM4 raw status
   python tools\adh814e_lab.py --port COM4 raw set 0x000400 --hold-ms 3000 --yes
   ```
4. 观察：应从约 0 V 跳到约 **4.9 V**，3 秒后**自动回落**。
5. 记录：
   ```powershell
   python tools\adh814e_lab.py record --kind static `
       --node "U9 pin2 QC (bit10 RAW24)" --value 4.90 --unit V `
       --supply "5V逻辑/12V断开/线束拔下" `
       --probe "黑接GND / 红接U9 pin2" --note "RAW.1 锚点校准"
   ```

**这次不要做**：不接 12V、不接锁具、不做 40 格扫描。

---

## 10. 给下一个对话的提示

```
接手 ADH814E-V1.0 RAW24 固件与 24 位映射重建工程。

先读：
  1. Issue #142：E81（板级综合基线）、E87（路线决定）、本轮工程回执
  2. docs/HANDOFF.md（本文）
  3. docs/HARDWARE_MAPPING.md（三层映射与证据等级）
  4. docs/TEST_REPORT.md（当前测试状态）
  5. docs/BENCH_TEST_PLAN.md 阶段 RAW（下一步动作）

当前状态：
  - 固件 v1.2.2，777 checks / 152 tests 通过，HEX 09255B5A…
  - 工程目录不是 Git 仓库，Draft PR 阻塞
  - 硬件资格全部 NOT_RUN / BLOCKED

不要做：
  - 不要重新问用户 E01-E87 已经记录的测量
  - 不要假设空闲图案等于物理关断
  - 不要按编号规律补齐 bit20-22、bit8/9、bit23
  - 不要在未确认极性前接 12V 或锁具
  - 不要擅自 git init 创建新仓库
  - 不要恢复电路原理图反推（E87 已暂停）

先做：
  - 确认用户希望把源码放进哪个仓库
  - 若用户已执行 RAW.1，核对结果并更新 TEST_REPORT
  - 若用户提供 I.3 数据，更新 CAP_IDLE_VERIFIED 与映射表
```

---

## 11. 文件清单（本轮新增/修改）

| 路径 | 状态 | 内容 |
|---|---|---|
| `raw24.c` | **新增** | RAW24 掩码 + 保持 + 释放 |
| `raw24.h` | **新增** | RAW24 契约与 API |
| `modbus_slave.c/.h` | 修改 | `0x0109`/`0x010A`、`0x0014`–`0x0018`、互斥、能力位 |
| `output_engine.c/.h` | 修改 | `out_business_locked()`，业务路径拒绝 |
| `timer_safety.c/.h` | 修改 | 空闲刷新在 RAW24 保持期间被抑制 |
| `main.c` | 修改 | `raw24_init()`、ISR 调 `raw24_tick()` |
| `board_config.h` | 修改 | RAW24 保持参数、版本 → 0x0105 |
| `tests/test_main.c` | 修改 | +84 项 RAW24 测试、+9 条 CRC 回归 |
| `tests/test_stubs.c/.h` | 修改 | 595 链仿真、`out_business_locked` 委托 |
| `tools/adh814e_lab.py` | 修改 | `raw set/release/status/sweep`、`raw24_apply_body()` |
| `tools/adh814e_mapping.py` | **新增** | 三层映射数据源 |
| `tools/test_lab.py` | 修改 | +24 项 RAW24/映射测试 |
| `tools/config.json` | 修改 | 边界说明更新 |
| `README.md` | 修改 | v1.2.2、RAW24 语义、新占用数字 |
| `PROTOCOL.md` | 修改 | RAW24 寄存器与完整帧表 |
| `docs/HARDWARE_MAPPING.md` | **重写** | 24 位映射基线、三层结构、柜门状态 |
| `docs/TEST_REPORT.md` | **重写** | 777/152、缺陷记录、实板验证、未执行项 |
| `docs/BENCH_TEST_PLAN.md` | **重写** | 阶段 RAW、I.4 关断前置 |
| `docs/HANDOFF.md` | **重写** | 本文 |
| `build/adh814e.hex` | 重建 | SHA-256 见 §1 |

> 历史文档保留未动：`BENCH_TEST_PLAN_V1_0_1_LOGIC_SIDE.md`、
> `FIRMWARE_REVIEW.md`、`DELIVERABLES.md`、`CHANGES_ROUND2.diff`。
