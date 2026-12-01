#!/usr/bin/env python3
"""
adh814e_lab.py -- ADH814E V1.0 多 Profile 行列矩阵实验与标定工具

用途
    在"仅 5V 逻辑供电、12V 不接、锁具不接"的裸板上，逐 bit / 双 bit 驱动
    74HC595，并支持 v1.1.0 引入的多寻址 Profile 体系：
      * 通过 RS485 读取/切换寻址 Profile
      * 按物理坐标 (行, 列) 驱动一个候选交点
      * 逐格记录实测结果，生成 40 格标定矩阵报告
      * 对比不同 Profile 的解析差异

设计原则
    * 只使用固件已经实现的 Modbus 功能码（0x03 / 0x06 / 0x10）
    * 不硬编码任何行列映射；映射由固件的 Profile 表决定，
      工具只负责选择、下发和记录
    * 每次点动仍是固件强制的固定脉宽，工具无法延长
    * 所有操作写入带时间戳的日志，所有标定写入追加式 JSONL
    * 默认不做连续 40 格扫描：必须显式加 --yes 才执行批量动作

用法
    python adh814e_lab.py ports                    # 列出串口
    python adh814e_lab.py --port COMx ping         # 连通性检查
    python adh814e_lab.py --port COMx status       # 读设备状态
    python adh814e_lab.py --port COMx off          # ESTOP，595 复位为空闲图案

    python adh814e_lab.py --port COMx profile list
    python adh814e_lab.py --port COMx profile show P02
    python adh814e_lab.py --port COMx profile select P02
    python adh814e_lab.py --port COMx profile status

    python adh814e_lab.py --port COMx cell 1 1
    python adh814e_lab.py --port COMx cell 1 2 --profile P03

    python adh814e_lab.py --port COMx bit 10
    python adh814e_lab.py --port COMx bits 0 10
    python adh814e_lab.py --port COMx scan
    python adh814e_lab.py --port COMx repeat 10 --count 20

    python adh814e_lab.py record --cell 1 1 --observed 1 1 --result open
    python adh814e_lab.py report
    python adh814e_lab.py compare P02 P03

作者备注：本工具不会、也无法让硬件进入功率级测试状态。
"""

import argparse
import json
import os
import sys
import time
from datetime import datetime

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    sys.stderr.write(
        "缺少 pyserial。请先安装：\n"
        "    python -m pip install pyserial\n"
    )
    sys.exit(2)


# ---------------------------------------------------------------------------
# Modbus RTU 基础（与固件 modbus_crc.c 同算法：poly 0xA001, init 0xFFFF）
# ---------------------------------------------------------------------------

def crc16_modbus(data: bytes) -> int:
    """CRC16/MODBUS。返回 16 位值；上线上低字节先发。"""
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            if crc & 1:
                crc = (crc >> 1) ^ 0xA001
            else:
                crc >>= 1
    return crc


def build_frame(body: bytes) -> bytes:
    """在 PDU 后追加 CRC（低字节先），返回完整帧。"""
    c = crc16_modbus(body)
    return body + bytes([c & 0xFF, (c >> 8) & 0xFF])


def verify_frame(frame: bytes) -> bool:
    """校验整帧（含末尾 2 字节 CRC）。"""
    if len(frame) < 4:
        return False
    body, tail = frame[:-2], frame[-2:]
    c = crc16_modbus(body)
    return tail[0] == (c & 0xFF) and tail[1] == ((c >> 8) & 0xFF)


# ---------------------------------------------------------------------------
# 固件寄存器地址（与 modbus_slave.h 一致）
# ---------------------------------------------------------------------------

REG_STATUS         = 0x0000
REG_LAST_RESULT    = 0x0001
REG_REMAIN_MS      = 0x0002
REG_SLAVE_ADDR     = 0x0003
REG_FW_VERSION     = 0x0004
REG_MODEL_CODE     = 0x0005
REG_ROWS           = 0x0006
REG_COLS           = 0x0007
REG_PULSE_MAX      = 0x0008
REG_PULSE_DEFAULT  = 0x0009
REG_COOLDOWN_MS    = 0x000A
REG_UPTIME_S       = 0x000B
REG_MAP_VALID      = 0x000C
REG_PROFILE_ID     = 0x000D
REG_PROFILE_VERSION = 0x000E
REG_PROFILE_VALID  = 0x000F
REG_CAPABILITY     = 0x0010
REG_PROFILE_ROWS   = 0x0011
REG_PROFILE_COLS   = 0x0012
REG_PROFILE_CHECKSUM = 0x0013

REG_READ_LEGACY    = 13   # v1.0.1 工具读取的寄存器数量
REG_READ_FULL      = 20   # v1.1.0 完整状态块

# ---- v1.2.0 RAW24 诊断块（0x0014..0x0018）----
REG_RAW_ACTIVE       = 0x0014
REG_RAW_MASK_HI      = 0x0015
REG_RAW_MASK_LO      = 0x0016
REG_RAW_REMAIN_MS    = 0x0017
REG_RAW_HOLD_MAX_MS  = 0x0018
REG_READ_RAW24       = 25   # 0x0000..0x0018

CMD_CELL           = 0x0100
CMD_ROWCOL         = 0x0101
CMD_ESTOP          = 0x0102
CMD_JOG            = 0x0103
CMD_PROFILE_SELECT = 0x0104
CMD_PROFILE_EXECUTE = 0x0105
CMD_POLARITY       = 0x0106
CMD_CUSTOM_SET     = 0x0107
CMD_RAW_PATTERN    = 0x0108
CMD_RAW24_APPLY    = 0x0109
CMD_RAW24_RELEASE  = 0x010A
CMD_PULSE_DEFAULT  = 0x0110

# REG_CAPABILITY 位定义（与 modbus_slave.h 一致）
CAP_PROFILE_SELECT   = 0x0001
CAP_PROFILE_INFO     = 0x0002
CAP_CELL_COMMAND     = 0x0004
CAP_CUSTOM_TABLE     = 0x0008
CAP_POLARITY_CONFIG  = 0x0010
CAP_IDLE_VERIFIED    = 0x0020
CAP_MEASURED_PROFILE = 0x0040
CAP_RAW_PATTERN      = 0x0080
CAP_MAPPING_CHECKSUM = 0x0100
CAP_TABLE_VERSION    = 0x0200
CAP_RAW24_HOLD       = 0x0400

STATE_NAMES = {0: "IDLE(空闲)", 1: "UNLOCKING(输出中)", 2: "COOLING(冷却)"}
RESULT_NAMES = {
    0: "NONE(上电后未动作)", 1: "OK(成功)", 2: "BUSY(忙)",
    3: "RANGE(越界)", 4: "PULSE(脉宽非法)", 5: "MAP(映射非法)",
    6: "ABORTED(被急停中断)",
}
EXCEPTION_NAMES = {
    0x01: "非法功能码", 0x02: "非法寄存器地址", 0x03: "非法数据值",
    0x04: "设备故障", 0x06: "设备忙",
}

# ---------------------------------------------------------------------------
# Profile 元数据（与固件 profile.c 一致）
# ---------------------------------------------------------------------------

PROFILE_NAMES = {
    0: "RAW24",
    1: "LEGACY_10X10",
    2: "CABINET_10X4_8X5_PAIR",
    3: "CABINET_10X4_8X5_COLUMN",
    4: "CUSTOM",
}
PROFILE_IDS = {v: k for k, v in PROFILE_NAMES.items()}

PROFILE_DESC = {
    0: "原始 24 位调试：一条伪行、24 个原始 595 bit，无柜体含义",
    1: "保留 v1.0.1 的 10x10 板级假设（行=bit0-9，列=bit10-19）",
    2: "10x4 物理布局，每两个物理行构成一个 8 位置单元（5 组 x 8）",
    3: "10x4 物理布局的列优先排列，用于与 P02 对比",
    4: "运行期可编程的 10x4 映射表（RAM，掉电丢失）",
}

# 固件侧证据等级（与 profile.h 一致）
EVIDENCE_NAMES = {
    0: "NONE(无证据)",
    1: "INFERRED(由柜体线束推断)",
    2: "PARTIAL(至少一个实测端点)",
    3: "VERIFIED(全部实测)",
}

# 连接器编号（与 address_resolver.h 一致）
CONN_8PIN = 0
CONN_5PIN = 1
CONN_NAMES = {CONN_8PIN: "8芯", CONN_5PIN: "5芯"}

# 8 芯 / 5 芯连接器的导线颜色（E04 照片顺序，不是厂家 pin 号）
CONN8_WIRE_COLORS = ["红", "黑", "灰", "黄", "绿", "橙", "棕", "紫"]
CONN5_WIRE_COLORS = ["浅蓝灰", "绿", "粉", "棕", "蓝"]


def profile_label(pid: int) -> str:
    return PROFILE_NAMES.get(pid, f"UNKNOWN({pid})")


def profile_id_from_text(text: str):
    """接受 'P02' / '2' / 'CABINET_10X4_8X5_PAIR' 三种写法。"""
    if text is None:
        return None
    t = text.strip()
    if not t:
        return None
    if t.upper() in PROFILE_IDS:
        return PROFILE_IDS[t.upper()]
    if t.upper().startswith("P") and t[1:].isdigit():
        return int(t[1:])
    if t.isdigit():
        return int(t)
    return None


# ---------------------------------------------------------------------------
# 工具侧镜像的候选映射（用于 `profile show` 的解释与报告）
# 注意：这只是对固件算法的镜像，不是第二份权威定义。
# 实际驱动完全由固件决定；镜像仅用于在本机解释结果。
# ---------------------------------------------------------------------------

def resolve_p02(row: int, col: int):
    """group = (row-1)/2 ; position = ((row-1)%2)*4 + col-1"""
    group = (row - 1) // 2
    position = ((row - 1) % 2) * 4 + (col - 1)
    return (CONN_5PIN, group), (CONN_8PIN, position)


def resolve_p03(row: int, col: int):
    """group = (row-1)%5 ; position = ((row-1)/5)*4 + col-1"""
    group = (row - 1) % 5
    position = ((row - 1) // 5) * 4 + (col - 1)
    return (CONN_5PIN, group), (CONN_8PIN, position)


def resolve_legacy(row: int, col: int):
    """行 n -> bit(n-1) ; 列 n -> bit(9+n)。

    返回的是 0 基的"板级列索引"，由 slot_to_bit 再翻译成 595 bit；
    不要在返回值里预先加 9，否则会被 BOARD_COL_BIT 查表查空。
    """
    return ("BOARD_ROW", row - 1), ("BOARD_COL", col - 1)


def resolve_raw(row: int, col: int):
    return ("RAW", col - 1), None


PROFILE_RESOLVERS = {
    0: resolve_raw,
    1: resolve_legacy,
    2: resolve_p02,
    3: resolve_p03,
}

# 连接器线号 -> 595 bit（与固件 driver_map.c 的候选表一致）
CONN5_BIT = {i: i for i in range(5)}          # 0..4
CONN8_BIT = {i: i + 8 for i in range(8)}      # 8..15
BOARD_ROW_BIT = {i: i for i in range(10)}     # 0..9
BOARD_COL_BIT = {i: i + 10 for i in range(10)}  # 10..19


def slot_to_bit(slot):
    """把 resolver 返回的一个轴翻译成 595 bit。"""
    if slot is None:
        return None
    kind, line = slot
    if kind == "RAW":
        return line
    if kind == "BOARD_ROW":
        return BOARD_ROW_BIT.get(line)
    if kind == "BOARD_COL":
        return BOARD_COL_BIT.get(line)
    if kind == CONN_5PIN:
        return CONN5_BIT.get(line)
    if kind == CONN_8PIN:
        return CONN8_BIT.get(line)
    return None


# 轴类型标签 -> 是否"连接器"轴。CONN_5PIN / CONN_8PIN 恰好是 1 / 0，
# 而 RAW / BOARD_ROW / BOARD_COL 是字符串，所以必须显式判断，
# 不能用 `kind == CONN_5PIN` 直接比较（1 == True 会误匹配）。
_CONNECTOR_KINDS = (CONN_5PIN, CONN_8PIN)


def _is_connector_axis(kind) -> bool:
    return isinstance(kind, int) and kind in _CONNECTOR_KINDS


def resolve_cell(profile_id: int, row: int, col: int):
    """
    返回 (slot_a, slot_b, bit_a, bit_b, pattern)。
    仅用于本机解释与报告；CUSTOM 无法镜像，返回 None。
    """
    fn = PROFILE_RESOLVERS.get(profile_id)
    if fn is None:
        return None
    slot_a, slot_b = fn(row, col)
    bit_a = slot_to_bit(slot_a)
    bit_b = slot_to_bit(slot_b)
    pattern = 0
    for b in (bit_a, bit_b):
        if b is not None:
            pattern |= (1 << b)
    return slot_a, slot_b, bit_a, bit_b, pattern


def slot_text(slot) -> str:
    if slot is None:
        return "-"
    kind, line = slot
    if kind == "RAW":
        return f"raw bit{line}"
    if kind == "BOARD_ROW":
        return f"板行{line + 1}(bit{line})"
    if kind == "BOARD_COL":
        return f"板列{line + 1}(bit{9 + line})"
    if not _is_connector_axis(kind):
        return f"未知轴({kind},{line})"
    colors = CONN8_WIRE_COLORS if kind == CONN_8PIN else CONN5_WIRE_COLORS
    wire = colors[line] if 0 <= line < len(colors) else "?"
    return f"{CONN_NAMES[kind]}线{line}({wire})"


def pattern_text(pattern: int) -> str:
    return f"0x{pattern:06X}"


def pattern_bits(pattern: int) -> str:
    bits = [str(b) for b in range(24) if pattern & (1 << b)]
    return ",".join(bits) if bits else "-"


# ---------------------------------------------------------------------------
# 日志
# ---------------------------------------------------------------------------

class LabLog:
    """带时间戳的实验日志：同时写屏幕和文件。"""

    def __init__(self, path: str):
        self.path = path
        self._fh = open(path, "a", encoding="utf-8")
        if os.path.getsize(path) == 0:
            self._fh.write("# ADH814E lab log\n")
            self._fh.write("# format: ISO8601 | level | message\n")
            self._fh.flush()

    def _stamp(self) -> str:
        return datetime.now().astimezone().isoformat(timespec="milliseconds")

    def line(self, level: str, msg: str, echo: bool = True):
        text = f"{self._stamp()} | {level:<5} | {msg}"
        self._fh.write(text + "\n")
        self._fh.flush()
        if echo:
            print(text)

    def info(self, msg: str):
        self.line("INFO", msg)

    def tx(self, msg: str):
        self.line("TX", msg)

    def rx(self, msg: str):
        self.line("RX", msg)

    def warn(self, msg: str):
        self.line("WARN", msg)

    def error(self, msg: str):
        self.line("ERROR", msg)

    def close(self):
        self._fh.close()


def hexs(data: bytes) -> str:
    return " ".join(f"{b:02X}" for b in data)


# ---------------------------------------------------------------------------
# 设备
# ---------------------------------------------------------------------------

class Device:
    def __init__(self, port: str, baud: int, addr: int, timeout: float,
                 log: LabLog):
        self.addr = addr
        self.log = log
        self.ser = serial.Serial(
            port=port, baudrate=baud, bytesize=8, parity="N", stopbits=1,
            timeout=timeout,
        )
        # 丢掉上电/插拔时残留的字节
        self.ser.reset_input_buffer()
        self.log.info(f"串口已打开 {port} @ {baud} 8N1, 从机地址 {addr}")

    def close(self):
        if self.ser.is_open:
            self.ser.close()
            self.log.info("串口已关闭")

    # -- 底层收发 -------------------------------------------------------
    def _read_exact(self, n: int, deadline: float) -> bytes:
        buf = b""
        while len(buf) < n and time.monotonic() < deadline:
            chunk = self.ser.read(n - len(buf))
            if chunk:
                buf += chunk
        return buf

    def transact(self, body: bytes, expect_min: int = 5) -> bytes:
        """
        发送一帧并读取应答。
        Modbus RTU 已知应答长度用字节数判定；异常帧固定 5 字节。
        返回原始应答（可能为空）。
        """
        frame = build_frame(body)
        self.ser.reset_input_buffer()
        self.log.tx(hexs(frame))
        self.ser.write(frame)
        self.ser.flush()

        deadline = time.monotonic() + 1.0
        head = self._read_exact(2, deadline)
        if len(head) < 2:
            self.log.rx("(无应答)")
            return b""

        # 异常帧：功能码 bit7 置位，总长固定 5
        if head[1] & 0x80:
            rest = self._read_exact(3, deadline)
            rsp = head + rest
        else:
            # 正常帧：读够总长
            if head[1] == 0x03:
                bc = self._read_exact(1, deadline)
                if len(bc) < 1:
                    return head
                total = 3 + bc[0] + 2
                rsp = head + bc + self._read_exact(total - 3, deadline)
            elif head[1] in (0x06, 0x10):
                rsp = head + self._read_exact(6, deadline)
            else:
                rsp = head + self._read_exact(max(0, expect_min - 2), deadline)

        self.log.rx(hexs(rsp))
        return rsp

    # -- 协议操作 -------------------------------------------------------
    def read_regs(self, start: int, count: int):
        """功能码 0x03。返回寄存器列表，失败返回 None。"""
        body = bytes([self.addr, 0x03,
                      (start >> 8) & 0xFF, start & 0xFF,
                      (count >> 8) & 0xFF, count & 0xFF])
        rsp = self.transact(body)
        if not verify_frame(rsp):
            self.log.error("应答 CRC 校验失败或长度不足")
            return None
        if rsp[1] & 0x80:
            self.log.error(f"设备返回异常 0x{rsp[2]:02X} "
                           f"({EXCEPTION_NAMES.get(rsp[2], '未知')})")
            return None
        if rsp[1] != 0x03:
            self.log.error(f"意外的功能码 0x{rsp[1]:02X}")
            return None
        bc = rsp[2]
        if bc != count * 2:
            self.log.error(f"字节数不符：期望 {count * 2}，收到 {bc}")
            return None
        vals = []
        for i in range(count):
            hi = rsp[3 + i * 2]
            lo = rsp[4 + i * 2]
            vals.append((hi << 8) | lo)
        return vals

    def write_reg(self, reg: int, value: int) -> bool:
        """功能码 0x06。成功返回 True。"""
        body = bytes([self.addr, 0x06,
                      (reg >> 8) & 0xFF, reg & 0xFF,
                      (value >> 8) & 0xFF, value & 0xFF])
        rsp = self.transact(body)
        if not verify_frame(rsp):
            self.log.error("应答 CRC 校验失败或长度不足")
            return False
        if rsp[1] & 0x80:
            self.log.error(f"设备返回异常 0x{rsp[2]:02X} "
                           f"({EXCEPTION_NAMES.get(rsp[2], '未知')})")
            return False
        return True

    def write_regs(self, reg: int, values) -> bool:
        """功能码 0x10。成功返回 True。"""
        qty = len(values)
        payload = b"".join(bytes([(v >> 8) & 0xFF, v & 0xFF]) for v in values)
        body = bytes([self.addr, 0x10,
                      (reg >> 8) & 0xFF, reg & 0xFF,
                      (qty >> 8) & 0xFF, qty & 0xFF,
                      qty * 2]) + payload
        rsp = self.transact(body)
        if not verify_frame(rsp):
            self.log.error("应答 CRC 校验失败或长度不足")
            return False
        if rsp[1] & 0x80:
            self.log.error(f"设备返回异常 0x{rsp[2]:02X} "
                           f"({EXCEPTION_NAMES.get(rsp[2], '未知')})")
            return False
        return True

    # -- 便捷查询 -------------------------------------------------------
    def read_status_full(self):
        """读完整的 v1.1.0 状态块（20 个寄存器）。"""
        return self.read_regs(0x0000, REG_READ_FULL)

    def read_profile_id(self):
        v = self.read_regs(REG_PROFILE_ID, 1)
        return v[0] if v else None

    def has_profile_support(self) -> bool:
        """用 REG_CAPABILITY 判断固件是否实现了 profile 扩展。

        不能靠"读 REG_PROFILE_ID 得到 0"来判断：旧固件把 0x000D..0x000F
        当作保留位读回 0，而 0 恰好是合法 profile id（RAW24）。
        """
        v = self.read_regs(REG_CAPABILITY, 1)
        if not v:
            return False
        return (v[0] & CAP_PROFILE_SELECT) != 0

    def read_raw24_probe(self):
        """一次读回 RAW24 判定所需的两项：CAPABILITY 与 FW_VERSION。

        分成两次事务会让任何按顺序应答的测试桩失配，也让实板多跑一次往返。
        """
        cap = self.read_regs(REG_CAPABILITY, 1)
        if not cap:
            return None
        ver = self.read_regs(REG_FW_VERSION, 1)
        return cap[0], (ver[0] if ver else None)

    def raw24_support_state(self, probe=None) -> str:
        """返回 'ok' / 'capability_bug' / 'unsupported' / 'unreadable'。"""
        if probe is None:
            probe = self.read_raw24_probe()
        if probe is None:
            return "unreadable"
        cap, ver = probe
        if cap & CAP_RAW24_HOLD:
            return "ok"
        if ver == 0x0103:
            return "capability_bug"
        return "unsupported"

    def has_raw24_support(self) -> bool:
        """判断固件是否可实际使用 RAW24 掩码+保持模式。

        判据顺序（不是单纯看能力位）：
          1. CAP_RAW24_HOLD 置位            -> 支持（正常路径）
          2. 未置位但 FW_VERSION == 0x0103  -> 支持，但标记为"能力位漏置"
             这是 v1.2.0 的已知缺陷：命令与状态寄存器都在、实测可用，
             只是 profile_capability() 忘了置 bit10。v1.2.1 (0x0104) 已修。
          3. 其他（版本 < 0x0103 或 >= 0x0104 仍缺位） -> 不支持

        第 2 条是**受控例外**，不是放宽检查：它绑定了确切的版本号，
        会把缺陷状态回显给操作员，且版本一变就自动失效。
        """
        return self.raw24_support_state() in ("ok", "capability_bug")

    def describe_raw24_support(self) -> str:
        """给出可直接贴进排查记录的 RAW24 可用性说明。"""
        probe = self.read_raw24_probe()
        if probe is None:
            return "无法读取 CAPABILITY / FW_VERSION"
        cap_v, ver_v = probe
        state = self.raw24_support_state(probe)
        lines = [
            f"FW_VERSION   : 0x{ver_v:04X}" if ver_v is not None
            else "FW_VERSION   : (读取失败)",
            f"CAPABILITY   : 0x{cap_v:04X}",
            f"RAW24 bit10  : {'SET' if cap_v & CAP_RAW24_HOLD else 'NOT SET (0x0400)'}",
        ]
        if state == "capability_bug":
            lines.append(
                "诊断：固件是 v1.2.0 (0x0103)，RAW24 功能已实测可用，"
                "但能力位 bit10 漏置。上位机按受控例外放行。"
                "重烧 v1.2.1 (0x0104) 可消除该告警。"
            )
        elif state == "unsupported":
            lines.append(
                "诊断：固件未声明且版本不支持 RAW24。"
                "需要 v1.2.0 (0x0103) 或更新固件。"
            )
        return "\n".join(lines)


# ---------------------------------------------------------------------------
# 配置与候选映射
# ---------------------------------------------------------------------------

DEFAULT_CONFIG = {
    "serial": {
        "port": "COM5",
        "baud": 9600,
        "addr": 1,
        "timeout": 0.4,
        "path_note": "TTL 或 RS485，二选一；由 port 决定，同一时刻只用一个"
    },
    "jog_pulse_ms": 200,
    "profiles": {
        "fw-default": {
            "note": "v1.0.1 固件 board_config.h 假设，未标定",
            "rows": list(range(0, 10)),
            "cols": list(range(10, 20)),
        },
        "chip-split": {
            "note": "按 74HC595 芯片边界切分 (U8/U9/U10)",
            "rows": [0, 1, 2, 3, 4, 5, 6, 7, 8, 9],
            "cols": [10, 11, 12, 13, 14, 15, 16, 17, 18, 19],
        },
        "twelve-twelve": {
            "note": "假定两片间留 2 位间隔",
            "rows": list(range(0, 10)),
            "cols": list(range(12, 22)),
        },
        "custom": {
            "note": "把实测标定结果填到这里",
            "rows": [],
            "cols": [],
        },
    },
}


def load_config(path: str) -> dict:
    if not os.path.exists(path):
        with open(path, "w", encoding="utf-8") as f:
            json.dump(DEFAULT_CONFIG, f, ensure_ascii=False, indent=2)
        print(f"已生成默认配置：{path}")
        return DEFAULT_CONFIG
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


# ---------------------------------------------------------------------------
# 显示帮助
# ---------------------------------------------------------------------------

Q_NAMES = ["QA", "QB", "QC", "QD", "QE", "QF", "QG", "QH"]
Q_PINS = [15, 1, 2, 3, 4, 5, 6, 7]


def bit_location(bit: int):
    """bit -> (芯片名, 输出名, 74HC595 脚号)。

    bit 0-7 = U8, 8-15 = U9, 16-23 = U10。
    E01 实测 bit10 -> U9 pin2 / QC 已证实此映射。
    """
    chip_idx = bit // 8
    q = bit % 8
    chip = ["U8", "U9", "U10"][chip_idx]
    return chip, Q_NAMES[q], Q_PINS[q]


def print_status(vals):
    if vals is None:
        print("读取失败")
        return

    # 兼容 v1.0.1 的 13 寄存器与 v1.1.0 的 20 寄存器两种长度
    if len(vals) >= REG_READ_FULL:
        (status, last, remain, addr, ver, model, rows, cols,
         pmax, pdef, cool, uptime, mvalid,
         pid, pver, pvalid, cap, prows, pcols, pcksum) = vals[:20]
        has_profile = True
    else:
        (status, last, remain, addr, ver, model, rows, cols,
         pmax, pdef, cool, uptime, mvalid) = vals[:13]
        pid = pver = pvalid = cap = prows = pcols = pcksum = None
        has_profile = False

    state = status & 0x3
    print("─" * 66)
    print(f"  状态        : {state} {STATE_NAMES.get(state, '?')}")
    print(f"  上次结果    : {last} {RESULT_NAMES.get(last, '?')}")
    print(f"  剩余毫秒    : {remain}")
    print(f"  从机地址    : 0x{addr:02X}")
    # FW_VERSION 是两字节寄存器：高字节主版本、低字节次版本。
    # 它与发布制品标签（v1.1.0）是两套编号体系，不能互相换算，
    # 所以这里只如实显示寄存器编码，不派生任何发布标签。
    print(f"  FW_VERSION  : 0x{ver:04X}"
          f"  (寄存器编码: 主 {ver >> 8} / 次 {ver & 0xFF})")
    print(f"  型号代码    : 0x{model:04X}")
    print(f"  板级行 x 列 : {rows} x {cols}   (v1.0.1 兼容字段)")
    print(f"  脉宽上限    : {pmax} ms")
    print(f"  默认脉宽    : {pdef} ms")
    print(f"  冷却时间    : {cool} ms")
    print(f"  上电秒数    : {uptime}")
    print(f"  映射表合法  : {'是' if mvalid else '否'}")

    if has_profile:
        print("  " + "─" * 62)
        print(f"  当前 Profile: {pid} {profile_label(pid)}")
        print(f"  Profile 说明: {PROFILE_DESC.get(pid, '?')}")
        print(f"  表版本      : {pver}")
        print(f"  Profile 有效: {'是' if pvalid else '否'}")
        print(f"  物理行 x 列 : {prows} x {pcols}")
        print(f"  映射校验值  : 0x{pcksum:04X}")
        caps = []
        for bit, name in [
            (CAP_PROFILE_SELECT, "profile选择"),
            (CAP_PROFILE_INFO, "profile查询"),
            (CAP_CELL_COMMAND, "坐标命令"),
            (CAP_CUSTOM_TABLE, "CUSTOM表"),
            (CAP_POLARITY_CONFIG, "极性配置"),
            (CAP_IDLE_VERIFIED, "空闲态已实测"),
            (CAP_MEASURED_PROFILE, "映射已实测"),
            (CAP_RAW_PATTERN, "原始图案"),
            (CAP_MAPPING_CHECKSUM, "映射校验值"),
            (CAP_TABLE_VERSION, "表版本"),
            (CAP_RAW24_HOLD, "RAW24掩码保持"),
        ]:
            if cap & bit:
                caps.append(name)
        print(f"  能力        : {', '.join(caps) if caps else '无'}")
        # 单独提示 RAW24：它是本轮的核心能力，缺失时必须显眼，
        # 而不是混在一长串能力名里被忽略。
        if not (cap & CAP_RAW24_HOLD):
            print("    [WARN] 未声明 RAW24 (bit10)；raw 子命令将不可用")
        if not (cap & CAP_IDLE_VERIFIED):
            print("    [WARN] 固件未声明『595 空闲图案 = 物理关断』已实测")
    else:
        print("  " + "─" * 62)
        print("  Profile 扩展: 未检测到（旧固件，或读取失败）")

    if status & 0x04:
        print("  [WARN] 本次上电为看门狗复位")
    if status & 0x08:
        print("  [WARN] 当前正在输出")
    print("─" * 58)


# ---------------------------------------------------------------------------
# 实验记录（追加式 JSONL）
# ---------------------------------------------------------------------------

RESULT_TOKENS = (
    "open",        # 目标门打开
    "not_open",    # 目标门未打开
    "wrong_open",  # 打开了别的门
    "no_response", # 设备无应答
    "unknown",     # 无法判断
)


def _now():
    return datetime.now().astimezone().isoformat(timespec="seconds")


def append_record(path: str, rec: dict):
    with open(path, "a", encoding="utf-8") as f:
        f.write(json.dumps(rec, ensure_ascii=False) + "\n")


def load_records(path: str):
    if not os.path.exists(path):
        return []
    out = []
    with open(path, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line:
                out.append(json.loads(line))
    return out


def _records_path(args) -> str:
    """Return the records file path from either the CLI or a test namespace.

    The v1.0.1 tool called this option --measurements; v1.1.0 renamed it to
    --records because it now holds calibration observations as well as
    multimeter readings.  Accept both so old invocations and the existing test
    helpers keep working.
    """
    path = getattr(args, "records", None)
    if path:
        return path
    return getattr(args, "measurements", "tools/measurements.jsonl")


# ---------------------------------------------------------------------------
# 命令实现
# ---------------------------------------------------------------------------

def cmd_ports(_args, _cfg):
    found = list(list_ports.comports())
    if not found:
        print("未发现任何串口。请确认 USB 转接器已插好、驱动已安装。")
        return
    print(f"发现 {len(found)} 个串口：")
    for p in found:
        print(f"  {p.device:<10} {p.description}")
    print()
    print("TTL 转接器与 USB-RS485 转接器会各自出现一个串口。")
    print("两个都插着时，必须用 --port 明确指定本次使用哪一个。")


def cmd_ping(args, cfg):
    dev = args.device
    v = dev.read_regs(REG_SLAVE_ADDR, 1)
    if v is None:
        print("✗ 无有效应答。检查：供电、TX/RX 是否交叉、波特率、从机地址。")
        return 1
    print(f"✓ 通信正常，从机地址 0x{v[0]:02X}")
    return 0


def cmd_status(args, cfg):
    dev = args.device
    v = dev.read_regs(0x0000, REG_READ_FULL)
    if v is None:
        # 旧固件只有 13 个可读寄存器
        v = dev.read_regs(0x0000, REG_READ_LEGACY)
    print_status(v)
    return 0 if v is not None else 1


def cmd_off(args, cfg):
    """
    发送 Modbus ESTOP (寄存器 0x0102)。

    这做什么：
      * 立即把 74HC595 的 /OE 拉高（短暂禁能）
      * 移入并锁存该 Profile 的空闲图案
      * 因为固件 BOARD_595_OE_IDLE_ACTIVE = 1，随后重新使能 595 输出
      * 结果：595 输出保持在**空闲电平**上，输出使能是**打开**的

    这不做什么：
      * 不保持 /OE 持续禁能
      * 不保证下游 MOSFET 物理关断
      * 不能替代断电或物理断开负载
    """
    dev = args.device
    ok = dev.write_reg(CMD_ESTOP, 1)
    if ok:
        print("✓ 已发送 ESTOP，595 输出已复位至空闲图案")
        print()
        print("  实际状态：/OE 重新使能，595 的 24 路输出均为各通道空闲电平。")
        print("  这不是持续禁能，也不代表功率 MOS 已物理关断。")
        print("  物理关断状态尚未验证 —— 见 docs/FIRMWARE_REVIEW.md §2。")
    return 0 if ok else 1


def cmd_bit(args, cfg):
    dev = args.device
    bit = args.bit
    if not 0 <= bit <= 23:
        print("bit 必须在 0..23")
        return 2
    chip, qname, qpin = bit_location(bit)
    print(f"点动 bit {bit} → {chip} {qname} (74HC595 第 {qpin} 脚)，"
          f"脉宽 {cfg.get('jog_pulse_ms', 200)} ms")
    ok = dev.write_reg(CMD_JOG, bit)
    if ok:
        print("✓ 已执行。固件会在 200 ms 后由 Timer0 中断自动把 24 位")
        print("  全部清零并重新使能 /OE —— 最终状态同样是『595 输出全零』，")
        print("  不是持续禁能。之后进入 200 ms 冷却。")
        if args.settle:
            time.sleep(args.settle)
            v = dev.read_regs(REG_STATUS, 1)
            if v:
                print(f"  恢复后状态：{v[0] & 0x3} "
                      f"{STATE_NAMES.get(v[0] & 0x3, '?')}")
    return 0 if ok else 1


def cmd_bits(args, cfg):
    dev = args.device
    a, b = args.bit_a, args.bit_b
    for x in (a, b):
        if not 0 <= x <= 23:
            print("bit 必须在 0..23")
            return 2
    ca, qa, pa = bit_location(a)
    cb, qb, pb = bit_location(b)
    print(f"双 bit 点动：bit {a} ({ca} {qa}, 脚 {pa}) + "
          f"bit {b} ({cb} {qb}, 脚 {pb})")
    print(f"脉宽 {cfg.get('jog_pulse_ms', 200)} ms")
    ok = dev.write_regs(CMD_JOG, [a, b])
    if ok:
        print("✓ 已执行。这是验证『行列联合选择』的入口：")
        print("  比较单 bit 与双 bit 时各 MOSFET 栅极的状态差异。")
    return 0 if ok else 1


def cmd_scan(args, cfg):
    """
    逐 bit 扫描：依次对 lo..hi 每个 bit 发一次 jog。

    注意这**不是**本轮的第一步动态实验。手册（BENCH_TEST_PLAN 阶段 G）
    要求先完成单通道映射，才允许逐步扩展到这里。
    """
    dev = args.device
    lo = args.start
    hi = args.end

    if not args.yes:
        print(f"即将依次点动 bit {lo}..{hi}（共 {hi - lo + 1} 次）。")
        print("前提（缺一不可）：")
        print("  · J5 的 12V 未接")
        print("  · 锁具与任何外部功率负载未接")
        print("  · 已完成阶段 C~F 的静态基线、RP14、MOS 响应与 bit10 锚点复测")
        print()
        answer = input("确认继续？输入 yes 继续，其他任意键取消：").strip().lower()
        if answer != "yes":
            print("已取消。")
            return 1

    print(f"逐 bit 扫描 {lo}..{hi}，每 bit 200 ms + 200 ms 冷却")
    print()
    print(f"{'bit':>4} {'芯片':>4} {'输出':>4} {'595脚':>5}  结果")
    print("-" * 46)
    for bit in range(lo, hi + 1):
        chip, qname, qpin = bit_location(bit)
        ok = dev.write_reg(CMD_JOG, bit)
        # 200ms 脉冲 + 200ms 冷却 + 余量
        time.sleep(0.46)
        print(f"{bit:>4} {chip:>4} {qname:>4} {qpin:>5}  {'OK' if ok else 'FAIL'}")
    print("-" * 46)
    print("扫描结束后设备回到 IDLE，595 输出保持空闲图案。")
    return 0


def cmd_repeat(args, cfg):
    """
    重复触发同一个 bit，便于用示波器或万用表反复观察。

    这不是"延长通电时间"：每次仍然是固件强制的 200 ms 脉冲，
    只是按固定间隔重复，让仪器有多次捕捉机会。
    """
    dev = args.device
    bit = args.bit
    count = args.count
    if not 0 <= bit <= 23:
        print("bit 必须在 0..23")
        return 2
    if count < 1 or count > 100:
        print("count 必须在 1..100")
        return 2

    chip, qname, qpin = bit_location(bit)
    # 200ms 脉冲 + 200ms 冷却 = 400ms，留 60ms 余量
    interval = 0.46
    total = interval * count

    print(f"重复点动 bit {bit} ({chip} {qname}, 74HC595 第 {qpin} 脚)")
    print(f"  次数 {count}，每次 200 ms 脉冲，间隔 ~{interval:.2f} s")
    print(f"  预计总时长 {total:.1f} s")
    print(f"  触发于 {datetime.now().strftime('%H:%M:%S')}，开始计数…")
    print()

    ok_count = 0
    for i in range(count):
        if dev.write_reg(CMD_JOG, bit):
            ok_count += 1
        time.sleep(interval)

    print()
    print(f"完成：{ok_count}/{count} 次成功")
    if ok_count != count:
        print("  有失败，检查是否时序过紧（冷却未结束会返回 BUSY）")
    return 0 if ok_count == count else 1


# ---------------------------------------------------------------------------
# profile list / show / select / status
# ---------------------------------------------------------------------------

def cmd_profile_list(args, cfg):
    dev = getattr(args, "device", None)

    active = None
    pver = None
    if dev is not None:
        if dev.has_profile_support():
            v = dev.read_regs(REG_PROFILE_ID, 1)
            active = v[0] if v else None
            v2 = dev.read_regs(REG_PROFILE_VERSION, 1)
            pver = v2[0] if v2 else None
        else:
            print("[WARN] 该设备未声明 profile 支持（REG_CAPABILITY 无 profile 位）")
            print("  下面列出的是工具已知的 profile 定义，不代表固件实现了它们。")
            print()

    print("Profile 定义：")
    print(f"  {'ID':<4} {'名称':<24} {'物理':<8} 说明")
    print("  " + "-" * 78)
    for pid in sorted(PROFILE_NAMES):
        name = PROFILE_NAMES[pid]
        dims = "1 x 24" if pid == 0 else ("10 x 10" if pid == 1 else "10 x 4")
        mark = " ←当前" if active == pid else ""
        print(f"  P{pid:02d}  {name:<24} {dims:<8} {PROFILE_DESC[pid]}{mark}")
    if pver is not None:
        print()
        print(f"  固件 Profile 表版本：{pver}")
    print()
    print("  [WARN] 全部为实验 Profile，没有任何一个代表已验证的硬件映射。")
    return 0


def cmd_profile_show(args, cfg):
    pid = profile_id_from_text(args.name)
    if pid is None:
        print(f"无法识别的 profile：{args.name}")
        print("可用：" + ", ".join(f"P{k:02d}" for k in sorted(PROFILE_NAMES)))
        return 2

    print(f"Profile P{pid:02d} — {PROFILE_NAMES[pid]}")
    print(f"  说明: {PROFILE_DESC[pid]}")

    if pid == 0:
        print("  物理: 1 行 x 24 列（原始 595 bit）")
        print("  寻址: (1, bit+1) -> 直接驱动 bit")
    elif pid == 1:
        print("  物理: 10 行 x 10 列（板级假设，非柜体实际布局）")
        print("  寻址: 行 n -> bit(n-1)；列 n -> bit(9+n)")
    elif pid in (2, 3):
        print("  物理: 10 行 x 4 列 = 40 个交点")
        print("  寻址: (行,列) -> 5芯线 {group} + 8芯线 {position}")
        if pid == 2:
            print("        group = (row-1)/2 ; position = ((row-1)%2)*4 + col-1")
        else:
            print("        group = (row-1)%5 ; position = ((row-1)/5)*4 + col-1")
    elif pid == 4:
        print("  物理: 10 行 x 4 列 = 40 个交点")
        print("  寻址: 由运行期 CMD_CUSTOM_SET 编程，RAM only，掉电丢失")

    # 前几个格口的解析示例（本机镜像）
    if pid in PROFILE_RESOLVERS and pid != 0:
        print()
        print("  前 6 个格口的候选解析（本机镜像，供对照）：")
        n = 0
        rows = 10
        cols = 4 if pid in (2, 3) else 10
        for r in range(1, rows + 1):
            for c in range(1, cols + 1):
                n += 1
                if n > 6:
                    break
                res = resolve_cell(pid, r, c)
                if res is None:
                    continue
                sa, sb, ba, bb, pat = res
                print(f"    ({r},{c}) → {slot_text(sa)} + {slot_text(sb)}"
                      f" → bit {ba}/{bb} → {pattern_text(pat)}")
            if n > 6:
                break

    print()
    print("  [WARN] 这只是固件中的候选假设，不是实测事实。")
    return 0


def cmd_profile_select(args, cfg):
    dev = args.device
    pid = profile_id_from_text(args.name)
    if pid is None:
        print(f"无法识别的 profile：{args.name}")
        return 2

    if not dev.has_profile_support():
        print("✗ 该设备未声明 profile 支持，无法切换。")
        return 1

    ok = dev.write_reg(CMD_PROFILE_SELECT, pid)
    if not ok:
        print("✗ Profile 切换被拒绝（可能是忙碌、非法 ID 或映射无效）。")
        return 1

    v = dev.read_regs(REG_PROFILE_ID, 1)
    now = v[0] if v else None
    if now != pid:
        print(f"✗ 切换后回读不一致：期望 {pid}，读到 {now}")
        return 1
    print(f"✓ 已切换到 P{pid:02d} {PROFILE_NAMES[pid]}")
    print("  注意：选择是运行期的，掉电后固件恢复默认 P01 LEGACY_10X10。")
    return 0


def cmd_profile_status(args, cfg):
    dev = args.device
    if not dev.has_profile_support():
        print("✗ 该设备未声明 profile 支持。")
        return 1
    v = dev.read_regs(REG_PROFILE_ID, 7)   # 0x000D..0x0013
    if v is None:
        print("读取失败")
        return 1
    pid, pver, pvalid, cap, prows, pcols, pcksum = v
    print("─" * 62)
    print(f"  当前 Profile : P{pid:02d} {profile_label(pid)}")
    print(f"  说明         : {PROFILE_DESC.get(pid, '?')}")
    print(f"  表版本       : {pver}")
    print(f"  映射有效     : {'是' if pvalid else '否'}")
    print(f"  物理尺寸     : {prows} 行 x {pcols} 列")
    print(f"  映射校验值   : 0x{pcksum:04X}")
    print(f"  能力位图     : 0x{cap:04X}")
    print(f"  空闲态已实测 : {'是' if cap & CAP_IDLE_VERIFIED else '否 [WARN]'}")
    print(f"  映射已实测   : {'是' if cap & CAP_MEASURED_PROFILE else '否 [WARN]'}")
    print("─" * 62)
    return 0


# ---------------------------------------------------------------------------
# cell：按物理坐标驱动一个交点
# ---------------------------------------------------------------------------

def _ensure_profile(dev, want_pid, log):
    """确保设备处于期望的 profile；必要时切换。返回 (ok, 实际 pid)。"""
    cur = dev.read_profile_id()
    if cur is None:
        log.error("无法读取当前 profile")
        return False, None
    if want_pid is None or want_pid == cur:
        return True, cur
    log.info(f"切换 profile {cur} -> {want_pid}")
    if not dev.write_reg(CMD_PROFILE_SELECT, want_pid):
        log.error("profile 切换被拒绝")
        return False, cur
    cur = dev.read_profile_id()
    return (cur == want_pid), cur


def cmd_cell(args, cfg):
    dev = args.device
    row, col = args.row, args.col
    want = profile_id_from_text(args.profile) if args.profile else None

    if not dev.has_profile_support():
        print("✗ 该设备未声明 profile 支持（REG_CAPABILITY 缺少 profile 选择位）。")
        print("  本命令需要 v1.1.0 或更新固件。")
        return 1

    ok, cur = _ensure_profile(dev, want, dev.log)
    if not ok:
        return 1

    # 本机镜像解析（仅用于打印，不参与驱动）
    resolved = resolve_cell(cur, row, col)
    if resolved is not None:
        sa, sb, ba, bb, pat = resolved
        print(f"Profile P{cur:02d} {profile_label(cur)}  ({row},{col})")
        print(f"  → {slot_text(sa)} + {slot_text(sb)}")
        print(f"  → bit {ba} / {bb} → {pattern_text(pat)}"
              f"  (bits {pattern_bits(pat)})")
    else:
        print(f"Profile P{cur:02d} {profile_label(cur)}  ({row},{col})")
        print("  → 该 Profile 由固件表决定，本机无镜像")

    if not args.yes:
        print()
        print("前提：J5 的 12V 未接、锁具未接、已完成静态基线测量。")
        answer = input("确认点动？输入 yes 继续：").strip().lower()
        if answer != "yes":
            print("已取消。")
            return 1

    body = bytes([dev.addr, 0x06,
                  (CMD_ROWCOL >> 8) & 0xFF, CMD_ROWCOL & 0xFF,
                  (row >> 8) & 0xFF, row & 0xFF])
    # FC06 的 value 是 (row<<8)|col
    body = bytes([dev.addr, 0x06,
                  (CMD_ROWCOL >> 8) & 0xFF, CMD_ROWCOL & 0xFF,
                  row & 0xFF, col & 0xFF])
    rsp = dev.transact(body)
    if not verify_frame(rsp):
        print("✗ 应答无效（CRC 失败或无应答）")
        return 1
    if rsp[1] & 0x80:
        code = rsp[2]
        print(f"✗ 设备拒绝：0x{code:02X} {EXCEPTION_NAMES.get(code, '未知')}")
        return 1

    print("✓ 已下发。固件在固定脉宽后自动切断并进入冷却。")
    return 0


# ---------------------------------------------------------------------------
# 自动标定：逐格执行并记录观察结果
# ---------------------------------------------------------------------------

def cmd_calibrate(args, cfg):
    """
    对一个 Profile 的 40 个（或 100 个）物理位置逐格执行，并交互记录结果。

    默认必须显式 --yes 才会真正开始；否则只打印计划。
    每个格口执行后暂停，由操作员输入观察到的柜门编号和结果。
    """
    dev = args.device
    want = profile_id_from_text(args.profile) if args.profile else None

    if not dev.has_profile_support():
        print("✗ 该设备未声明 profile 支持。")
        return 1

    ok, cur = _ensure_profile(dev, want, dev.log)
    if not ok:
        return 1

    if cur == 0:
        print("✗ RAW24 不是柜体 Profile，不能用于标定。")
        return 2

    rows = 10
    cols = 10 if cur == 1 else 4
    total = rows * cols

    print(f"标定计划：Profile P{cur:02d} {profile_label(cur)}，"
          f"{rows} x {cols} = {total} 个位置")
    print("每个位置：单次点动 → 操作员观察 → 录入结果")
    print()

    if not args.yes:
        print("未加 --yes，仅打印计划，不执行任何点动。")
        print("实际执行请确认：J5 12V 未接、锁具未接，或已按 BENCH_TEST_PLAN")
        print("完成限流与单锁验证。")
        return 0

    # 允许只跑一个子集，默认全跑
    r_lo = args.row_from or 1
    r_hi = args.row_to or rows
    out_path = _records_path(args)

    n = 0
    for r in range(r_lo, r_hi + 1):
        for c in range(1, cols + 1):
            n += 1
            resolved = resolve_cell(cur, r, c)
            print()
            print(f"[{n}] ({r},{c})" + (
                "" if resolved is None else
                f" → bit {resolved[2]}/{resolved[3]} {pattern_text(resolved[4])}"))

            body = bytes([dev.addr, 0x06,
                          (CMD_ROWCOL >> 8) & 0xFF, CMD_ROWCOL & 0xFF,
                          r & 0xFF, c & 0xFF])
            rsp = dev.transact(body)

            cmd_hex = hexs(build_frame(body))
            rsp_hex = hexs(rsp) if rsp else ""
            status = None
            if rsp and not (rsp[1] & 0x80):
                status = "accepted"
            elif rsp and (rsp[1] & 0x80):
                status = f"exception 0x{rsp[2]:02X}"
            else:
                status = "no_response"

            print(f"    结果: {status}")
            obs = input("    观察到打开的门 (行 列, 或 '-' 表示没开, 'w' 表示开错): ").strip()

            rec = {
                "timestamp": _now(),
                "firmware_version": None,
                "profile_id": cur,
                "profile_version": None,
                "physical_row": r,
                "physical_column": c,
                "resolved_channel_a": None if resolved is None else slot_text(resolved[0]),
                "resolved_channel_b": None if resolved is None else slot_text(resolved[1]),
                "resolved_595_bits": None if resolved is None else
                    [b for b in (resolved[2], resolved[3]) if b is not None],
                "output_pattern": None if resolved is None else pattern_text(resolved[4]),
                "command_hex": cmd_hex,
                "response_hex": rsp_hex,
                "controller_status": status,
                "observed_door": obs,
                "operator_result": _classify_observation(obs, r, c),
                "evidence_level": "USER_OBSERVED",
                "operator": args.operator or "",
                "notes": "",
            }
            append_record(out_path, rec)
            print(f"    → 记为 {rec['operator_result']}")
        print()
        print(f"  第 {r} 行完成。")
        if r < r_hi:
            if input("继续下一行？(回车继续 / n 停止): ").strip().lower() == "n":
                print("已停止。")
                print(f"记录写入 {out_path}")
                return 0

    print()
    print(f"标定完成，共 {n} 条记录写入 {out_path}")
    print("用 `report` 查看汇总。")
    return 0


def _classify_observation(obs: str, row: int, col: int) -> str:
    if obs == "-":
        return "not_open"
    if obs.lower() == "w":
        return "wrong_open"
    if not obs:
        return "unknown"
    parts = obs.replace(",", " ").split()
    if len(parts) == 2 and all(p.isdigit() for p in parts):
        if int(parts[0]) == row and int(parts[1]) == col:
            return "open"
        return "wrong_open"
    return "unknown"


# ---------------------------------------------------------------------------
# record / report / compare
# ---------------------------------------------------------------------------

def cmd_record(args, cfg):
    """
    把一次人工测量或一次标定观察追加到 JSONL。

    两种记录类型：
      --kind dyn     动态量：空闲 / 激活 两个读数（默认，单位 V）
      --kind static  静态量：只有一个读数（如断电电阻、通断），
                     不产生"变化"列，单位由 --unit 指定
      --kind cell    标定观察：一次物理坐标点动的结果

    电阻测量必须用：
      --kind static --value <读数> --unit Ω --supply OFF
    """
    path = _records_path(args)

    if args.kind == "cell":
        if args.row is None or args.col is None:
            print("--kind cell 需要 --row 与 --col")
            return 2
        if not args.result:
            print("--kind cell 需要 --result "
                  f"({'/'.join(RESULT_TOKENS)})")
            return 2
        if args.result not in RESULT_TOKENS:
            print(f"--result 必须是 {RESULT_TOKENS} 之一")
            return 2

        pid = profile_id_from_text(args.profile) if args.profile else None
        if pid is None:
            pid = 1
        resolved = resolve_cell(pid, args.row, args.col)

        rec = {
            "timestamp": _now(),
            "kind": "cell",
            "firmware_version": None,
            "profile_id": pid,
            "profile_version": None,
            "physical_row": args.row,
            "physical_column": args.col,
            "resolved_channel_a": None if resolved is None else slot_text(resolved[0]),
            "resolved_channel_b": None if resolved is None else slot_text(resolved[1]),
            "resolved_595_bits": None if resolved is None else
                [b for b in (resolved[2], resolved[3]) if b is not None],
            "output_pattern": None if resolved is None else pattern_text(resolved[4]),
            "command_hex": args.command or "",
            "response_hex": args.response or "",
            "controller_status": "",
            "observed_door": args.observed or "",
            "operator_result": args.result,
            "evidence_level": args.evidence,
            "operator": args.operator or "",
            "notes": args.note or "",
        }
        append_record(path, rec)
        print(f"已记录物理坐标 ({args.row},{args.col}) → {args.result}")
        print(f"  写入 {path}")
        return 0

    # ---- 原有 dyn / static 测量记录 ----
    if args.kind == "static":
        if args.value is None:
            print("--kind static 需要 --value")
            return 2
        idle = args.value
        active = None
    else:
        if args.idle is None or args.active is None:
            print("--kind dyn 需要 --idle 与 --active")
            return 2
        idle = args.idle
        active = args.active

    if not args.supply:
        print("必须用 --supply 标注供电状态（如 '5V逻辑/12V断开' 或 'OFF'）")
        return 2

    rec = {
        "ts": _now(),
        "kind": args.kind,
        "bit": args.bit,
        "node": args.node,
        "probe": args.probe or "",
        "supply": args.supply,
        "idle": idle,
        "active": active,
        "unit": args.unit,
        "note": args.note or "",
    }
    append_record(path, rec)

    print(f"已记录到 {path}")
    if args.kind == "static":
        print(f"  [静态] {rec['node']}  {rec['idle']} {rec['unit']}"
              f"  供电={rec['supply']}")
    else:
        print(f"  [动态] bit {rec['bit']}  {rec['node']}  "
              f"空闲={rec['idle']} 激活={rec['active']} {rec['unit']}"
              f"  供电={rec['supply']}")
    return 0


def cmd_report(args, cfg):
    path = _records_path(args)
    if not os.path.exists(path):
        print(f"{path} 不存在，尚无记录。")
        return 0
    recs = load_records(path)
    if not recs:
        print("尚无记录。")
        return 0

    cells = [r for r in recs if r.get("kind") == "cell"
             or "physical_row" in r]
    dyn = [r for r in recs if r.get("kind", "dyn") == "dyn"]
    sta = [r for r in recs if r.get("kind") == "static"]

    print(f"共 {len(recs)} 条记录（格口标定 {len(cells)} / "
          f"动态 {len(dyn)} / 静态 {len(sta)}）\n")

    if cells:
        print("── Profile 测试汇总" + "─" * 44)
        by_prof = {}
        for r in cells:
            by_prof.setdefault(r["profile_id"], []).append(r)
        for pid in sorted(by_prof):
            rs = by_prof[pid]
            opened = sum(1 for r in rs if r["operator_result"] == "open")
            wrong = sum(1 for r in rs if r["operator_result"] == "wrong_open")
            notop = sum(1 for r in rs if r["operator_result"] == "not_open")
            nores = sum(1 for r in rs if r["operator_result"] == "no_response")
            unk = sum(1 for r in rs if r["operator_result"] == "unknown")
            print(f"  P{pid:02d} {profile_label(pid)}: {len(rs)} 条 "
                  f"(打开 {opened} / 开错 {wrong} / 未开 {notop} / "
                  f"无响应 {nores} / 未知 {unk})")
        print()

        print("── 40 格测试矩阵（行×列）" + "─" * 38)
        sym = {"open": "O", "not_open": ".", "wrong_open": "X",
               "no_response": "?", "unknown": "~"}
        hdr = "      " + "".join(f"{c:>4}" for c in range(1, 5))
        hdr2 = "      " + "".join(f"{c:>4}" for c in range(1, 11))
        print(hdr)
        for r_row in range(1, 11):
            cells_row = []
            for c in range(1, 5):
                m = [x for x in cells
                     if x["physical_row"] == r_row
                     and x["physical_column"] == c]
                cells_row.append(sym.get(m[-1]["operator_result"], "?")
                                 if m else " ")
            print(f"  行{r_row:<2} " + "".join(f"{v:>4}" for v in cells_row))
        print()
        print("  图例: O=目标门打开  .=未打开  X=开了别的门  ?=无响应  ~=未知  "
              "空格=未测试")
        print()

        # 重复映射检测
        print("── 重复映射 / 线路冲突" + "─" * 40)
        seen = {}
        dups = []
        for r in cells:
            key = r.get("observed_door", "")
            if not key or key in ("-", "w"):
                continue
            if key in seen:
                dups.append((seen[key], r))
            else:
                seen[key] = r
        if dups:
            for a, b in dups:
                print(f"  [WARN] ({a['physical_row']},{a['physical_column']}) 与 "
                      f"({b['physical_row']},{b['physical_column']}) "
                      f"都观察到门 {a['observed_door']}")
        else:
            print("  未发现重复观察")
        print()

        # 未测试位置
        tested = {(r["physical_row"], r["physical_column"]) for r in cells}
        untested = [(r, c) for r in range(1, 11) for c in range(1, 5)
                    if (r, c) not in tested]
        if untested:
            print("── 下一步建议测试位置" + "─" * 40)
            print("  " + ", ".join(f"({r},{c})" for r, c in untested[:12]))
            if len(untested) > 12:
                print(f"  …另有 {len(untested) - 12} 个未测位置")
            print()
        else:
            print("✓ 40 个位置全部已测试")
            print()

        print("── 可追溯性" + "─" * 50)
        print("  每条记录都保存 command_hex / response_hex，可用 `report --raw`")
        print("  查看原始帧。")
        print()

    if dyn:
        print("── 动态量（空闲 vs 激活）" + "─" * 44)
        print(f"{'bit':>3} {'节点':<20} {'空闲':>8} {'激活':>8} "
              f"{'单位':<4} 变化")
        print("-" * 72)
        by_bit = {}
        for r in dyn:
            a = r.get("active")
            i = r["idle"]
            if a is None:
                continue
            d = a - i
            if r["unit"] == "V":
                trend = "↑" if d > 0.05 else ("↓" if d < -0.05 else "≈")
            else:
                trend = "—"
            print(f"{r['bit']:>3} {r['node']:<20} {i:>8} {a:>8} "
                  f"{r['unit']:<4} {trend} ({d:+.3f})")
            by_bit.setdefault(r["bit"], []).append(r)
        print()
        print(f"  已测 bit：{sorted(by_bit.keys())}")
        missing = [b for b in range(24) if b not in by_bit]
        if missing:
            print(f"  未测 bit：{missing}")
        print()

    if sta:
        print("── 静态量（单点读数，无变化列）" + "─" * 40)
        print(f"{'节点':<28} {'读数':>10} {'单位':<4} 供电")
        print("-" * 72)
        for r in sta:
            print(f"{r['node']:<28} {r['idle']:>10} {r['unit']:<4} "
                  f"{r.get('supply', '')}")
        print()

    return 0


def cmd_compare(args, cfg):
    """对比两个 Profile 对同一批物理坐标的解析差异（纯本机计算）。"""
    a = profile_id_from_text(args.profile_a)
    b = profile_id_from_text(args.profile_b)
    if a is None or b is None:
        print("需要两个可识别的 profile，如 P02 P03")
        return 2
    if a not in PROFILE_RESOLVERS or b not in PROFILE_RESOLVERS:
        print("CUSTOM (P04) 由固件表决定，本机无镜像，无法参与对比")
        return 2

    rows = 10
    cols_a = 4 if a in (2, 3) else 10
    cols_b = 4 if b in (2, 3) else 10
    if cols_a != cols_b:
        print(f"[WARN] 两个 profile 的列数不同（{cols_a} vs {cols_b}），"
              f"仅对比公共的 {min(cols_a, cols_b)} 列")

    cols = min(cols_a, cols_b)
    same = 0
    diff = 0
    print(f"对比 P{a:02d} {profile_label(a)} vs P{b:02d} {profile_label(b)}")
    print(f"{'(行,列)':<10} {'P' + str(a):<22} {'P' + str(b):<22} 结果")
    print("-" * 78)
    for r in range(1, rows + 1):
        for c in range(1, cols + 1):
            ra = resolve_cell(a, r, c)
            rb = resolve_cell(b, r, c)
            pa = ra[4] if ra else None
            pb = rb[4] if rb else None
            if pa == pb:
                same += 1
                continue
            diff += 1
            if diff <= 20:
                print(f"({r},{c}){'':<6} "
                      f"{pattern_text(pa) if pa is not None else '-':<22} "
                      f"{pattern_text(pb) if pb is not None else '-':<22} 不同")
    print("-" * 78)
    print(f"共 {rows * cols} 个位置：相同 {same}，不同 {diff}")
    if diff == 0:
        print("[WARN] 两个 profile 完全等价，保留其中一个即可。")
    return 0


# ---------------------------------------------------------------------------
# RAW24 诊断模式（v1.2.0）
#
# 语义边界（务必理解）：
#   mask bit n = 1 -> 595 Qn 输出高电平
#   mask bit n = 0 -> 595 Qn 输出低电平
# 这只描述**移位寄存器输出**，不等于开锁、不等于线圈导通、不等于 MOS 开启。
# 实测极性见 docs/HARDWARE_MAPPING.md：
#   P-MOS 组（bit0-7）VGS 0 -> 约 -1.8 V
#   N-MOS 组（bit10-14）VGS 约 2.13 V -> 0.4-0.65 V
# 所以 bit=1 对不同组意味着相反的物理方向。
# ---------------------------------------------------------------------------

RAW24_DEFAULT_HOLD_MS = 1000
RAW24_MIN_HOLD_MS = 50        # 固件 BOARD_RAW24_HOLD_MIN_MS
RAW24_MAX_HOLD_MS = 5000      # 固件 BOARD_RAW24_HOLD_MAX_MS
RAW24_SWEEP_HOLD_MS = 5000    # 扫描默认用满窗口，给人工读表留时间


def _check_hold_ms(hold_ms: int, default: int = RAW24_DEFAULT_HOLD_MS) -> int:
    """把 0 解析成默认值，并强制 50..5000。

    固件的下界就是 50 ms；上位机以前只拒绝 <1，于是 1..49 ms 会被本地放行、
    再被固件以异常 0x03 拒绝。这里提前挡住，避免把一次必然失败的请求发出去。
    返回可直接下发的值；非法时抛 ValueError。
    """
    if hold_ms == 0:
        hold_ms = default
    if hold_ms < RAW24_MIN_HOLD_MS or hold_ms > RAW24_MAX_HOLD_MS:
        raise ValueError(
            f"保持时间必须在 {RAW24_MIN_HOLD_MS}..{RAW24_MAX_HOLD_MS} ms"
            f"（收到 {hold_ms}）")
    return hold_ms


def has_raw24_support(dev) -> bool:
    """模块级便捷包装；Device 上有同名方法，两者语义相同。"""
    return dev.has_raw24_support()


def raw24_status(dev):
    """读 RAW24 状态块。返回 dict 或 None。"""
    v = dev.read_regs(REG_RAW_ACTIVE, 5)
    if v is None:
        return None
    active, hi, lo, remain, hold_max = v
    return {
        "active": active,
        "mask": ((hi & 0xFF) << 16) | (lo & 0xFFFF),
        "remain_ms": remain,
        "hold_max_ms": hold_max,
    }


def cmd_raw_status(args, cfg):
    dev = args.device
    if not has_raw24_support(dev):
        print("✗ 该设备未声明 RAW24 支持。")
        print()
        print(dev.describe_raw24_support())
        return 1
    st = raw24_status(dev)
    if st is None:
        print("读取失败")
        return 1
    print("─" * 62)
    print(f"  RAW24 激活   : {'是' if st['active'] else '否'}")
    print(f"  当前掩码     : {pattern_text(st['mask'])}"
          f"  (bits {pattern_bits(st['mask'])})")
    print(f"  剩余毫秒     : {st['remain_ms']}")
    print(f"  保持时间上限 : {st['hold_max_ms']} ms")
    print("─" * 62)
    if st["active"]:
        print("  ⚠ 掩码正在驱动 595。这只表示逻辑电平，不代表锁具状态。")
    return 0


def cmd_raw_set(args, cfg):
    """下发一个完整 24-bit 掩码并保持指定时间。"""
    dev = args.device
    if not has_raw24_support(dev):
        print("✗ 该设备未声明 RAW24 支持。")
        print()
        print(dev.describe_raw24_support())
        return 1

    try:
        mask = int(args.mask, 0)
    except ValueError:
        print(f"无法解析掩码：{args.mask}（示例：0x000401 或 1025）")
        return 2
    if mask < 0 or mask & ~0xFFFFFF:
        print("掩码必须在 0x000000..0xFFFFFF 之间（本板只有 24 位）")
        return 2

    try:
        hold = _check_hold_ms(args.hold_ms, RAW24_DEFAULT_HOLD_MS)
    except ValueError as e:
        print(e)
        return 2

    print(f"掩码 {pattern_text(mask)}  (bits {pattern_bits(mask)})，"
          f"保持 {hold} ms")
    for b in bits_of_mask(mask):
        chip, q, pin = bit_location(b)
        print(f"  bit {b:>2} → {chip} {q} / pin {pin}")

    if not args.yes:
        print()
        print("前提：J5 12V 未接、锁具线束已拔下、仅 5V 逻辑供电。")
        print("bit=1 只表示 595 输出高电平，不代表锁具动作。")
        if input("确认下发？输入 yes 继续：").strip().lower() != "yes":
            print("已取消。")
            return 1

    ok = dev.write_regs(CMD_RAW24_APPLY, [(mask >> 16) & 0xFFFF,
                                          mask & 0xFFFF,
                                          hold])
    if not ok:
        print("✗ 下发被拒绝（可能是忙碌、掩码越界或保持时间越界）。")
        return 1
    st = raw24_status(dev)
    if st:
        print(f"✓ 已下发并保持。当前掩码 {pattern_text(st['mask'])}，"
              f"剩余 {st['remain_ms']} ms。")
    else:
        print("✓ 已下发。")
    return 0


def cmd_raw_release(args, cfg):
    dev = args.device
    if not has_raw24_support(dev):
        print("✗ 该设备未声明 RAW24 支持。")
        print()
        print(dev.describe_raw24_support())
        return 1
    ok = dev.write_reg(CMD_RAW24_RELEASE, 1)
    if not ok:
        print("✗ 释放被拒绝。")
        return 1
    st = raw24_status(dev)
    print("✓ 已释放：595 输出禁能并重新锁存空闲图案。")
    if st is not None:
        print(f"  回读：active={st['active']} mask={pattern_text(st['mask'])}")
    print("  注意：释放只把 595 拉回空闲电平，不证明 MOS 物理关断。")
    return 0


def bits_of_mask(mask: int):
    return [b for b in range(24) if mask & (1 << b)]


def raw24_apply_body(addr: int, mask: int, hold_ms: int) -> bytes:
    """构造 FC10 0x0109 的请求体。

    三个寄存器，每个两字节（大端）：
        [mask_hi = (mask>>16)&0xFFFF, mask_lo = mask&0xFFFF, hold_ms]

    注意 mask 被拆成**两个寄存器**共 4 字节（不是一个 3 字节值）；
    早先手工拼帧时少写一个字节，会让声明的 byte-count(6) 与实际不符，
    固件的 `nbytes != qty*2` 检查会直接拒绝整帧。
    """
    qty = 3
    data = b"".join(int(v).to_bytes(2, "big")
                    for v in ((mask >> 16) & 0xFFFF, mask & 0xFFFF, hold_ms))
    return bytes([addr, 0x10,
                  (CMD_RAW24_APPLY >> 8) & 0xFF, CMD_RAW24_APPLY & 0xFF,
                  (qty >> 8) & 0xFF, qty & 0xFF, qty * 2]) + data


def _raw24_apply_and_verify(dev, mask: int, hold_ms: int):
    """下发一个 RAW24 掩码并回读状态确认。

    返回 dict：
      ok             : 命令被接受 且 状态符合预期
      cmd_hex/rsp_hex: 原始帧（无论成败都保留）
      status         : 'accepted' / 'exception_0xNN' / 'bad_crc' / 'no_response'
      state          : 回读到的 [active, mask_hi, mask_lo, remain, hold_max] 或 None
      reason         : ok=False 时的具体原因
    """
    body = raw24_apply_body(dev.addr, mask, hold_ms)
    cmd_hex = hexs(build_frame(body))
    rsp = dev.transact(body)
    rsp_hex = hexs(rsp) if rsp else ""

    if not rsp:
        return dict(ok=False, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                    status="no_response", state=None,
                    reason="无应答")
    if not verify_frame(rsp):
        return dict(ok=False, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                    status="bad_crc", state=None, reason="应答 CRC 校验失败")
    if rsp[1] & 0x80:
        return dict(ok=False, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                    status=f"exception_0x{rsp[2]:02X}", state=None,
                    reason=f"固件拒绝 (异常 0x{rsp[2]:02X})")

    state = dev.read_regs(REG_RAW_ACTIVE, 5)
    if state is None:
        return dict(ok=False, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                    status="accepted", state=None, reason="状态回读失败")
    got_mask = ((state[1] & 0xFF) << 16) | (state[2] & 0xFFFF)
    if state[0] != 1:
        return dict(ok=False, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                    status="accepted", state=state,
                    reason=f"状态未激活 (active={state[0]})")
    if got_mask != (mask & 0xFFFFFF):
        return dict(ok=False, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                    status="accepted", state=state,
                    reason=f"掩码不符 (期望 0x{mask:06X} 实得 0x{got_mask:06X})")
    return dict(ok=True, cmd_hex=cmd_hex, rsp_hex=rsp_hex,
                status="accepted", state=state, reason="")


def _raw24_release_and_verify(dev):
    """释放并回读确认。返回 (ok, status_text)。"""
    ok = dev.write_reg(CMD_RAW24_RELEASE, 1)
    if not ok:
        return False, "release_rejected"
    st = dev.read_regs(REG_RAW_ACTIVE, 5)
    if st is None:
        return False, "release_status_unreadable"
    if st[0] != 0:
        return False, f"still_active(active={st[0]})"
    return True, "released"


def _parse_voltage(text: str):
    """把操作员输入的电压文本解析成 float。

    返回 (value, ok, reason)。
    空串 / 非数值 / 负值 / 极端越界一律判为无效 —— 因为"没有读到数"
    不能等同于"读到了某个数"，否则空的 LOW/HIGH 也能拼出 changed 结论。
    允许 m/V 后缀与常见单位写法，但数值本身必须可解析。
    """
    raw = (text or "").strip()
    if not raw:
        return None, False, "未输入读数"
    cleaned = raw.lower().replace("v", "").replace("伏", "").strip()
    try:
        val = float(cleaned)
    except ValueError:
        return None, False, f"无法解析为数值：{raw!r}"
    if val < 0:
        return None, False, f"电压不应为负：{val}"
    # 24 位 595 在 5V 逻辑域内，留足够宽的合理上限挡住错填（如误填 4950）
    if val > 30.0:
        return None, False, f"读数超出合理范围（0..30 V）：{val}"
    return val, True, ""


def _read_and_timed(dev, label, hold_ms):
    """提示操作员读表，返回 (读数文本, 数值, 是否有效, 是否在窗口内)。

    保持时间由固件的本地计时器控制，Python 在这里等输入**不会**延长它。
    读完立刻回读 RAW24 状态：active 必须仍为 1，说明读数落在保持窗口内。
    """
    reading = input(f"    {label} 实测电压（如 0.02 / 4.95，必填）：").strip()
    st = dev.read_regs(REG_RAW_ACTIVE, 5)
    in_window = bool(st and st[0] == 1)
    value, parse_ok, why = _parse_voltage(reading)
    if not parse_ok:
        print(f"    ⚠ 读数无效：{why}")
    return reading, value, parse_ok, in_window


def _check_released_state(dev):
    """release 之后完整核对：active=0、mask=0、remain=0。

    旧实现只检查 active，这里把三项都核一遍，避免"半释放"被当成成功。
    """
    st = dev.read_regs(REG_RAW_ACTIVE, 5)
    if st is None:
        return False, "release_status_unreadable"
    active, hi, lo, remain = st[0], st[1], st[2], st[3]
    mask = ((hi & 0xFF) << 16) | (lo & 0xFFFF)
    if active != 0 or mask != 0 or remain != 0:
        return False, f"release_incomplete(active={active},mask=0x{mask:06X},remain={remain})"
    return True, "released"



def cmd_raw_sweep(args, cfg):
    """
    逐位扫描 bit0..bit23，每个 bit 做完整的 LOW / HIGH 双阶段测量。

    为什么要两个阶段：
      "只下发 one-hot 然后让操作员填 LOW 和 HIGH" 并不成立 —— 那时根本
      没有驱动过低电平，填出来的 LOW 是操作员凭印象写的，不是这一刻的
      实测。本实现先真正提交 mask=0x000000 让 595 全部输出低，读一次，
      再提交 one-hot 读一次。

    有效结论的必要条件（缺一不可）：
      * 两阶段命令都被接受，CRC 正确，无异常；
      * 两阶段状态回读均为 active=1 且 mask 与预期一致；
      * 两阶段的读数**都能解析成合法数值**（空/非数值/负值/越界一律无效）；
      * 两阶段读数都落在保持窗口内；
      * 两阶段 release 均完整（active=0 / mask=0 / remain=0）。

    任何一条不满足，该 bit 记为 invalid，**不产生 changed/no_change 结论**，
    也不计入有效测量数。release 失败立即停止扫描。

    mask=0x000000 是"主动把 595 全部拉低"的诊断图样，不是 release，
    也不代表物理关断。

    默认需要 --yes 才真正下发；否则只打印计划。
    """
    dev = args.device
    if not has_raw24_support(dev):
        print("✗ 该设备未声明 RAW24 支持。")
        print()
        print(dev.describe_raw24_support())
        return 1

    bits = list(range(24))
    if args.bits:
        try:
            bits = parse_bit_list(args.bits)
        except ValueError as e:
            print(f"bit 列表无法解析：{e}")
            return 2

    try:
        hold = _check_hold_ms(args.hold_ms, RAW24_SWEEP_HOLD_MS)
    except ValueError as e:
        print(e)
        return 2

    # 读不到版本就不开始：没有版本号的记录无法追溯，等于白测。
    fw = dev.read_regs(REG_FW_VERSION, 1)
    if not fw:
        print("✗ 无法读取固件版本寄存器 0x0004，停止扫描（记录必须能追溯）。")
        return 1
    fw_ver = f"0x{fw[0]:04X}"

    print(f"RAW24 LOW/HIGH 双阶段扫描：{len(bits)} 个 bit")
    print(f"  固件版本 : {fw_ver}")
    print(f"  保持时间 : {hold} ms（每阶段；由固件计时器控制）")
    print(f"  测点     : {args.node or '(未指定)'}")
    print()
    print("每个 bit 的顺序：mask=0x000000 读 LOW → one-hot 读 HIGH → release")
    print("读数必填且必须是合法数值，否则该 bit 记为 invalid。")
    print("mask=0 会主动把 595 全部拉低，但它不是 release，也不代表物理关断。")
    print()

    if not args.yes:
        for b in bits:
            chip, q, pin = bit_location(b)
            print(f"  bit {b:>2} → {chip} {q} / pin {pin} → HIGH mask "
                  f"{pattern_text(1 << b)}")
        print()
        print("未加 --yes，仅打印计划，未下发任何命令。")
        print("实际执行请确认：J5 12V 未接、锁具线束已拔下。")
        return 0

    records = _records_path(args)
    changed: list[int] = []
    valid_count = 0
    invalid_count = 0

    for b in bits:
        chip, q, pin = bit_location(b)
        low_mask = 0x000000
        high_mask = 1 << b
        print(f"\nbit {b:>2} → {chip} {q} / pin {pin}")

        # ---------- 阶段 A：LOW ----------
        print(f"  [A/LOW ] mask=0x000000 保持 {hold} ms —— 准备测量低电平")
        input("          按回车下发：").strip()
        low = _raw24_apply_and_verify(dev, low_mask, hold)
        low_text, low_val, low_parse, low_window = ("", None, False, False)
        if not low["ok"]:
            print(f"    ✗ LOW 阶段失败：{low['reason']}")
        else:
            low_text, low_val, low_parse, low_window = \
                _read_and_timed(dev, "LOW ", hold)
            if not low_window:
                print("    ⚠ 读数时保持窗口已结束，该读数不视为有效")
        low_rel_ok, low_rel_txt = _check_released_state(dev) if \
            dev.write_reg(CMD_RAW24_RELEASE, 1) else (False, "release_rejected")
        print(f"    LOW release: {low_rel_txt}")
        if not low_rel_ok:
            print("    ✗ release 未确认，停止扫描（不继续切换输出图样）")
            invalid_count += 1
            _append_raw_sweep_record(
                records, args, fw_ver, b, chip, q, pin,
                low_mask, high_mask, low, None, hold,
                low_text, low_val, low_parse, low_window,
                "", None, False, False,
                low_rel_ok, low_rel_txt, True, "release_rejected",
                "invalid", "LOW release 失败，扫描中止")
            break

        # ---------- 阶段 B：HIGH ----------
        print(f"  [B/HIGH] mask={pattern_text(high_mask)} 保持 {hold} ms"
              " —— 准备测量高电平")
        high = _raw24_apply_and_verify(dev, high_mask, hold)
        high_text, high_val, high_parse, high_window = ("", None, False, False)
        if not high["ok"]:
            print(f"    ✗ HIGH 阶段失败：{high['reason']}")
        else:
            high_text, high_val, high_parse, high_window = \
                _read_and_timed(dev, "HIGH", hold)
            if not high_window:
                print("    ⚠ 读数时保持窗口已结束，该读数不视为有效")
        high_rel_ok, high_rel_txt = _check_released_state(dev) if \
            dev.write_reg(CMD_RAW24_RELEASE, 1) else (False, "release_rejected")
        print(f"    HIGH release: {high_rel_txt}")
        if not high_rel_ok:
            print("    ✗ release 未确认，停止扫描（不继续切换输出图样）")

        # ---------- 判定：全部环节通过才允许有效结论 ----------
        low_valid = bool(low["ok"] and low_parse and low_window and low_rel_ok)
        high_valid = bool(high["ok"] and high_parse and high_window and high_rel_ok)
        all_ok = low_valid and high_valid

        wire = ""
        note = ""
        if all_ok:
            answer = input("    是否观察到目标节点变化？[y/n]：").strip().lower()
            result = {"y": "changed", "n": "no_change"}.get(answer, "invalid")
            wire = input("    对应导线/端子（可留空）：").strip()
            if result == "invalid":
                note = "操作员未给出明确结论"
                invalid_count += 1
            else:
                if result == "changed":
                    changed.append(b)
                valid_count += 1
        else:
            result = "invalid"
            reasons = []
            if not low["ok"]:
                reasons.append(f"LOW 命令失败({low['reason']})")
            elif not low_parse:
                reasons.append("LOW 读数无效")
            elif not low_window:
                reasons.append("LOW 读数时窗口已结束")
            elif not low_rel_ok:
                reasons.append(f"LOW release 失败({low_rel_txt})")
            if not high["ok"]:
                reasons.append(f"HIGH 命令失败({high['reason']})")
            elif not high_parse:
                reasons.append("HIGH 读数无效")
            elif not high_window:
                reasons.append("HIGH 读数时窗口已结束")
            elif not high_rel_ok:
                reasons.append(f"HIGH release 失败({high_rel_txt})")
            note = "; ".join(reasons)
            invalid_count += 1
            print(f"    → 该 bit 记为 invalid：{note}")

        _append_raw_sweep_record(
            records, args, fw_ver, b, chip, q, pin,
            low_mask, high_mask, low, high, hold,
            low_text, low_val, low_parse, low_window,
            high_text, high_val, high_parse, high_window,
            low_rel_ok, low_rel_txt, high_rel_ok, high_rel_txt,
            result, note, wire)
        print(f"    → {result}（已记录）")

        if not high_rel_ok:
            break

    print()
    print(f"扫描完成。记录写入 {records}")
    print(f"  有效测量 : {valid_count}")
    print(f"  无效测量 : {invalid_count}")
    print(f"  观察到变化：{changed if changed else '无'}")
    return 0


def _append_raw_sweep_record(path, args, fw_ver, bit, chip, q, pin,
                             low_mask, high_mask, low, high, hold,
                             low_text, low_val, low_parse, low_window,
                             high_text, high_val, high_parse, high_window,
                             low_rel_ok, low_rel_txt,
                             high_rel_ok, high_rel_txt,
                             result, note, wire=""):
    """追加一条完整的 RAW24 双阶段扫描记录（追加模式，不覆盖历史）。

    记录里同时保留**文本读数**与**解析后的数值**：
    前者是操作员原话，后者是判定依据，两者不一致时一目了然。
    """
    if result in ("changed", "no_change"):
        evidence = "USER_OBSERVED"
    elif result == "not_measured":
        evidence = "NOT_MEASURED"
    else:
        evidence = "INVALID_MEASUREMENT"

    rec = {
        "timestamp": _now(),
        "record_source": "raw_sweep_v3",
        "kind": "raw24_sweep_lowhigh",
        "firmware_version": fw_ver,
        "raw24_bit": bit,
        "low_mask": pattern_text(low_mask),
        "high_mask": pattern_text(high_mask),
        "chip": chip,
        "q_output": q,
        "q_pin": pin,
        "node": args.node or "",
        # 读数：文本 + 解析值 + 有效性
        "low_reading": low_text,
        "low_value_v": low_val,
        "low_parse_ok": low_parse,
        "low_in_window": low_window,
        "high_reading": high_text,
        "high_value_v": high_val,
        "high_parse_ok": high_parse,
        "high_in_window": high_window,
        # 命令与应答
        "low_command_hex": low["cmd_hex"],
        "high_command_hex": high["cmd_hex"] if high else "",
        "low_response_hex": low["rsp_hex"],
        "high_response_hex": high["rsp_hex"] if high else "",
        "low_status": low["status"],
        "high_status": high["status"] if high else "not_run",
        "low_state": low["state"],
        "high_state": high["state"] if high else None,
        # 分阶段 release
        "low_release_status": low_rel_txt,
        "low_release_ok": bool(low_rel_ok),
        "release_status": high_rel_txt,
        "release_ok": bool(high_rel_ok),
        "hold_ms": hold,
        "wire": wire,
        "operator_result": result,
        "evidence_level": evidence,
        "raw_record_ref": args.raw_ref or "",
        "operator": args.operator or "",
        "notes": note,
    }
    append_record(path, rec)



def parse_bit_list(spec: str):
    bits = set()
    for token in spec.replace(";", ",").split(","):
        token = token.strip()
        if not token:
            continue
        if "-" in token:
            lo, hi = token.split("-", 1)
            lo, hi = int(lo), int(hi)
            if lo > hi:
                raise ValueError(f"范围顺序错误：{token}")
            bits.update(range(lo, hi + 1))
        else:
            bits.add(int(token))
    out = sorted(bits)
    if not out or any(b < 0 or b > 23 for b in out):
        raise ValueError("bit 必须在 0..23")
    return out


# ---------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(
        description="ADH814E V1.0 多 Profile 实验与标定工具"
                    "（仅 5V 供电，不接 12V/负载）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("--config", default="tools/config.json",
                    help="配置文件路径（默认 tools/config.json）")
    ap.add_argument("--log", default="tools/lab_log.txt",
                    help="日志文件路径（默认 tools/lab_log.txt）")
    ap.add_argument("--records", default="tools/measurements.jsonl",
                    help="实验记录文件（默认 tools/measurements.jsonl）")
    ap.add_argument("--port", help="串口名，覆盖配置文件（如 COM5 / /dev/ttyUSB0）")
    ap.add_argument("--baud", type=int, help="波特率，覆盖配置文件")
    ap.add_argument("--addr", type=lambda s: int(s, 0), help="从机地址，覆盖配置")

    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("ports", help="列出可用串口")
    sub.add_parser("ping", help="通信连通性检查")
    sub.add_parser("status", help="读取设备状态（含 Profile 信息）")
    sub.add_parser("off", help="发送 ESTOP，把 595 输出复位至空闲图案")

    p = sub.add_parser("bit", help="单 bit 点动")
    p.add_argument("bit", type=int)
    p.add_argument("--settle", action="store_true", help="等待后读回状态")

    p = sub.add_parser("bits", help="双 bit 点动")
    p.add_argument("bit_a", type=int)
    p.add_argument("bit_b", type=int)

    p = sub.add_parser("scan", help="逐 bit 扫描（会要求确认）")
    p.add_argument("--start", type=int, default=0)
    p.add_argument("--end", type=int, default=23)
    p.add_argument("--yes", action="store_true", help="跳过确认（不推荐）")

    p = sub.add_parser("repeat", help="重复点动同一 bit，便于仪器反复观察")
    p.add_argument("bit", type=int)
    p.add_argument("--count", type=int, default=10)

    # ---- profile ----
    p = sub.add_parser("profile", help="Profile 查询与切换")
    psub = p.add_subparsers(dest="profile_cmd", required=True)
    psub.add_parser("list", help="列出全部 Profile 定义")
    pp = psub.add_parser("show", help="显示某个 Profile 的定义与候选解析")
    pp.add_argument("name", help="P00..P04 或名称")
    pp = psub.add_parser("select", help="切换设备当前 Profile")
    pp.add_argument("name", help="P00..P04 或名称")
    psub.add_parser("status", help="读取设备当前 Profile 状态")

    # ---- cell ----
    p = sub.add_parser("cell", help="按物理坐标驱动一个交点")
    p.add_argument("row", type=int)
    p.add_argument("col", type=int)
    p.add_argument("--profile", help="先切换到该 Profile 再执行")
    p.add_argument("--yes", action="store_true", help="跳过确认")

    # ---- calibrate ----
    p = sub.add_parser("calibrate", help="逐格标定并交互记录（默认只打印计划）")
    p.add_argument("--profile", help="使用该 Profile（省略则用设备当前值）")
    p.add_argument("--row-from", type=int, help="起始行（默认 1）")
    p.add_argument("--row-to", type=int, help="结束行（默认最后一行）")
    p.add_argument("--operator", help="操作员标识")
    p.add_argument("--yes", action="store_true", help="真正开始执行")

    # ---- raw（v1.2.0）----
    p = sub.add_parser("raw", help="RAW24 诊断模式：直接驱动 24-bit 595 掩码")
    rsub = p.add_subparsers(dest="raw_cmd", required=True)

    rsub.add_parser("status", help="读取 RAW24 状态")

    rp = rsub.add_parser("set", help="下发 24-bit 掩码并保持指定时间")
    rp.add_argument("mask", help="24-bit 掩码，如 0x000401 或 1025")
    rp.add_argument("--hold-ms", type=int, default=RAW24_DEFAULT_HOLD_MS,
                    help=f"保持毫秒数，默认 {RAW24_DEFAULT_HOLD_MS}，"
                         f"上限 {RAW24_MAX_HOLD_MS}")
    rp.add_argument("--yes", action="store_true", help="跳过确认")

    rsub.add_parser("release", help="立即释放：禁能 595 输出并锁存空闲图案")

    rp = rsub.add_parser("sweep", help="逐位 one-hot 扫描（默认只打印计划）")
    rp.add_argument("--bits", default="", help="如 0-23 或 0,1,10；省略=全部")
    rp.add_argument("--hold-ms", type=int, default=RAW24_SWEEP_HOLD_MS,
                    help=f"默认 {RAW24_SWEEP_HOLD_MS}（给人工读表留时间），"
                         f"范围 {RAW24_MIN_HOLD_MS}..{RAW24_MAX_HOLD_MS}")
    rp.add_argument("--node", default="", help="固定测点名称")
    rp.add_argument("--operator", default="")
    rp.add_argument("--raw-ref", default="", help="关联的原始实验编号，如 E16")
    # 双阶段扫描本来就逐 bit 交互记录；--measure 保留以兼容旧命令行。
    rp.add_argument("--measure", action="store_true",
                    help="兼容保留；扫描总是逐 bit 交互记录")
    rp.add_argument("--yes", action="store_true", help="真正开始下发")
    p.add_argument("--kind", choices=["dyn", "static", "cell"], default="dyn",
                   help="dyn=空闲/激活两读数；static=单点读数；cell=格口观察")
    p.add_argument("--bit", type=int, help="关联的 bit 号；与单个 bit 无关时填 -1")
    p.add_argument("--node", default="", help="测点名称，如 'U9 p2'")
    p.add_argument("--probe", default="", help="表笔位置")
    p.add_argument("--supply", default="", help="供电状态")
    p.add_argument("--idle", type=float, help="动态量：空闲读数")
    p.add_argument("--active", type=float, help="动态量：激活读数")
    p.add_argument("--value", type=float, help="静态量：单点读数")
    p.add_argument("--unit", default="V", help="单位：V（默认）或 Ω")
    p.add_argument("--row", type=int, help="cell 记录：物理行")
    p.add_argument("--col", type=int, help="cell 记录：物理列")
    p.add_argument("--result", help=f"cell 记录：{'/'.join(RESULT_TOKENS)}")
    p.add_argument("--observed", default="", help="cell 记录：观察到的柜门")
    p.add_argument("--command", default="", help="cell 记录：命令帧 HEX")
    p.add_argument("--response", default="", help="cell 记录：应答帧 HEX")
    p.add_argument("--profile", help="cell 记录：profile 名")
    p.add_argument("--evidence", default="USER_OBSERVED",
                   help="cell 记录：证据等级")
    p.add_argument("--operator", default="")
    p.add_argument("--note", default="")

    # ---- report ----
    sub.add_parser("report", help="汇总记录并生成测试矩阵报告")

    # ---- compare ----
    p = sub.add_parser("compare", help="对比两个 Profile 的解析差异")
    p.add_argument("profile_a")
    p.add_argument("profile_b")

    args = ap.parse_args()

    cfg = load_config(args.config)

    if args.cmd == "ports":
        return cmd_ports(args, cfg)

    if args.cmd == "compare":
        return cmd_compare(args, cfg)

    if args.cmd == "record":
        return cmd_record(args, cfg)

    if args.cmd == "report":
        return cmd_report(args, cfg)

    # profile list / show 是纯本机命令：它们只打印固件侧的 profile 定义，
    # 不应因为没插串口就无法使用。profile select / status 需要串口。
    if args.cmd == "profile" and args.profile_cmd == "list":
        return cmd_profile_list(args, cfg)
    if args.cmd == "profile" and args.profile_cmd == "show":
        return cmd_profile_show(args, cfg)

    # 以下命令都需要串口
    sc = cfg.get("serial", {})
    port = args.port or sc.get("port")
    baud = args.baud or sc.get("baud", 9600)
    addr = args.addr if args.addr is not None else sc.get("addr", 1)
    timeout = sc.get("timeout", 0.4)

    if not port:
        print("未指定串口。用 --port COMx 或编辑 tools/config.json")
        return 2

    log = LabLog(args.log)
    dev = None
    try:
        dev = Device(port, baud, addr, timeout, log)
        args.device = dev

        if args.cmd == "profile":
            handler = {
                "list": cmd_profile_list,
                "show": cmd_profile_show,
                "select": cmd_profile_select,
                "status": cmd_profile_status,
            }[args.profile_cmd]
        elif args.cmd == "raw":
            handler = {
                "status": cmd_raw_status,
                "set": cmd_raw_set,
                "release": cmd_raw_release,
                "sweep": cmd_raw_sweep,
            }[args.raw_cmd]
        else:
            handler = {
                "ping": cmd_ping, "status": cmd_status, "off": cmd_off,
                "bit": cmd_bit, "bits": cmd_bits, "scan": cmd_scan,
                "repeat": cmd_repeat, "cell": cmd_cell,
                "calibrate": cmd_calibrate,
            }[args.cmd]
        return handler(args, cfg)
    except serial.SerialException as e:
        log.error(f"串口错误：{e}")
        print(f"\n串口打开失败：{e}")
        print("提示：确认串口名正确、未被其他程序占用（如串口助手）。")
        return 2
    except KeyboardInterrupt:
        print("\n用户中断")
        if dev:
            log.warn("用户中断，发送 ESTOP（595 输出复位至空闲图案）")
            try:
                dev.write_reg(CMD_ESTOP, 1)
            except Exception:
                pass
        return 130
    finally:
        if dev:
            dev.close()
        log.close()


if __name__ == "__main__":
    sys.exit(main())
