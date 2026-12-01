# ADH814E-V1.0 — v1.2.2-R1.1 交付包清单

**打包时间**：2026-12-01
**固件版本**：v1.2.2 / 寄存器 `FW_VERSION = 0x0105`
**HEX SHA-256**：`09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E`

---

## 1. 这是什么

ADH814E V1.0 柜锁控制板的完整工程：固件源码、协议、上位机工具、
实验记录、硬件映射基线与测试报告。

**v1.2.2 本轮增量**（三项修复，不是新增功能）：

1. 配置修改互斥修复（`0x0105` / `0x0106` / `0x0107`）
2. RAW24 扫描工具 LOW/HIGH 双阶段与测量有效性
3. bit23 → U14 OUT1 映射修正（Gate 动态统计 15/24 → 13/24）

**沿革**：RAW24 诊断模式由 **v1.2.0** 引入（掩码 + 有限保持 +
`0x0014`–`0x0018` 状态块 + `raw` 子命令），v1.2.1 修复其能力位，
v1.2.2 修复其配置互斥。24 位映射基线与统一映射数据源同样随 v1.2.0 提供。

**R1.1**：仅文档修订（版本沿革、证据来源、元数据），固件与测试未改动，
HEX 哈希不变。详见 `docs/CHANGES_v1.2.2-R1.1.md`。

---

## 2. 包内结构

```
ADH814E-V1.0/
├── PACKAGE_MANIFEST.md        ← 本文件
│
├── 固件源码（30 个 .c/.h + Makefile）
│   ├── board_config.h         ★ 硬件定义、引脚、极性、安全参数、版本
│   ├── stc8g_regs.h           STC8G SFR / SBIT
│   ├── main.c                 上电安全时序 + 主循环 + 唯一 Timer0 中断
│   ├── hc595_matrix.c/.h      3×74HC595 位操作驱动
│   ├── timer_safety.c/.h      1 ms tick、脉宽限制、冷却、看门狗
│   ├── raw24.c/.h             ★ RAW24 掩码 + 有限保持 + 释放
│   ├── matrix_map.c/.h        v1.0.1 的 24 位 ↔ (行,列)
│   ├── profile.c/.h           Profile 管理器
│   ├── address_resolver.c/.h  物理坐标 → 连接器线
│   ├── driver_map.c/.h        连接器线 → 595 bit + 逐通道极性
│   ├── output_engine.c/.h     24 位图案、单交点互斥
│   ├── modbus_slave.c/.h      Modbus RTU 协议层
│   ├── modbus_crc.c/.h        CRC16/MODBUS
│   ├── rs485_link.c/.h        UART3 + RS485 + RTU 分帧
│   ├── board_io.c/.h          拨码、LED（默认关闭）
│   ├── Makefile               SDCC 构建
│   └── test.ps1               现场只读稳定性自检脚本
│
├── build/                     编译产物（最终版，已清理中间文件）
│   ├── adh814e.hex            ★ 可直接用 STC-ISP 烧录
│   ├── adh814e.ihx
│   ├── adh814e.mem            内存占用报告
│   ├── adh814e.map            链接映射
│   └── adh814e.lk
│
├── docs/
│   ├── HANDOFF.md             ★ 交接说明、完整 HEX 指令表、下一步
│   ├── CHANGES_v1.2.2.md      ★ v1.2.2 变更清单（含缺陷与修复）
│   ├── NEXT_STAGE_bit10_ACCEPTANCE.md ★ 下一阶段台架验收说明
│   ├── HARDWARE_MAPPING.md    ★ 24 位映射基线、六层统计、证据等级
│   ├── TEST_REPORT.md         ★ 777/152 测试结果、缺陷记录、实板验证
│   ├── BENCH_TEST_PLAN.md     ★ 台架计划（阶段 RAW / I.3 关键前置）
│   ├── BENCH_TEST_PLAN_V1_0_1_LOGIC_SIDE.md   v1.0.1 逻辑侧手册（归档）
│   ├── FIRMWARE_REVIEW.md     v1.0.1 审查报告（历史，保留）
│   ├── DELIVERABLES.md        v1.0.1 交付说明（历史，保留）
│   ├── CHANGES_ROUND2.diff    第二轮差异（历史，保留）
│   └── NCE6005AS.pdf          Q9 器件数据手册
│
├── tests/                     固件主机单元测试（gcc）
│   ├── test_main.c            777 checks
│   ├── test_stubs.c/.h        硬件桩
│   └── Makefile
│
└── tools/
    ├── adh814e_lab.py         ★ 主实验工具（status/profile/cell/raw…）
    ├── adh814e_mapping.py     ★ 统一映射数据源（三层，可导出 JSON）
    ├── test_lab.py            152 项上位机测试
    ├── config.json            串口配置与能力边界说明
    ├── adh814e_channel_probe.py   单测点 24-bit 扫描工具
    ├── adh814e_group_sweep.py     P02 固定轴扫描工具
    ├── adh814e_axis_sweep.py      P02 正交扫描工具
    ├── *.jsonl                ★ E16–E71 原始实验记录（不可再生证据）
    ├── *.log                  对应串口原始日志
    ├── measurements.jsonl     早期实验记录（E01–E12）
    ├── lab_log.txt            上位机操作日志
    └── README*.md/.txt        工具说明
```

---

## 3. 包内验证状态（实测，非声明）

```
编译器    : SDCC 4.6.0 #16555 (MINGW64)
编译结果  : 13 模块，0 warning / 0 error
HEX       : build/adh814e.hex (46 268 bytes)
HEX SHA256: 09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E
可复现    : 从本包源码重新编译 → 相同 SHA-256（已实测）
内存      : ROM 16 396/49 152 B (33.4%)；xdata 343/2 048 B (16.8%)；栈 223 B

固件测试  : 777 checks / 0 failure  (gcc 13.3.0, WSL2 Ubuntu 24.04)
上位机测试: 152 tests / 0 failure   (CPython 3.11.9 + pyserial 3.5)

> 上述测试是**用本包内文件实际重跑**的结果，不是从别处转录。

---

## 4. 硬件资格：全部未验证

```
LOGIC_HARDWARE_PASS    RAW24_PROTOCOL_COM4 = PASS (v1.2.1 实板)
LEVEL_RETEST (U9 QC)   NOT_RUN
POWER_STAGE_PASS       BLOCKED
LOCK_ACTUATION_PASS    BLOCKED
FULL_MAPPING_PASS      BLOCKED
PHYSICAL_CELL_MAP      UNQUALIFIED (0/40 一对一)

**编译通过和单元测试通过不等于硬件验收。**

---

## 5. 怎么用这个包

### 5.1 烧录

1. USB-TTL 接 UART1：P3.0(RxD) / P3.1(TxD)
2. STC-ISP 选 `STC8G2K48S4`，IRC 频率选 **24 MHz**
3. 打开 `build/adh814e.hex`，冷启动下载

### 5.2 编译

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

> **必须带 `--stack-auto`**。不加会因内部 RAM 溢出而链接失败。

### 5.3 跑测试

```bash
# 固件（需 gcc；Windows 上用 WSL）
wsl -e bash -lc "cd tests && make CC=gcc && ./run_tests"

# 上位机
python tools/test_lab.py
```

### 5.4 上位机常用

```powershell
python tools\adh814e_lab.py ports
python tools\adh814e_lab.py --port COM4 status
python tools\adh814e_lab.py --port COM4 raw status
python tools\adh814e_lab.py --port COM4 raw set 0x000400 --hold-ms 3000 --yes
python tools\adh814e_lab.py --port COM4 raw release
python tools\adh814e_lab.py --port COM4 raw sweep          # 只打印计划
python tools\adh814e_mapping.py                            # 24 位映射总表
```

---

## 6. 下一步唯一要做的事

**台架 20 分钟，不需要 12V、不需要接锁：**

1. 5V 逻辑供电；J5 12V 不接；两个锁具线束拔下
2. 万用表直流 20 V 档，**黑表笔接 GND，红表笔接 U9 pin2**
3. `raw set 0x000400 --hold-ms 3000 --yes`
4. 观察 **0 V → 约 4.9 V → 3 秒后自动回落**

通过即 `RAW24_BASELINE = PASS`。

**在 `BENCH_TEST_PLAN.md` 阶段 I.3 确认空闲态确实关断之前，不要接锁。**

---

## 7. 重要边界

| 项 | 状态 |
|---|---|
| 「595 空闲图案」= 物理关断？ | **UNKNOWN**（E01: Q9 空闲 VGS ≈ 2.13 V 在微导通区） |
| 锁具 `DWDC4018CR-41CM-A` 额定参数 | **UNKNOWN** |
| J5 允许输入范围 | **UNKNOWN** |
| 40 门地址表 | **无**（E09–E13 多门响应未裁决） |
| bit20/21/22 用途 | **UNKNOWN**（无任何 ULN 响应记录） |
| RP14 / N-MOS 偏置网络 | **PAUSED**（E87 决定停止反推） |

**P02 (10,2) 冲突保留未裁决**：曾打开最下面最左门并观察到绿色导线，
但候选公式解析为 5芯蓝 + 8芯橙。

---

## 8. 证据等级约定

本文档与包内所有映射表中使用的等级：

| 等级 | 含义 |
|---|---|
| `MEASURED_FULL` | 完整 24-bit 扫描，唯一响应 |
| `MEASURED_DIRECTED` | 定向单 bit 实测命中 |
| `MEASURED_CONTINUITY` | 断电通断 / 在路低阻 |
| `USER_REPORTED` | 操作员回报，无原始文件 |
| `INFERRED` | 由结构或编号推导 |
| `UNKNOWN` | 无证据 |
| `CONFLICT` | 存在冲突记录，未裁决 |

---

## 9. 机器可读映射

`tools/adh814e_mapping.py` 是映射的权威数据源，每行带 `evidence` 与
E 编号。可导出 JSON 供后续 Profile / 固件配置生成：

```powershell
python tools\adh814e_mapping.py --export build/mapping.json
```

当前覆盖度：

```
bit → 595 输出   24/24
bit → ULN 通道   21/24
bit → MOS Gate   13/24
bit → 柜体导线   13/24
物理坐标 → 柜门   0/40
```
