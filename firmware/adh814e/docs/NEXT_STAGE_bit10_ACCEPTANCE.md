# NEXT_STAGE_bit10_ACCEPTANCE.md — v1.2.2 台架验收说明（bit10 → U9 QC）

**适用固件**：v1.2.2 / `FW_VERSION = 0x0105`
**目的**：这是 v1.2.2 完成后**第一个**必须做的物理测试。
**本轮不执行**，只准备文件与判定标准。

---

## 0. 这一步在验证什么

RAW24 的命令、状态机、定时与**业务命令互斥**已经在实板（v1.2.1, COM4）上验证通过。

**但必须区分证据等级：**

| 项目 | 证据 |
|---|---|
| RAW24 与业务命令互斥（cell/jog/profile 返回 `0x06`） | ✅ v1.2.1 实板实测（`01 86 06`） |
| **v1.2.2 新增的配置互斥**（`0x0105`/`0x0106`/`0x0107`） | ⚠️ **仅固件单元测试证据**，尚未实板验证 |
| **v1.2.2 固件本身**（`0x0105`） | ⚠️ **尚未烧录**，板上仍是 v1.2.1（`0x0104`） |
| 595 引脚实际电平 | ❌ 从未验证 —— 本测试的目的 |
但**没有任何测量证明 595 引脚上真的出现了预期电平**。

本测试只回答一个问题：

> RAW24 `mask=0x000400` 能否让 **U9 Pin 2 (QC)** 从低电平变成约 4.9 V？

这是 E01 的历史锚点（v1.0.2 时测得 0 → 4.95 V），也是后续 24 位扫描的基准。

---

## 1. 安全条件（缺一不可）

| 条件 | 要求 |
|---|---|
| J5 12V | **不接** |
| W8 / W5 锁具线束 | **从板端拔下** |
| 供电 | 仅 5V 逻辑（J11 / TTL 5V） |
| 负载 | **无任何锁具** |
| 串口 | COM4（RS485），9600 8N1，地址 1 |
| 万用表 | 直流 **20 V** 档（手动量程，不用自动量程、不用蜂鸣档） |
| 黑表笔（COM） | 接 **GND** |
| 红表笔（VΩ） | 接 **U9 Pin 2** |

> 不知道 U9 是哪一个？E01 已验证：bit10 → U9 Pin2 / QC。
> 若不确定板子位置，先用 `raw set 0x000400` 加 `raw release` 各试一次，
> 看哪个引脚随命令变化（但这样就不是本测试的规范流程，只作为找点辅助）。

---

## 2. 执行步骤

### 2.1 前置检查

```powershell
python tools\adh814e_lab.py --port COM4 status
```

期望：

```
FW_VERSION  : 0x0105
能力        : ..., RAW24掩码保持
```

如果 `FW_VERSION` 不是 `0x0105`，先确认烧录的是 v1.2.2 的 HEX
（`09255B5A…`）。

```powershell
python tools\adh814e_lab.py --port COM4 raw status
```

期望 `RAW24 激活 : 否`、`当前掩码 : 0x000000`。

### 2.2 步骤 1 — 记录低电平

```powershell
python tools\adh814e_lab.py --port COM4 raw set 0x000000 --hold-ms 5000 --yes
```

在 5 秒窗口内读 U9 Pin2 对 GND 的电压，记下读数。

> `mask=0x000000` 是**主动把 595 全部输出拉低**的诊断图样。
> 它**不是** release，也**不代表物理关断**。

窗口到期后固件自动释放。

### 2.3 步骤 2 — 记录高电平

```powershell
python tools\adh814e_lab.py --port COM4 raw set 0x000400 --hold-ms 5000 --yes
```

在 5 秒窗口内读同一测点，记下读数。

### 2.4 步骤 3 — 等待自动到期

保持 5 秒，不做任何操作。然后：

```powershell
python tools\adh814e_lab.py --port COM4 raw status
```

期望 `RAW24 激活 : 否`。这验证固件计时器确实自动释放。

### 2.5 步骤 4 — 手动 release 复测

```powershell
python tools\adh814e_lab.py --port COM4 raw set 0x000400 --hold-ms 5000 --yes
python tools\adh814e_lab.py --port COM4 raw release
```

发完 `set` 后立刻 `release`，观察电压回落过程。

> ⚠️ **release 后的电压以实测为准，不预先规定为 0 V。**
> 因为"595 空闲图案 = 物理关断"仍是 UNKNOWN（见 §4）。

### 2.6 步骤 5 — 对照历史锚点

把本次高电平读数与 E01 的 **约 4.95 V** 对比。
若差异超过约 0.3 V，记录差异并**保留两次原始数据**，不要判为故障。

---

## 3. 记录格式

```powershell
python tools\adh814e_lab.py record --kind static `
    --node "U9 pin2 QC (bit10 RAW24)" --value 4.90 --unit V `
    --supply "5V逻辑/12V断开/W8W5线束拔下" `
    --probe "黑接GND / 红接U9 pin2" `
    --note "v1.2.2 RAW24 锚点验收 step2 HIGH mask=0x000400 hold=5000"
```

低电平、release 后电压各记一条。

---

## 4. 判定标准

| 观察 | 结论 |
|---|---|
| LOW ≈ 0 V，HIGH ≈ 4.9 V（±0.3 V） | ✅ `RAW24_BASELINE_PASS` |
| LOW 与 HIGH 相同，均约 0 V | 595 未收到数据 → 检查是否选错 Profile/引脚；报告固件问题 |
| LOW 与 HIGH 相同，均约 4.9 V | 输出未随掩码变化 → 报告固件问题 |
| 保持超过 5 秒仍不回落 | Timer0 未运行 → 停止，报告固件问题 |
| `raw release` 后不回落 | 释放路径未执行 → 停止，报告固件问题 |
| 读数随表笔位置漂移 | 测点不对 → 重新确认 U9 Pin2 |

**通过后**：`RAW24_BASELINE = PASS`，才允许进入下一步 24 位逐位扫描
（`raw sweep`）。

---

## 5. 重要边界

### 5.1 本测试不证明的事

- 不证明 MOS 功率级可用
- 不证明空闲图案等于物理关断
- 不证明锁具能动作
- 不证明 40 个柜门坐标

### 5.2 `CAP_IDLE_VERIFIED` 仍为 0

E01 测到 Q9 空闲 VGS ≈ **2.13 V**（N-MOS 微导通区）。
这意味着"595 全零"**很可能不等于所有 MOS 关断**。

**在 `BENCH_TEST_PLAN.md` 阶段 I.3 完成空闲态关断确认之前，不要接锁。**

### 5.3 本轮明确不做

- ❌ 完整 24 位扫描（要等 bit10 锚点通过）
- ❌ 接入 12V
- ❌ 连接锁具负载
- ❌ 40 格柜门标定

---

## 6. 通过之后的下一步

1. `raw sweep --bits 0-23 --yes --measure`（LOW/HIGH 双阶段逐位）
2. 对照 `docs/HARDWARE_MAPPING.md` 第 1 层表，确认每个 bit 落在预期 ULN 通道
3. 补测 bit20/21/22（当前完全无记录）与 U14 OUT3–OUT7 的完整 24-bit 扫描
   —— 用于裁决 E42 与 E31 的位序冲突
4. 之后才进入功率级（阶段 I.3 / I.4）
