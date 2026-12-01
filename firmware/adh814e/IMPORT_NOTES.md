# firmware/adh814e — ADH814E V1.0 柜锁控制板固件

工作区导入说明（2026-12-01）。

---

## 1. 这是什么

STC8G2K48S4 柜锁控制板的完整固件工程：源码、协议、上位机工具、
测试、构建产物与硬件映射数据。

**当前版本**：v1.2.2 / `FW_VERSION = 0x0105`
**交付包标识**：R1.1

| 产物 | 值 |
|---|---|
| HEX | `build/adh814e.hex`（46 268 B） |
| HEX SHA-256 | `09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E` |
| 编译 | SDCC 4.6.0，13 模块，0 warning / 0 error，可复现 |
| 内存 | ROM 16 396 / 49 152 B（33.4%）；xdata 343 / 2 048 B（16.8%）；栈 223 B |
| 固件测试 | 777 checks / 0 failure |
| 上位机测试 | 152 tests / 0 failure |

### 可复现性（已实测）

2026-12-01 从本目录的源码树，用 SDCC 4.6.0 + 本 README 第 4 节的命令
重新编译，产物与交付 HEX **逐字节一致**：

```
rebuilt : 09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E  46268 B
shipped : 09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E  46268 B
HEX MATCH: YES
```

也就是说：**树里的源码 = 板子上那一版固件的源码**，不存在源码与 HEX 不一致的情况。
任何人都可以按第 4 节重跑并比对 SHA-256。

### 交付包对照

| 项 | 值 |
|---|---|
| 交付包 | `ADH814E-V1.0_raw24_v1.2.2-R1.1.zip`（1 922 678 B，101 个文件） |
| 交付包 SHA-256 | `95C26642B8ED9A53C6F60CB07D714E0DB95114D9BF56E4C0EF08DEF08E448931` |
| 与本草稿树的关系 | 本目录是交付包源码部分的镜像；交付包多出 21 项运行日志与构建中间产物 |

交付包本体**不入库**：它包含 `tools/lab_log.txt` 等串口运行日志，
与仓库根 README 的公开边界约定冲突。需要时用上面的 SHA-256 核对本地包。

**本目录相对交付包的唯一内容差异**（为了公开发布而做的脱敏，只有这一处）：

| 文件 | 交付包 | 本仓库 |
|---|---|---|
| `docs/TEST_REPORT.md` 第 21 行 | `Windows（C:\Users\…\ADH814E-V1.0）` | `Windows（工程目录 ADH814E-V1.0\；本机绝对路径已脱敏）` |

只是把本机绝对路径换成相对表述，执行环境的事实没有改变。
`PACKAGE_MANIFEST.md` 只登记 HEX 的 SHA-256，不登记文档哈希，因此不受影响。

---

## 2. 从哪个工程导入

源工作区：本地 `ADH814E-V1.0/`（非 Git 仓库）。
本次导入保持其相对路径不变，仅把整个工程移到 `firmware/adh814e/` 下。

**未导入的内容**（见仓库根 README 的公开边界约定）：

| 内容 | 原因 |
|---|---|
| `tools/lab_log.txt` | 串口运行日志，本地运行记录 |
| `tools/channel_probe*.log` | 同上（共 15 个） |
| `.rp_main.asm` / `.lst` / `.sym` | 反汇编/列表调试产物，可由源码重新生成 |
| `*.rel` / `*.lst` / `*.sym` / `*.map` / `*.mem` / `*.ihx` | 构建中间产物，可由源码重新生成（`*.hex` 保留） |

`.gitignore` 已覆盖上述规则。

---

## 3. 目录

```
firmware/adh814e/
├── board_config.h        ★ 硬件定义、引脚、极性、安全参数、版本
├── stc8g_regs.h          STC8G SFR / SBIT
├── main.c                上电安全时序 + 主循环 + 唯一 Timer0 中断
├── hc595_matrix.c/.h     3×74HC595 驱动、/OE 时序
├── timer_safety.c/.h     1 ms tick、脉宽限制、冷却、看门狗
├── raw24.c/.h            RAW24 掩码 + 有限保持 + 释放
├── matrix_map.c/.h       v1.0.1 的 24 位 ↔ (行,列)
├── profile.c/.h          Profile 管理器
├── address_resolver.c/.h 物理坐标 → 连接器线
├── driver_map.c/.h       连接器线 → 595 bit + 逐通道极性
├── output_engine.c/.h    24 位图案、单交点互斥
├── modbus_slave.c/.h     Modbus RTU 协议层
├── modbus_crc.c/.h       CRC16/MODBUS
├── rs485_link.c/.h       UART3 + RS485 + RTU 分帧
├── board_io.c/.h         拨码、LED（默认关闭）
├── Makefile              SDCC 构建
├── PROTOCOL.md           协议与可复制 HEX 帧
├── PINOUT_TODO.md        引脚核验清单
├── build/                adh814e.hex + mapping.json
├── docs/                 交接、映射、测试报告、台架计划
├── tests/                固件主机单元测试
└── tools/                上位机工具 + 原始 JSONL 测量记录
```

---

## 4. 构建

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

> **必须带 `--stack-auto`**：不加会因内部 RAM 溢出而链接失败。

**烧录**：STC-ISP，型号 `STC8G2K48S4`，IRC 频率选 **24 MHz**，冷启动下载。

---

## 5. 测试

```bash
# 固件（需 gcc；Windows 上用 WSL）
make -C tests clean run        # 777 checks

# 上位机（需 pyserial 3.5）
python tools/test_lab.py       # 152 tests
```

---

## 6. 硬件验收状态（必须准确理解）

| 项目 | 状态 |
|---|---|
| v1.2.2 烧录 | ✅ 已烧录（2026-12-01 17:45，`FW_VERSION = 0x0105`） |
| RAW24 协议层 | ✅ PASS（COM4 实板） |
| 配置互斥 `0x0105/0106/0107` | ✅ PASS（v1.2.2 实板，拒绝且无副作用） |
| **595 引脚实际电平** | ❌ **NOT_RUN** |
| MOS Gate 动态 | ❌ NOT_RUN |
| 功率级 / 单锁开锁 | ❌ BLOCKED |
| 40 门坐标映射 | ❌ 0/40 一对一 |

**编译通过、单元测试通过、协议层 PASS 都不等于电平或功率验收。**

`CAP_IDLE_VERIFIED` 刻意保持 0：E01 观察到 Q9 空闲 VGS ≈ 2.13 V 处于
N-MOS 微导通区，因此「595 全零 = 物理关断」**尚未成立**。

---

## 7. 下一步

`docs/NEXT_STAGE_bit10_ACCEPTANCE.md`：bit10 → U9 QC / Pin2 电平校准。

- 仅 5V 逻辑供电；**J5 12V 不接**；W8/W5 锁具线束**拔下**
- 万用表直流 20 V，黑表笔 GND，红表笔 **U9 Pin2**
- `raw set 0x000000 --hold-ms 5000 --yes` 记 LOW
- `raw set 0x000400 --hold-ms 5000 --yes` 记 HIGH（预期约 4.9 V）

通过后才允许 24 位逐位扫描；在 `BENCH_TEST_PLAN.md` 阶段 I.3
确认空闲态确实关断之前，不要接锁。

---

## 8. 权威边界

- 本目录是**工程事实**的载体，不是产品规范或 Canonical。
- `tools/adh814e_mapping.py` 与 `docs/HARDWARE_MAPPING.md` 是映射的
  权威数据源，每条都带证据等级与 E 编号。
- 13 路物理线束映射有连续性与动态响应支持；
  **40 门业务坐标尚未标定**。
- RAW24 是**实验诊断**接口，不等于业务开门接口。
- 历史文档（`FIRMWARE_REVIEW.md`、`DELIVERABLES.md`、
  `BENCH_TEST_PLAN_V1_0_1_LOGIC_SIDE.md`、`CHANGES_ROUND2.diff`）
  保留原样，属 v1.0.1 时期记录。
