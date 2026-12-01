# CHANGES_v1.2.2.md — 变更清单（适用 R1.1 交付包）

**基线**：v1.2.1（输入包 `ADH814E-V1.0_raw24_v1.2.1.zip`，
SHA-256 `e3d988df8d1ec3bb57785ebcaf529ff2ce7e8c4f094e2e3a60cf4e4a97d51fe1`）
**产出**：v1.2.2 / `FW_VERSION = 0x0105`（当前交付包标识 **R1.1**）

本文件只列**本轮实际改动**。RAW24 控制架构未重写，13 路柜体映射与业务极性表未修改。

---

## 1. 固件

### 1.1 `modbus_slave.c` — 配置修改互斥（核心修复）

**缺陷**（v1.2.1 实测确认）：

| 命令 | 问题 |
|---|---|
| `0x0105` PROFILE_EXECUTE | 先调 `profile_select()`，之后才在 `_do_cell()` 里碰到 RAW24 检查 → **Profile 已改，请求却返回失败** |
| `0x0106` POLARITY | 只检查 `safety_state()`；RAW24 保持期间状态机仍是 IDLE → 检查通过，**极性表被改** |
| `0x0107` CUSTOM_SET | 同上 → **CUSTOM 表被改** |

**修复**：新增 `_config_busy_exception()`，在三处**修改之前**统一检查
`out_business_locked()`，命中则返回 `MODBUS_EX_DEVICE_BUSY`。
`safety_state()` 检查保留。

```c
static uint8_t _config_busy_exception(void)
{
    if (out_business_locked())
        return MODBUS_EX_DEVICE_BUSY;
    return 0;
}
```

调用位置（均在写入之前）：
- `CMD_PROFILE_EXECUTE`：`profile_select()` 之前
- `CMD_POLARITY`：`drv_set_active_level()` 之前
- `CMD_CUSTOM_SET`：`addr_custom_set()` 之前

**效果**：被拒绝的请求不再留下任何副作用。

### 1.2 `board_config.h` — 版本

`BOARD_FW_VERSION_MINOR` 4 → **5**（`0x0105`），并补注释说明
`FW_VERSION`（保持寄存器 `0x0004`）与 `CMD_PROFILE_EXECUTE`
（命令寄存器 `0x0105`）属于不同寄存器空间。

### 1.3 `Makefile` — 补齐构建入口

**缺陷**：`SRCS` 缺 `raw24.c`。用 `make` 构建会得到 9 个未定义符号：

```
?ASlink-Warning-Undefined Global _raw24_init      referenced by module main
?ASlink-Warning-Undefined Global _raw24_tick      referenced by module main
?ASlink-Warning-Undefined Global _raw24_apply     referenced by module modbus_slave
?ASlink-Warning-Undefined Global _raw24_release   referenced by module modbus_slave
?ASlink-Warning-Undefined Global _raw24_active    referenced by module modbus_slave
?ASlink-Warning-Undefined Global _raw24_mask      referenced by module modbus_slave
?ASlink-Warning-Undefined Global _raw24_remain_ms referenced by module modbus_slave
?ASlink-Warning-Undefined Global _raw24_hold_max_ms referenced by module modbus_slave
?ASlink-Warning-Undefined Global _raw24_active    referenced by module output_engine
```

**修复**：`SRCS` 加入 `raw24.c`（位置在 `output_engine.c` 之后，
与依赖顺序一致），未重复加入。

**同时修复第二条路径**：`README.md` 里的手动编译脚本 `$FILES` 也缺 `raw24`，
已补齐。`tests/Makefile` 检查通过（本就包含）。

### 1.4 未改动

- `raw24.c/.h`：RAW24 控制逻辑完全未动
- `driver_map.c` / `address_resolver.c` / `output_engine.c`（除既有锁定谓词外）
- 13 路柜体映射、业务极性表

---

## 2. 上位机 `tools/adh814e_lab.py`

### 2.1 保持时间窗口统一

**缺陷**：`raw set` / `raw sweep` 只拒绝 `< 1`，于是 1–49 ms 会被本地放行、
再由固件以异常 `0x03` 拒绝。

**修复**：新增 `RAW24_MIN_HOLD_MS = 50` 与 `_check_hold_ms()`，
强制 `50 ≤ hold ≤ 5000`；`0` 解析为默认值。
`raw set` 默认 1000 ms，`raw sweep` 默认 **5000 ms**（给人工读表留时间）。

### 2.2 `cmd_raw_sweep` — 改为真正的 LOW/HIGH 双阶段

**缺陷**：旧实现只下发 one-hot，然后同时索取 LOW 与 HIGH 两个读数。
**LOW 状态从未被真正驱动**，填出来的低电平是凭印象写的。

**修复**：每个 bit 执行两个独立阶段：

| 阶段 | 动作 |
|---|---|
| A / LOW | 下发 `mask=0x000000` → 校验应答 → 校验状态(`active=1, mask=0`) → 操作员读 LOW → release → 校验释放 |
| B / HIGH | 下发 `1<<bit` → 校验应答 → 校验状态(`active=1, mask` 匹配) → 操作员读 HIGH → release → 校验释放 |

辅助函数：
- `_raw24_apply_and_verify()` — 下发 + 应答/CRC/异常/状态激活/掩码一致性校验
- `_raw24_release_and_verify()` — 释放 + `active` 归零校验
- `_read_and_timed()` — 读表后立刻回读 `remain_ms`，判断读数是否仍在保持窗口内

**过期识别**：保持时间由固件计时器控制，Python 等输入**不会**延长它。
若读数时 `active` 已归零，该读数标记为无效，不产生 changed/no_change 结论。

**失败处理**：以下任一情况该 bit 记为 `invalid`，不下观察结论：
请求失败、CRC 错、固件异常、状态不符、窗口过期、release 未确认、读数无效。
**release 失败立即停止扫描**，不继续切换输出图样。

### 2.3 实验记录字段

新增完整字段集，追加写入（不覆盖历史）：

```
timestamp, record_source, kind, firmware_version, raw24_bit,
low_mask, high_mask, chip, q_output, q_pin, node,
low_reading, high_reading, low_in_window, high_in_window,
low_command_hex, high_command_hex, low_response_hex, high_response_hex,
low_status, high_status, low_state, high_state,
release_status, release_ok, hold_ms, wire,
operator_result, evidence_level, raw_record_ref, operator, notes
```

`firmware_version` 在扫描开始时读取真实 `0x0004`，不写死 `None`。

### 2.4 `print_status()` — 能力显示

补上 `CAP_RAW24_HOLD`（bit10）与 `CAP_MAPPING_CHECKSUM` /
`CAP_TABLE_VERSION`；缺失 RAW24 时打印显式告警。

---

## 3. 映射数据源 `tools/adh814e_mapping.py`

### 3.1 bit23 建立驱动链记录

依据 `tools/channel_probe_measurements.jsonl` 原始记录：

| 时间 | target | bit | 结果 | 空闲 → 激活 |
|---|---|---:|---|---|
| 2026-11-30 09:20:57 | U14 OUT1 | 23 | changed | **5.07 V → 0.26 V** |
| 2026-11-30 09:23:26 | U14 OUT1 | 23 | changed | — |

（E29 首轮、E30 补记 bit20 复测、E31 双候选复测，三份记录一致。）

新增：
```python
dict(bit=23, uln="U14", uln_in=1, uln_out=16,
     mos=None, mos_channel=None, gate=None, source=None, drain=None,
     path=None, vgs_idle=None, vgs_active=None,
     evidence=EV_MEASURED_DIRECTED,
     source_ref="E29/E30/E31")
```

bit23 已从 `UNMAPPED_BITS` 移除；剩余 `[20, 21, 22]`。

### 3.2 未提升为实测的预测

新增 `U14_ALTERNATIVE_PREDICTION`，记录 E31 对 OUT2–OUT7 → bit22..17 的
**预测**（`EV_INFERRED`），并显式标注它与 E42 记录（bit19..14）冲突。
两套位序都保留，仅 OUT1 → bit23 达实测级。

### 3.3 统计改为六层

`summary()` 重写，分开输出：

1. 595 输出位置 24/24
2. ULN 输出响应 21/24
3. ULN 记录按证据等级分布（MEASURED_FULL 6 / MEASURED_DIRECTED 10 / USER_REPORTED 5）
4. MOS Gate 动态 **13/24**（须有 MOS 归属 + 实测级证据）
5. 柜体线束 13/24
6. 柜门坐标响应（12 条组合，无一对一）

**Gate 动态从 15/24 修正为 13/24**：bit8、bit9（ULN 有证据、MOS UNKNOWN）
与 bit23（U14 OUT1 有证据、MOS UNKNOWN）均不计入。

---

## 4. 测试

| 套件 | 基线 | 现在 | 新增 |
|---|---:|---:|---|
| 固件 (`tests/test_main.c`) | 749 | **777** | +28：配置互斥三命令、状态无副作用、checksum 不变、release 后恢复 |
| 上位机 (`tools/test_lab.py`) | 101 | **152** | +51：读数有效性、wire 持久化、LOW/HIGH 端到端、协议文档一致性、保持窗口边界、LOW/HIGH 双阶段端到端、读数有效性、wire 持久化、窗口过期、release 失败、记录完整性 |

**变异验证**：临时回退 `CMD_PROFILE_EXECUTE` 的守卫后，测试立即报 5 处失败
（Profile 从 1 变 2、checksum 变化），确认测试真能抓到该缺陷。

---

## 5. 文档

| 文件 | 改动 |
|---|---|
| `README.md` | 版本 v1.2.2 / 0x0105、能力位 0x079F、补齐手动编译脚本 `raw24`、寄存器空间说明、版本历史补 v1.2.1 行 |
| `PROTOCOL.md` | 版本与寄存器统一；Timer0 倒计时描述改为**每 1 ms 递减**（原写"每秒"）；RAW24 保持 50–5000 ms |
| `PACKAGE_MANIFEST.md` | 版本、HEX 哈希、映射统计 13/24 |
| `docs/TEST_REPORT.md` | 测试数 777/152；§4.3 按真实 `lab_log.txt` 重写；硬件状态统一 |
| `docs/HANDOFF.md` | 版本、哈希、测试数、映射覆盖 13/24 |
| `docs/HARDWARE_MAPPING.md` | 六层统计表；bit23 独立小节；U14 冲突表；Gate 13/24 |
| `docs/BENCH_TEST_PLAN.md` | 版本与保持窗口 |
| `docs/FIRMWARE_REVIEW.md` | 未改动（历史记录，仍标注 v1.0.1） |
| `tools/README.md` | 未改动（扫描工具说明，仍准确） |

### 5.1 硬件测试状态统一（依据 `tools/lab_log.txt`）

每行标明**证据所属固件版本**，避免把历史结果当成当前结论：

| 项目 | 状态 | 证据版本 | 依据 |
|---|---|---|---|
| `RAW24_PROTOCOL_COM4` | **PASS** | v1.2.1 (0x0104) | 原始 TX/RX 帧 |
| RAW24 定时递减 | **PASS** | v1.2.1 (0x0104) | remain 0x0BB8→0x0BA1 |
| RAW24 状态查询 / 自动到期 / release / ESTOP | **PASS** | v1.2.1 (0x0104) | 状态块回读 |
| 业务命令互斥（返回 0x06） | **PASS** | v1.2.1 (0x0104) | `01 86 06` |
| **配置互斥 `0x0105/0106/0107`** | ⚠️ **仅单元测试** | v1.2.2 (0x0105) | 未烧录，无实板证据 |
| **v1.2.2 固件烧录** | **NOT_RUN** | — | 板上仍是 0x0104 |
| U9 QC 实际电压复测 | **NOT_RUN** | — | 无任何新固件下的测量 |
| MOS Gate 动态 | **NOT_RUN** | — | 需台架 |
| 功率级 / 单锁开锁 | **BLOCKED** | — | 需限流电源与锁具参数 |

> v1.0.2 历史 E01 的 4.95 V **不**算作 v1.2.x 的电平验收。
> 全部实板证据来自 2026-12-01 上午那次 COM4 会话，属 **v1.2.1 快照**。

---

## 6. 未改动清单（刻意）

- `raw24.c` / `raw24.h` 的控制逻辑
- 13 路柜体线束映射（bit 0–7、10–14）
- 业务极性表默认值（全部高电平有效）
- `docs/FIRMWARE_REVIEW.md`、`docs/BENCH_TEST_PLAN_V1_0_1_LOGIC_SIDE.md`、
  `docs/DELIVERABLES.md`、`docs/CHANGES_ROUND2.diff`（历史文档）
- 原始 JSONL / LOG 实验记录（只读，未改写）

---

## 7. 构建产物

```
编译器    : SDCC 4.6.0 #16555 (MINGW64)
模块      : 13（含 raw24.c）
编译结果  : 0 warning / 0 error
链接      : 0 error，无未定义符号

ROM/Flash : 16 396 / 49 152 B (33.4%)
xdata     : 343 / 2 048 B (16.8%)
栈        : 223 B

HEX       : build/adh814e.hex  (46 268 bytes)
HEX SHA256: 09255B5A790DD017890B4BB3F1DEBCD9A70B11FC613EDEE65A77CFDB8BC5AE7E
可复现    : 两次独立全量构建 → 相同 SHA-256（已实测）
```

RAW24 已确认进入最终固件（`adh814e.map` 中存在
`_raw24_init/_apply/_release/_tick/_active/_mask/_remain_ms/_hold_max_ms`）。
