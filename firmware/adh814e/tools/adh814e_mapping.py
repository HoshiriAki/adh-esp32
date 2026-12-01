#!/usr/bin/env python3
"""
adh814e_mapping.py -- ADH814E V1.0 统一映射数据源（机器可读）

用途
    把散落在 Issue 评论、JSONL 记录和手工表格里的映射事实收敛到**一份**
    机器可读的数据源，供：
      * 后续 Profile / driver_map 配置生成；
      * 24 位扫描报告与差异比对；
      * 交付文档的自动生成（避免文档与数据不一致）。

数据来源与权威边界
    本文件是**派生产物**，不是新的一手证据。每一条映射都带 `evidence`
    字段，指回它依据的实验编号（E 编号）与证据等级。修改任何一条前，
    必须先有对应的新实验记录，否则只允许追加 `unknown`。

    本文件不修改固件行为。固件中的 driver_map.c / address_resolver.c
    仍是运行期权威；本文件是**报告与生成**用的数据源。

三层结构（与固件分层对应）
    1. bit_to_driver  : RAW24 bit -> 595 Q/pin -> ULN IN/OUT -> MOS Gate/Drain
    2. bit_to_wire    : RAW24 bit -> 板端连接器 -> 导线颜色 -> 柜体线束
    3. cell_to_doors  : 物理坐标 / 位组合 -> 实测柜门响应集合
"""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

# ---------------------------------------------------------------------------
# 证据等级（与任务书 §8.4 及 E81 的裁决口径一致）
# ---------------------------------------------------------------------------
EV_MEASURED_FULL = "MEASURED_FULL"          # 完整 24-bit 扫描，唯一响应
EV_MEASURED_DIRECTED = "MEASURED_DIRECTED"  # 定向单 bit 实测命中
EV_MEASURED_CONTINUITY = "MEASURED_CONTINUITY"  # 断电通断/在路低阻
EV_USER_REPORTED = "USER_REPORTED"          # 操作员口头回报，无原始文件
EV_INFERRED = "INFERRED"                    # 由结构/编号推导，未实测
EV_UNKNOWN = "UNKNOWN"                      # 无证据
EV_CONFLICT = "CONFLICT"                    # 存在冲突记录，未裁决

# 74HC595 输出脚序：QA..QH
Q_NAMES = ("QA", "QB", "QC", "QD", "QE", "QF", "QG", "QH")
Q_PINS = (15, 1, 2, 3, 4, 5, 6, 7)
CHIPS = ("U8", "U9", "U10")


def bit_location(bit: int) -> dict[str, Any]:
    """RAW24 bit -> 74HC595 芯片/输出名/物理脚。

    bit0-7=U8, 8-15=U9, 16-23=U10；位序由 E01(bit10->U9 QC pin2) 与源码
    MSB-first 移位循环交叉确认。
    """
    chip_index, q_index = divmod(bit, 8)
    return {
        "bit": bit,
        "chip": CHIPS[chip_index],
        "q": Q_NAMES[q_index],
        "pin": Q_PINS[q_index],
    }


def onehot(bit: int) -> int:
    return 1 << bit


def bits_of(mask: int) -> list[int]:
    return [b for b in range(24) if mask & (1 << b)]


def mask_text(mask: int) -> str:
    return f"0x{mask:06X}"


# ---------------------------------------------------------------------------
# 第一层：RAW24 bit -> 驱动链
#
# 每一条的字段含义：
#   bit           RAW24 位号
#   595_chip/q/pin  74HC595 输出（由 bit_location 推出，MEASURED_FULL 级）
#   uln            ULN2003A 芯片（U12/U13/U14）
#   uln_in/out     ULN 输入/输出脚
#   mos            双 MOS 器件位号
#   mos_channel    D1/D2（通道）
#   gate/source/drain  MOS 引脚
#   path           ULN OUT -> Gate 的路径性质：
#                    "resistor" = 约 8.8-9.4 kΩ（P-MOS 组，E73 D1-D6）
#                    "direct"   = 接近表笔基线（N-MOS 组，E75）
#   vgs_idle/vgs_active  实测 VGS（V），None 表示未记录数值
#   evidence      证据等级
#   source        依据的实验编号
# ---------------------------------------------------------------------------
BIT_TO_DRIVER: list[dict[str, Any]] = [
    # ---------- W8 / P-MOS 组：bit0-7 -> U8 QA-QH -> U12 -> Q4..Q7 ----------
    dict(bit=0, uln="U12", uln_in=7, uln_out=10, mos="Q4", mos_channel="D2",
         gate=4, source=3, drain="5,6", path="resistor",
         vgs_idle=None, vgs_active=None,
         evidence=EV_MEASURED_DIRECTED, source_ref="E62 (changed x2, VGS 未录)"),
    dict(bit=1, uln="U12", uln_in=6, uln_out=11, mos="Q4", mos_channel="D1",
         gate=2, source=1, drain="7,8", path="resistor",
         vgs_idle=0.0, vgs_active=-1.80,
         evidence=EV_MEASURED_DIRECTED, source_ref="E63"),
    dict(bit=2, uln="U12", uln_in=5, uln_out=12, mos="Q5", mos_channel="D2",
         gate=4, source=3, drain="5,6", path="resistor",
         vgs_idle=0.0, vgs_active=-1.80,
         evidence=EV_MEASURED_DIRECTED, source_ref="E64"),
    dict(bit=3, uln="U12", uln_in=4, uln_out=13, mos="Q5", mos_channel="D1",
         gate=2, source=1, drain="7,8", path="resistor",
         vgs_idle=0.0, vgs_active=-1.82,
         evidence=EV_MEASURED_DIRECTED, source_ref="E65"),
    dict(bit=4, uln="U12", uln_in=3, uln_out=14, mos="Q6", mos_channel="D2",
         gate=4, source=3, drain="5,6", path="resistor",
         vgs_idle=0.0, vgs_active=-1.82,
         evidence=EV_MEASURED_DIRECTED, source_ref="E66"),
    dict(bit=5, uln="U12", uln_in=2, uln_out=15, mos="Q6", mos_channel="D1",
         gate=2, source=1, drain="7,8", path="resistor",
         vgs_idle=0.0, vgs_active=-1.81,
         evidence=EV_MEASURED_FULL, source_ref="E50 (24-bit 唯一响应)"),
    dict(bit=6, uln="U12", uln_in=1, uln_out=16, mos="Q7", mos_channel="D2",
         gate=4, source=3, drain="5,6", path="resistor",
         vgs_idle=0.0, vgs_active=-1.81,
         evidence=EV_MEASURED_FULL, source_ref="E56 (24-bit 唯一响应)"),
    dict(bit=7, uln="U13", uln_in=7, uln_out=10, mos="Q7", mos_channel="D1",
         gate=2, source=1, drain="7,8", path="resistor",
         vgs_idle=0.0, vgs_active=-1.81,
         evidence=EV_MEASURED_DIRECTED, source_ref="E67"),

    # ---------- bit8/9：ULN 通道已由完整扫描确认，MOS 归属 UNKNOWN ----------
    dict(bit=8, uln="U13", uln_in=6, uln_out=11, mos=None, mos_channel=None,
         gate=None, source=None, drain=None, path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_MEASURED_FULL,
         source_ref="E21 (U13 OUT6 唯一响应)；MOS 未追"),
    dict(bit=9, uln="U13", uln_in=5, uln_out=12, mos=None, mos_channel=None,
         gate=None, source=None, drain=None, path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_MEASURED_FULL,
         source_ref="E20 (U13 OUT5 唯一响应)；MOS 未追"),

    # ---------- W5 / N-MOS 组：bit10-14 -> U9/U13/U14 -> Q9..Q11 ----------
    dict(bit=10, uln="U13", uln_in=4, uln_out=13, mos="Q9", mos_channel="D1",
         gate=4, source=3, drain="5,6", path="direct",
         vgs_idle=2.14, vgs_active=0.46,
         evidence=EV_MEASURED_FULL, source_ref="E16/E45/E75"),
    dict(bit=11, uln="U13", uln_in=3, uln_out=14, mos="Q9", mos_channel="D2",
         gate=2, source=1, drain="7,8", path="direct",
         vgs_idle=2.13, vgs_active=0.43,
         evidence=EV_MEASURED_DIRECTED, source_ref="E69 (复测)/E75"),
    dict(bit=12, uln="U13", uln_in=2, uln_out=15, mos="Q10", mos_channel="D1",
         gate=4, source=3, drain="5,6", path="direct",
         vgs_idle=2.13, vgs_active=0.64,
         evidence=EV_MEASURED_DIRECTED, source_ref="E70"),
    dict(bit=13, uln="U13", uln_in=1, uln_out=16, mos="Q10", mos_channel="D2",
         gate=2, source=1, drain="7,8", path="direct",
         vgs_idle=2.13, vgs_active=0.60,
         evidence=EV_MEASURED_DIRECTED, source_ref="E71"),
    dict(bit=14, uln="U14", uln_in=7, uln_out=10, mos="Q11", mos_channel="D1",
         gate=4, source=3, drain="5,6", path="direct",
         vgs_idle=2.14, vgs_active=0.65,
         evidence=EV_MEASURED_FULL, source_ref="E48 (24-bit 唯一响应)"),

    # ---------- bit15-19：ULN 通道映射有证据，MOS 动态未独立验证 ----------
    dict(bit=15, uln="U14", uln_in=6, uln_out=11, mos="Q11", mos_channel="D2",
         gate=2, source=1, drain="7,8", path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_USER_REPORTED,
         source_ref="E42 (单 bit changed)；MOS 动态未独立测"),
    dict(bit=16, uln="U14", uln_in=5, uln_out=12, mos="Q12", mos_channel="D1",
         gate=4, source=3, drain="5,6", path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_USER_REPORTED,
         source_ref="E42 (单 bit changed)；MOS 动态未独立测"),
    dict(bit=17, uln="U14", uln_in=4, uln_out=13, mos="Q12", mos_channel="D2",
         gate=2, source=1, drain="7,8", path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_USER_REPORTED,
         source_ref="E42 (单 bit changed)；MOS 动态未独立测"),
    dict(bit=18, uln="U14", uln_in=3, uln_out=14, mos="Q13", mos_channel="D1",
         gate=4, source=3, drain="5,6", path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_USER_REPORTED,
         source_ref="E42 (单 bit changed)；MOS 动态未独立测"),
    dict(bit=19, uln="U14", uln_in=2, uln_out=15, mos="Q13", mos_channel="D2",
         gate=2, source=1, drain="7,8", path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_USER_REPORTED,
         source_ref="E42 (24-bit 扫描 changed)；MOS 动态未独立测"),
    # ---------- bit20-22：无任何 ULN 通道响应记录 ----------
    # ---------- bit23：U14 OUT1 实测响应，但下游全部未知 ----------
    #
    # 证据：tools/channel_probe_measurements.jsonl
    #   2026-11-30 09:20:57  target=U14 OUT1  bit23 changed  idle 5.07V active 0.26V
    #   2026-11-30 09:23:26  target=U14 OUT1  bit23 changed（第二次）
    # E29 首轮扫描记录 bit23 changed / bit20 uncertain，E30 补记 bit20 复测
    # no_change，E31 双候选复测定为 bit23。三份记录一致。
    #
    # 重要边界：这证明的是 **U14 OUT1 这个 ULN 输出**对 bit23 有响应。
    # MOS 及以下（Gate/Source/Drain/物理导线）一律 UNKNOWN：
    # U14 OUT1 从未做过 Gate 侧测量，不能因为 ULN 级响应就给下游资格。
    # 也正因如此，bit23 不能计入"Gate 动态响应"统计。
    dict(bit=23, uln="U14", uln_in=1, uln_out=16, mos=None, mos_channel=None,
         gate=None, source=None, drain=None, path=None,
         vgs_idle=None, vgs_active=None,
         evidence=EV_MEASURED_DIRECTED,
         source_ref="E29/E30/E31（U14 OUT1 完整扫描 + 双候选复测）"),
]

# ---------------------------------------------------------------------------
# 未映射的位：不得按编号规律补齐。
#
# bit23 已于 v1.2.2 从本表移出并建立 U14 OUT1 的驱动链记录（见 BIT_TO_DRIVER）。
# 剩下这三位的依据：
#   bit20 -- U14 OUT1 扫描中首次 uncertain、复测 no_change（E29/E30/E41）
#   bit21 -- 无任何 ULN 通道响应记录
#   bit22 -- 无任何 ULN 通道响应记录
# ---------------------------------------------------------------------------
UNMAPPED_BITS = {
    20: "U14 OUT1 / pin16 对该 bit 记录为 no_change（E29/E30/E41）；用途未明",
    21: "无任何 ULN 通道响应记录；用途未明",
    22: "无任何 ULN 通道响应记录；用途未明",
}

# ---------------------------------------------------------------------------
# 历史预测：E31 曾提出 U14 OUT2-OUT7 -> bit22..bit17 连续递减。
# 这**不是**实测，且与 E42 记录的 bit19..bit14 存在冲突。
# 两条关系都保留，各自证据等级不同，不得静默合并或互相覆盖。
# ---------------------------------------------------------------------------
U14_ALTERNATIVE_PREDICTION = {
    "source_ref": "E31（预测，未实测）",
    "status": EV_INFERRED,
    "predicted": {
        2: 22,   # U14 OUT2 -> bit22
        3: 21,   # U14 OUT3 -> bit21
        4: 20,   # U14 OUT4 -> bit20
        5: 19,   # U14 OUT5 -> bit19
        6: 18,   # U14 OUT6 -> bit18
        7: 17,   # U14 OUT7 -> bit17
    },
    "conflicts_with": "E42（U14 OUT2->bit19, OUT3->bit18, OUT4->bit17, "
                        "OUT5->bit16, OUT6->bit15, OUT7->bit14）",
    "note": "仅 U14 OUT1 -> bit23 有实测。OUT2-OUT7 的两个候选位序互相冲突，"
            "均未达到实测级别；下一阶段应逐路做完整 24-bit 扫描裁决。",
}

# ---------------------------------------------------------------------------
# 第二层：RAW24 bit -> 板端连接器导线（13 路柜体实际使用线路）
#
# 注意：这里只记录**连续性与驱动链**已支持的对应。
# 导线颜色是 E59/E61 的线束编号体系（W8-xx / W5-xx），
# 与 E04 早期"照片可见顺序"是两套口径，不得混用。
# ---------------------------------------------------------------------------
BIT_TO_WIRE: list[dict[str, Any]] = [
    dict(bit=0, connector="W8", index=1, color="红",   mos_endpoint="Q4 Pin5",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A1"),
    dict(bit=1, connector="W8", index=2, color="黑",   mos_endpoint="Q4 Pin7",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A2"),
    dict(bit=2, connector="W8", index=3, color="灰",   mos_endpoint="Q5 Pin5",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A3"),
    dict(bit=3, connector="W8", index=4, color="黄",   mos_endpoint="Q5 Pin7",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A4"),
    dict(bit=4, connector="W8", index=5, color="绿",   mos_endpoint="Q6 Pin5",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A5"),
    dict(bit=5, connector="W8", index=6, color="橙",   mos_endpoint="Q6 Pin7/8",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E07/E61"),
    dict(bit=6, connector="W8", index=7, color="棕",   mos_endpoint="Q7 Pin5/6",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E54/E61"),
    dict(bit=7, connector="W8", index=8, color="粉",   mos_endpoint="Q7 Pin7",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A6"),
    dict(bit=10, connector="W5", index=1, color="黑白", mos_endpoint="Q9 Pin5/6",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E06/E07"),
    dict(bit=11, connector="W5", index=2, color="绿白", mos_endpoint="Q9 Pin7",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A7"),
    dict(bit=12, connector="W5", index=3, color="紫白", mos_endpoint="Q10 Pin5",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A8"),
    dict(bit=13, connector="W5", index=4, color="棕白", mos_endpoint="Q10 Pin7",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61 A9"),
    dict(bit=14, connector="W5", index=5, color="蓝白", mos_endpoint="Q11 Pin5/6",
         evidence=EV_MEASURED_CONTINUITY, source_ref="E61/E73"),
]

# bit8/9 与 bit15-23 不属于当前 13 路柜体使用线束（任务书 §四）。
CABINET_13_BITS = tuple(sorted(r["bit"] for r in BIT_TO_WIRE))
NON_CABINET_BITS = tuple(b for b in range(24) if b not in CABINET_13_BITS)

# ---------------------------------------------------------------------------
# 第三层：柜门物理寻址（10 行 x 4 列 = 40 门）
#
# 这一层目前**没有任何一对一结论**。E09-E13 的实测结果是：
#   - 同一固定轴 + 变化轴的不同组合，会重复触发同一批物理门；
#   - 部分组合一次触发多个门；
#   - 全部 FC10 命令都被控制器接受（说明命令执行了，不是映射正确）。
# 因此这里只记录"哪些组合被实测过、观察到什么"，不做坐标推断。
# ---------------------------------------------------------------------------
DOOR_MAP: list[dict[str, Any]] = [
    # E09/E10：固定 5 芯蓝，变化 8 芯
    dict(fixed="W5-05 蓝", varied="W8-05 绿", candidate_bits=[4, 12],
         doors=["10,1"], wire_observed="绿",
         evidence=EV_USER_REPORTED, source_ref="E10"),
    dict(fixed="W5-05 蓝", varied="W8-01 红", candidate_bits=[4, 8],
         doors=["10,1", "?"], wire_observed="绿,绿",
         evidence=EV_USER_REPORTED, source_ref="E10（第二个位置未记录坐标）"),
    dict(fixed="W5-05 蓝", varied="W8-02 黑", candidate_bits=[4, 9],
         doors=["7,1"], wire_observed="绿",
         evidence=EV_USER_REPORTED, source_ref="E10"),
    dict(fixed="W5-05 蓝", varied="W8-03 灰", candidate_bits=[4, 10],
         doors=["10,1", "7,1", "5,1"], wire_observed="绿 x3",
         evidence=EV_USER_REPORTED, source_ref="E10"),
    dict(fixed="W5-05 蓝", varied="W8-04 黄", candidate_bits=[4, 11],
         doors=["10,1", "7,1", "5,1"], wire_observed="绿",
         evidence=EV_USER_REPORTED, source_ref="E10"),
    dict(fixed="W5-05 蓝", varied="W8-07 棕", candidate_bits=[4, 14],
         doors=["7,1", "5,1"], wire_observed="绿",
         evidence=EV_USER_REPORTED, source_ref="E10"),
    dict(fixed="W5-05 蓝", varied="W8-08 紫", candidate_bits=[4, 15],
         doors=["7,1"], wire_observed="绿",
         evidence=EV_USER_REPORTED, source_ref="E10"),
    dict(fixed="W5-05 蓝", varied="W8-06 橙", candidate_bits=[4, 13],
         doors=["最下面最左"], wire_observed="绿",
         evidence=EV_USER_REPORTED, source_ref="E09 锚点（无原始帧）"),

    # E12：固定 8 芯绿，变化 5 芯
    dict(fixed="W8-05 绿", varied="W5-01 浅蓝灰", candidate_bits=[0, 12],
         doors=["9,1", "7,1"], wire_observed="5线棕",
         evidence=EV_USER_REPORTED, source_ref="E12"),
    dict(fixed="W8-05 绿", varied="W5-02 绿", candidate_bits=[1, 12],
         doors=["3,2", "9,2"], wire_observed="棕?不清楚",
         evidence=EV_USER_REPORTED, source_ref="E12"),
    dict(fixed="W8-05 绿", varied="W5-03 粉", candidate_bits=[2, 12],
         doors=["9,3", "7,3"], wire_observed="灰线",
         evidence=EV_USER_REPORTED, source_ref="E12"),
    dict(fixed="W8-05 绿", varied="W5-04 棕", candidate_bits=[3, 12],
         doors=["9,3", "9,4", "7,3", "1,4"], wire_observed="灰?/黄/灰?/黄",
         evidence=EV_USER_REPORTED, source_ref="E12"),
]

DOOR_MAP_STATUS = (
    "NOT_ONE_TO_ONE：E11 已由操作员确认每轮均已复位，排除了状态残留解释。"
    "同一固定轴配不同变化轴会重复触发相同物理门，部分组合一次触发多门。"
    "因此当前 P02/P03 候选坐标不能作为柜门地址表；40 个物理坐标的具体归属"
    "仍全部 UNKNOWN。"
)

# P02/P03 的未解决冲突（任务书 §七 明确要求保留）
P02_KNOWN_CONFLICT = {
    "case": "P02 (10,2) 曾打开最下面最左边柜门，观察到绿色导线",
    "candidate_resolution": "5芯蓝 + 8芯橙 -> 候选 bit 4 + 13",
    "conflict": "观察到的锁具侧线色为绿色，与候选 8 芯橙线不一致",
    "status": EV_CONFLICT,
    "source_ref": "E09/E10/E11；冲突未裁决",
    "note": "不得因该冲突静默改写线色、线号或物理坐标中的任一项。",
}


# ---------------------------------------------------------------------------
# 查询与导出
# ---------------------------------------------------------------------------
def driver_for(bit: int) -> dict[str, Any] | None:
    for row in BIT_TO_DRIVER:
        if row["bit"] == bit:
            return row
    return None


def wire_for(bit: int) -> dict[str, Any] | None:
    for row in BIT_TO_WIRE:
        if row["bit"] == bit:
            return row
    return None


def full_row(bit: int) -> dict[str, Any]:
    """把三层里关于同一个 bit 的信息合成一行，供报告使用。"""
    loc = bit_location(bit)
    drv = driver_for(bit) or {}
    wire = wire_for(bit) or {}
    return {
        "bit": bit,
        "595": f"{loc['chip']} {loc['q']}/p{loc['pin']}",
        "uln": (f"{drv['uln']} IN{drv['uln_in']}/OUT{drv['uln_out']}"
                if drv.get("uln") else "-"),
        "mos": (f"{drv['mos']} {drv['mos_channel']} G{drv['gate']}"
                if drv.get("mos") else "-"),
        "path": drv.get("path") or "-",
        "vgs": (f"{drv['vgs_idle']}->{drv['vgs_active']}V"
                if drv.get("vgs_idle") is not None else "-"),
        "wire": (f"{wire['connector']}-{wire['index']:02d} {wire['color']}"
                 if wire else "-"),
        "evidence": drv.get("evidence") or EV_UNKNOWN,
        "source": drv.get("source_ref") or "",
    }


def summary() -> dict[str, Any]:
    """当前映射的统计摘要，分层给出，避免把不同证据等级混成一个数。

    六层统计（v1.2.2 明确区分）：
      1. 595 输出位置        -- 24 位恒有，属位序事实
      2. ULN 输出响应        -- 有 ULN 输出级响应记录（含 USER_REPORTED）
      3. ULN 关联记录        -- 同上，但按证据等级拆开
      4. MOS Gate 动态       -- 必须 MOS 归属存在 + Gate 证据达 MEASURED 级
      5. 柜体线束映射        -- 13 根实际使用线路
      6. 柜门坐标响应        -- 尚无一对一结论
    """
    # 第 2/3 层：有 ULN 记录的 bit
    uln_rows = [r for r in BIT_TO_DRIVER if r.get("uln")]
    by_evidence: dict[str, int] = {}
    for r in uln_rows:
        by_evidence[r["evidence"]] = by_evidence.get(r["evidence"], 0) + 1

    # 第 4 层：Gate 动态响应 —— 必须同时满足"有 MOS 归属"且"证据达实测级"
    # bit8/9 有 ULN 证据但 MOS=UNKNOWN；bit23 有 ULN 证据但 MOS=UNKNOWN，
    # 二者都不得计入 Gate 动态。
    gate_dynamic = [
        r for r in BIT_TO_DRIVER
        if r.get("mos") and r["evidence"] in (EV_MEASURED_FULL,
                                              EV_MEASURED_DIRECTED)
    ]

    # 第 5 层：柜体线束
    wire_bits = sorted(r["bit"] for r in BIT_TO_WIRE)

    return {
        # 第 1 层
        "bits_with_595_position": 24,
        # 第 2 层
        "bits_with_uln_record": len(uln_rows),
        # 第 3 层
        "uln_record_by_evidence": by_evidence,
        # 第 4 层
        "bits_with_gate_dynamic": len(gate_dynamic),
        "gate_dynamic_bits": sorted(r["bit"] for r in gate_dynamic),
        # 第 5 层
        "bits_with_wire_mapping": len(BIT_TO_WIRE),
        "cabinet_13_bits": wire_bits,
        "non_cabinet_bits": sorted(b for b in range(24) if b not in wire_bits),
        # 第 6 层
        "door_map_entries": len(DOOR_MAP),
        "door_map_status": DOOR_MAP_STATUS,
        # 其他
        "unmapped_bits": sorted(UNMAPPED_BITS),
        "total_driver_rows": len(BIT_TO_DRIVER),
    }


def export_json(path: str | Path) -> Path:
    """导出完整数据源为 JSON，供固件配置生成或外部工具消费。"""
    out = Path(path)
    payload = {
        "schema": "adh814e.mapping.v1",
        "firmware_baseline": "0x0103",
        "authority": "derived; not primary evidence",
        "bit_to_driver": [
            dict(row, **{"595": bit_location(row["bit"])})
            for row in BIT_TO_DRIVER
        ],
        "bit_to_wire": BIT_TO_WIRE,
        "unmapped_bits": UNMAPPED_BITS,
        "cabinet_13_bits": list(CABINET_13_BITS),
        "non_cabinet_bits": list(NON_CABINET_BITS),
        "door_map": DOOR_MAP,
        "door_map_status": DOOR_MAP_STATUS,
        "p02_known_conflict": P02_KNOWN_CONFLICT,
        "summary": summary(),
    }
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(payload, ensure_ascii=False, indent=2),
                   encoding="utf-8")
    return out


def render_table(rows: list[dict[str, Any]]) -> str:
    """把 full_row() 的结果渲染成等宽文本表。"""
    header = ("bit", "595", "uln", "mos", "path", "vgs", "wire", "evidence")
    cells = [[str(r[h]) for h in header] for r in rows]
    cells.append(list(header))
    widths = [max(len(c[i]) for c in cells) for i in range(len(header))]

    lines = []
    lines.append("  ".join(h.ljust(w) for h, w in zip(header, widths)))
    lines.append("  ".join("-" * w for w in widths))
    for r in rows:
        lines.append("  ".join(str(r[h]).ljust(w)
                               for h, w in zip(header, widths)))
    return "\n".join(lines)


if __name__ == "__main__":
    import argparse

    ap = argparse.ArgumentParser(
        description="ADH814E 统一映射数据源（派生视图，不是一手证据）")
    ap.add_argument("--export", metavar="PATH",
                    help="导出 JSON 到指定路径")
    ap.add_argument("--bit", type=int, help="只显示某一个 bit")
    args = ap.parse_args()

    if args.export:
        print(f"已导出：{export_json(args.export)}")
    elif args.bit is not None:
        print(render_table([full_row(args.bit)]))
    else:
        print(render_table([full_row(b) for b in range(24)]))
        print()
        s = summary()
        print(f"1. 595 输出位置  ：{s['bits_with_595_position']}/24  （位序事实）")
        print(f"2. ULN 输出响应  ：{s['bits_with_uln_record']}/24")
        print(f"   证据分布        ：{s['uln_record_by_evidence']}")
        print(f"3. MOS Gate 动态 ：{s['bits_with_gate_dynamic']}/24  "
              f"（{s['gate_dynamic_bits']}）")
        print(f"4. 柜体线束映射  ：{s['bits_with_wire_mapping']}/24  "
              f"（{s['cabinet_13_bits']}）")
        print(f"5. 柜门坐标响应  ：{s['door_map_entries']} 条实测组合，"
              "尚无一对一结论")
        print(f"未映射的 bit     ：{s['unmapped_bits']}")
        print()
        print("注：Gate 动态只统计『有 MOS 归属且证据达实测级』的 bit。")
        print("    bit8/9/23 有 ULN 证据但 MOS 为 UNKNOWN，不计入。")
