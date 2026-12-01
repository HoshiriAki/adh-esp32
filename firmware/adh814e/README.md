# ADH814E-V1.0 — 多 Profile 电磁锁矩阵柜控制板固件

替换原厂固件的完整、可编译、安全优先的底层固件，v1.2.2 起支持在
RS485 上切换**寻址 Profile** 并直接驱动 **RAW24 诊断掩码**，
用于逐步标定柜体真实的 40 把锁。

| 项目 | 参数 |
|---|---|
| 主控 | **STC8G2K48S4**（8051 内核，LQFP48，48 KB Flash，256 B idata + 2 KB xdata，45 I/O，4 个 UART） |
| 时钟 | 内部 IRC **24 MHz**（`FOSC = 24 000 000 Hz`） |
| 输出 | 3 颗级联 **74HC595** = 24 路，经 ULN2003A + MOS 驱动 |
| 通信 | **RS485 / UART3，9600 8N1，Modbus RTU 从机**，默认地址 `0x01`；方向由 **P4.6 软件控制** |
| 负载 | 电磁锁（瞬时大电流线圈，**严禁持续通电**） |
| 工具链 | **SDCC 4.6.0**（mcs51），`Makefile` 一键生成 `.hex` |
| 固件版本 | v1.2.2（状态寄存器 `FW_VERSION = 0x0105`） |
| Profile | P00 RAW24 / P01 LEGACY_10X10 / P02 CABINET_10X4_8X5_PAIR / P03 CABINET_10X4_8X5_COLUMN / P04 CUSTOM |

> ⚠️ **引脚更正 1**：LQFP48 的 **48 脚是 P5.2，不是 P0.5**（P0.5 在 2 脚）。
> 74HC595 的 SRCLK 实测接在 48 脚，因此固件使用 **P5.2**。
>
> ⚠️ **引脚更正 2（v1.0.1）**：板载 U2(3085A) **没有自动方向电路**。
> U2 的 `/RE` 与 `DE` 短接后由 **MCU 第 42 脚 P4.6** 经 R12 驱动，
> 方向必须由**软件**控制。
>
> ⚠️ **柜体更正（E04，2026-11-30）**：实际柜体是 **10 行 × 4 列 = 40 把锁**，
> 线束为 **8 芯 + 5 芯**两个白色连接器（8 × 5 = 40）。
> 板级 10×10 假设保留为 P01，**不删除**，但**不要**把两者当成同一件事。

---

## 0. 本版本变更（v1.2.2）

**v1.2.2 的真正增量**是三项修复，不是新增功能：

| # | 内容 | 位置 |
|---|---|---|
| 1 | **配置修改互斥**：`0x0105`/`0x0106`/`0x0107` 在 RAW24 保持期间**在修改前**拒绝 | `modbus_slave.c` |
| 2 | **RAW24 扫描工具**：真正的 LOW/HIGH 双阶段、读数有效性校验、wire 持久化 | `tools/adh814e_lab.py` |
| 3 | **映射修正**：bit23 → U14 OUT1；Gate 动态统计 15/24 → 13/24 | `tools/adh814e_mapping.py` |

### 沿革（RAW24 不是 v1.2.2 新引入的）

| 版本 | 与 RAW24 相关的内容 |
|---|---|
| v1.2.0（`0x0103`） | **引入** RAW24 掩码 + 有限保持、`0x0014`–`0x0018` 状态块、`raw` 子命令 |
| v1.2.1（`0x0104`） | 修复 `profile_capability()` 漏置 `CAP_RAW24_HOLD`（bit10） |
| **v1.2.2（`0x0105`）** | 修复配置修改互斥漏洞；重写扫描工具的双阶段与有效性判定 |

### RAW24 语义（必须准确理解）

```
mask bit n = 1  ->  595 Qn 输出高电平
mask bit n = 0  ->  595 Qn 输出低电平
```

这只描述**移位寄存器输出**，**不等于**开锁、线圈导通或 MOS 开启。
实测极性（E63–E67 / E69–E71）：

| 组 | 通道 | 空闲 VGS | 激活 VGS |
|---|---|---|---|
| P-MOS（bit0–7） | Q4–Q7 八路 | 约 0 V | 约 **−1.8 V** |
| N-MOS（bit10–14） | Q9–Q11 五路 | 约 2.13 V | 约 **0.43–0.65 V** |

所以 `bit=1` 对两组意味着**相反**的物理方向。不得跨通道推广极性。

### 与 v1.1.0 的兼容性

上电默认 P01 LEGACY_10X10，`0x0100`–`0x0105`、`0x0110`
行为与 v1.1.0 **完全一致**。RAW24 与业务 Profile **互斥**：
RAW24 保持期间业务开锁/点动/切换全部返回异常 `0x06`。

---

## 1. 安全设计（核心）

| # | 机制 | 实现位置 |
|---|---|---|
| 1 | **上电即全关断**：`main()` 第一条语句把 74HC595 `/OE` 置于禁能电平；随后写入空闲图案、锁存，才允许输出 | `main.c` / `hc595_matrix.c` |
| 2 | **硬件定时器强制脉宽**：Timer0 1 ms 中断倒计时，归零时**在中断内**先拉 `/OE` 禁能、再写空闲图案并锁存，主循环无法延长 | `timer_safety.c` |
| 3 | **脉宽硬上限 500 ms**：请求值必须在 100–500 ms，超过**直接拒绝**（异常 0x03），不做截断 | `modbus_slave.c` |
| 4 | **单锁互斥**：同一时刻只允许 1 个交点导通，期间新请求返回 `BUSY` | `timer_safety.c` / `output_engine.c` |
| 5 | **冷却保护**：每次关断后强制 200 ms 冷却 | `timer_safety.c` |
| 6 | **硬件看门狗**：内部 WDT，预分频 256（≈4.19 s @ 24 MHz），**只在主循环喂狗** | `timer_safety.c` |
| 7 | **空闲自检刷新**：空闲时每 500 ms 重写一次空闲图案 | `timer_safety.c` |
| 8 | **映射表自检**：启动时校验映射无重复/越界，否则拒绝执行任何开锁 | `matrix_map.c` / `profile.c` / `main.c` |
| 9 | **失效安全**：默认不驱动任何未测绘的引脚（LED、拨码） | `board_config.h` |
| 10 | **Profile 切换守卫**：输出活动或冷却期间拒绝切换 | `profile.c` |
| 11 | **单交点互斥不可绕过**：即使 P00 原始图案也只接受 ≤2 通道 | `output_engine.c` |

> **ESTOP 不等于物理断电**：`0x0102` 是把 595 复位到**空闲电平**并重新使能 `/OE`，
> 不是持续禁能，也不等于功率 MOS 物理关断。见 `docs/FIRMWARE_REVIEW.md` §1.7。

---

## 2. 目录结构

```
ADH814E-V1.0/
├── board_config.h       ★ 所有硬件定义集中于此（引脚/极性/映射/安全参数）
├── stc8g_regs.h            STC8G SFR / SBIT 定义（仅目标构建使用）
├── main.c                  上电安全时序 + 主循环 + 唯一的 Timer0 中断入口
├── hc595_matrix.c/.h       3×74HC595 位操作驱动、OE 时序、空闲图案
├── timer_safety.c/.h       Timer0 1 ms、脉宽限制、冷却、看门狗、空闲图案镜像
├── matrix_map.c/.h         v1.0.1 的 24 位 ↔ (行,列) 纯逻辑映射（保留）
├── profile.c/.h            Profile 管理器（选择/版本/有效性/校验值/能力）
├── address_resolver.c/.h   物理坐标 → 连接器线（P02/P03/P04 算法 + CUSTOM 表）
├── driver_map.c/.h         连接器线 → 595 bit，逐通道有效电平，空闲图案
├── output_engine.c/.h      24 位图案生成、单交点互斥、原始掩码校验
├── modbus_slave.c/.h       Modbus RTU 协议层（无硬件依赖，可主机测试）
├── modbus_crc.c/.h         CRC16/MODBUS
├── rs485_link.c/.h         UART3 + RS485 + RTU 分帧
├── board_io.c/.h           拨码地址、状态 LED（默认关闭）
├── Makefile                SDCC 构建
├── PROTOCOL.md             ★ 协议文档 + 可直接复制的 HEX 指令
├── PINOUT_TODO.md          ★ 引脚对照表 + 现场核验/标定清单
├── README.md               本文件
├── docs/
│   ├── BENCH_TEST_PLAN.md    ★ 台架测试计划（万用表挡位/表笔位置/预期读数）
│   ├── HARDWARE_MAPPING.md   ★ 三种坐标体系与映射链
│   ├── TEST_REPORT.md        ★ 本版本实测与构建证据
│   └── HANDOFF.md            ★ 交接说明
├── tests/                  主机端单元测试（gcc）
└── build/                  构建产物（adh814e.hex 等）
```

---

## 3. 编译

### 3.1 Linux / WSL / macOS

```bash
# 需要 SDCC >= 4.0
sudo apt install sdcc make        # Debian/Ubuntu
make                              # -> build/adh814e.hex
```

### 3.2 Windows

SDCC 官方 Windows 包是安装程序，装好后把 `bin` 目录传给 make：

```powershell
make SDCC_BIN="C:/SDCC/bin"
```

若本机没有 GNU make，可直接用 SDCC 逐文件编译（等价于 Makefile 内容）：

```powershell
$SDCC = "C:\Program Files\SDCC\bin\sdcc.exe"
$FILES = "main","hc595_matrix","timer_safety","matrix_map","profile",
         "address_resolver","driver_map","output_engine","raw24",
         "modbus_crc","modbus_slave","rs485_link","board_io"
$CFLAGS = "-mmcs51","--model-small","--stack-auto",
          "--iram-size","256","--xram-size","2048","--code-size","49152",
          "--std-c99","--opt-code-speed"
New-Item -ItemType Directory -Force build | Out-Null
foreach ($f in $FILES) { & $SDCC $CFLAGS -c -o "build/$f.rel" "$f.c" }
$RELS = $FILES | ForEach-Object { "build/$_.rel" }
& $SDCC "-mmcs51" "--model-small" "--stack-auto" "--iram-size" "256" `
        "--xram-size" "2048" "--code-size" "49152" `
        -o "build/adh814e.ihx" @RELS
& "C:\Program Files\SDCC\bin\packihx.exe" "build/adh814e.ihx" > "build/adh814e.hex"
```

### 3.3 构建参数要点

| 参数 | 值 | 原因 |
|---|---|---|
| `--iram-size` | 256 | STC8G 有 256 B 内部 RAM |
| `--xram-size` | 2048 | STC8G2K48S4 有 **2 KB** 内部扩展 RAM |
| `--code-size` | 49152 | 48 KB Flash |
| `--model-small` | — | 变量默认放内部 RAM；较大的缓冲区显式声明为 `__xdata` |
| `--stack-auto` | — | **v1.1.0 新增**。内部 DSEG 只有 128 B，v1.0.1 已用满 124 B；多 Profile 模块的参数块放不下，改为栈分配。实测栈从 140 B 增至 223 B。详见 `Makefile` 注释与 `docs/TEST_REPORT.md` |

**当前占用（v1.2.2 实测）**：

| 区域 | 用量 | 上限 |
|---|---|---|
| ROM / Flash | **16 396 B** | 49 152 B（33.4%） |
| xdata | **343 B** | 2 048 B（16.8%） |
| 内部 RAM (DSEG) | 113 B | 128 B |
| 栈 | **223 B** 可用 | — |

### 3.4 主机单元测试

```bash
make -C tests run
```

覆盖 CRC16 全部文档示例、24 位映射、全部功能码与异常路径、
**Profile 选择/校验/40 格遍历/极性/单交点互斥/CUSTOM 冲突**，
以及 **RS485 方向控制回归断言**（**777 项检查**）。

上位机测试：

```bash
python tools/test_lab.py -v      # 152 项
```

---

## 4. RS485 方向控制时序（v1.0.1 修复核心）

### 4.1 硬件事实（实测）

```
MCU P4.6 (第42脚) ──[ R12 1kΩ ]──┬── U2 pin3 DE
                                  └── U2 pin2 /RE      (两脚在板上短接，0.3Ω)
```

- `P4.6 = 1` → `DE=1, /RE=1` → **发送**（驱动器开，接收器关）
- `P4.6 = 0` → `DE=0, /RE=0` → **接收**
- U2 VCC = 5 V，U2 DI 空闲 = 5 V（TXD3 空闲高，正常）

**原故障**：固件沿用「自动方向」假设，从不拉高 P4.6，实测 DE 恒为 0.01 V
→ 3085 驱动器永远关闭 → RS485 侧一个字节都发不出去。

### 4.2 发送时序

```
① 拉高 P4.6                      —— 占用总线
② 逐字节写 S3BUF，等每字节 S3TI    —— 正常发送
③ 末字节 S3TI 后再延时 ~264 µs    —— 补完停止位（关键！）
④ 拉低 P4.6                      —— 交还总线给接收器
```

### 4.3 为什么第 ③ 步不能省

STC8G 数据手册 §13.4.1：`S3TI` 在**停止位开始时**置位，此刻停止位仍在线上。
立即拉低 DE 会截断停止位，主机收到 framing error 通常整帧丢弃。

### 4.4 尾延时的取值边界

| 约束 | 数值 |
|---|---|
| 下界：必须 > 1 个位时间 | 104.2 µs |
| **实际实现** | **264 µs**（30 × 211 机器周期 @ 24 MHz） |
| 上界：必须 < t3.5 | 3.65 ms |

### 4.5 P4.6 的复用冲突检查

| 潜在冲突 | 结论 |
|---|---|
| UART2 备用引脚（`P_SW2.S2_S = 1` → RxD2 = P4.6） | 固件**显式清零** `P_SW2.S2_S`，UART2 从未使能 → 无冲突 |
| 74HC595 引脚 | 在 P0.2/P0.3/P0.4/P5.2 → 不冲突 |
| P4.6 其他复用功能 | LQFP48 第 42 脚为纯 GPIO → 无冲突 |

---

## 5. 烧录（STC-ISP）

1. 用 USB-TTL 接 **UART1：P3.0(RxD) / P3.1(TxD)**。
2. STC-ISP 选择型号 `STC8G2K48S4`，**IRC 频率必须选 24 MHz**。
3. 打开 `build/adh814e.hex`，勾选「每次下载前重新调入文件」。
4. 冷启动上电下载。

---

## 6. 快速联调

```text
查询完整状态（20 个寄存器）: 01 03 00 00 00 14 45 C5
查询 v1.0.1 兼容块（16 个） : 01 03 00 00 00 10 44 06
选择 P02 Profile            : 01 06 01 04 00 02 48 36
P02 下开 (1,1)              : 01 06 01 01 01 01 19 A6
点动 bit 10（200ms）        : 01 06 01 03 00 0A F8 31
ESTOP（595 复位至空闲图案）  : 01 06 01 02 00 01 E8 36
```

完整报文、应答格式、异常码见 **[`PROTOCOL.md`](PROTOCOL.md)**。

---

## 7. 首次上电检查顺序

1. **不通锁具、不接 12V**，只上 5V 逻辑供电。
2. 测量 595 输出与队列驱动节点，记录**空闲基线**。
   注意：595 空闲图案 ≠ MOSFET 物理关断（见 §9）。
3. 用点动命令逐 bit 标定 24 位 → 行/列 映射。
4. 用 `profile select` + `cell` 逐格确认柜体寻址。
5. 把标定结果写进 `board_config.h` 或 `CMD_CUSTOM_SET`，**下一轮**再决定是否重新编译烧录。
6. 只有在极性、关断状态、功率供电路径全部确认后，才讨论接锁具。

**完整步骤见 [`docs/BENCH_TEST_PLAN.md`](docs/BENCH_TEST_PLAN.md)。**

---

## 8. TTL 与 RS485 的接线规则（重要）

TTL 与 RS485 **共用同一个 UART3**：

```
MCU RXD3 (P0.0/Pin43) ←──┬── TTL 转接器 TXD（主动驱动输出）
                          └── U2(3085A) RO（也主动驱动）
```

| 场景 | TTL TXD/RXD | TTL 5V/GND | RS485 A/B |
|---|---|---|---|
| 用 RS485 通信（本轮默认） | **物理断开** | 保持连接 | 连接 |
| 用 TTL 通信 | 连接 | 保持连接 | **物理断开** |

**任何时候只允许一条数据路径参与发送。**

---

## 9. 版本编号说明

| 编号体系 | 值 | 出现位置 |
|---|---|---|
| **固件制品发布标签** | `v1.2.2` | README、docs、zip 文件名 |
| **FW_VERSION 寄存器** | `0x0105` | 固件宏 `BOARD_FW_VERSION`，Modbus 寄存器 `0x0004` |

寄存器值 = `(主版本 << 8) | 次版本` = `(1 << 8) | 5` = `0x0105`。

> **不要混淆寄存器空间**：`FW_VERSION` 位于**保持寄存器 `0x0004`**（FC03 读）；
> `CMD_PROFILE_EXECUTE` 位于**命令寄存器 `0x0105`**（FC10 写）。
> 两者数字恰好相同，但属于不同的寄存器空间，互不冲突。

| 版本 | 内容 |
|---|---|
| v1.0.1（`0x0101`） | RS485 软件方向控制（P4.6） |
| v1.1.0（`0x0102`） | 多 Profile 寻址、输出图案引擎、逐通道极性、CUSTOM 表 |
| v1.2.0（`0x0103`） | RAW24 掩码诊断模式、映射数据源。**已知缺陷：能力位漏置 bit10** |
| v1.2.1（`0x0104`） | **修复**：`profile_capability()` 补上 `CAP_RAW24_HOLD`（bit10） |
| **v1.2.2（`0x0105`）** | **修复**：配置修改互斥漏洞（FC10 execute/polarity/custom 在 RAW24 期间会先改状态再报错） |

---

## 10. 尚未测绘、需现场确认的项

见 **[`PINOUT_TODO.md`](PINOUT_TODO.md)** §4 与 **[`docs/HARDWARE_MAPPING.md`](docs/HARDWARE_MAPPING.md)**：

- 拨码开关 S1 的引脚与有效电平（当前地址硬编码 `0x01`）
- 状态 LED 的引脚与极性（当前**不驱动任何 LED 引脚**）
- 24 位输出 → 行/列 的实际对应关系（P01 为默认假设，未标定）
- **8 芯 / 5 芯连接器每根线对应的 595 bit**（P02/P03 均为候选，未标定）
- **每个通道的驱动极性**（只有 bit 10 有实测）

### 三个仍然 UNKNOWN 的硬件事实

| 项目 | 状态 | 见 |
|---|---|---|
| RP14 内部拓扑 / 公共端 / 连接电源轨 | **UNKNOWN** | `docs/FIRMWARE_REVIEW.md` §2.5 |
| P-MOS（9958）型号/封装/引脚/极性 | **UNKNOWN** | `docs/FIRMWARE_REVIEW.md` §2.7 |
| 「595 空闲图案」是否等于 MOSFET 物理关断 | **UNKNOWN** | `docs/FIRMWARE_REVIEW.md` §1.7、§2.2 |

---

## 11. 实验工具

`tools/adh814e_lab.py` 是 PC 端实验与标定工具（Python + pyserial）。

```powershell
python tools\adh814e_lab.py ports
python tools\adh814e_lab.py --port COMx ping
python tools\adh814e_lab.py --port COMx status
python tools\adh814e_lab.py --port COMx off

# Profile / 标定命令（v1.1.0 引入）
python tools\adh814e_lab.py --port COMx profile list
python tools\adh814e_lab.py --port COMx profile show P02
python tools\adh814e_lab.py --port COMx profile select P02
python tools\adh814e_lab.py --port COMx profile status
python tools\adh814e_lab.py --port COMx cell 1 1
python tools\adh814e_lab.py --port COMx calibrate --profile P02
python tools\adh814e_lab.py record --kind cell --row 1 --col 1 --result open
python tools\adh814e_lab.py report
python tools\adh814e_lab.py compare P02 P03

# RAW24 诊断模式（v1.2.0 引入；v1.2.2 修复其配置互斥漏洞）
python tools\adh814e_lab.py --port COMx raw status
python tools\adh814e_lab.py --port COMx raw set 0x000401 --hold-ms 1000
python tools\adh814e_lab.py --port COMx raw release
python tools\adh814e_lab.py --port COMx raw sweep            # 只打印计划
python tools\adh814e_lab.py --port COMx raw sweep --yes --measure

# 映射数据源（v1.2.0 引入；离线，不需要串口）
python tools\adh814e_mapping.py                              # 24 位总表
python tools\adh814e_mapping.py --bit 10
python tools\adh814e_mapping.py --export build/mapping.json
```

完整用法见 **[`docs/HANDOFF.md`](docs/HANDOFF.md)** §4
与 **[`docs/HARDWARE_MAPPING.md`](docs/HARDWARE_MAPPING.md)**。
