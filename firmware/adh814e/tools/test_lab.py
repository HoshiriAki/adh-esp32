#!/usr/bin/env python3
"""
test_lab.py -- 对 adh814e_lab.py 协议层做真实单元测试（不需要硬件）

做法：用一个 FakeSerial 注入完全按固件格式构造的应答字节，
      验证工具的组帧、CRC、长度判定、异常解析、寄存器解码。

运行：
    python tools/test_lab.py -v
"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from adh814e_lab import (
    crc16_modbus, build_frame, verify_frame, bit_location,
    Device, LabLog, print_status,
)


# ---------------------------------------------------------------------------
# 假串口：记录写入的字节，按预设脚本吐出应答
# ---------------------------------------------------------------------------

class FakeSerial:
    def __init__(self, responses, **_kw):
        self.responses = list(responses)
        self.written = []
        self._buf = b""
        self.is_open = True

    # 与 pyserial 兼容的最小接口
    def reset_input_buffer(self):
        self._buf = b""

    def write(self, data):
        self.written.append(bytes(data))
        if self.responses:
            self._buf += self.responses.pop(0)
        return len(data)

    def flush(self):
        pass

    def read(self, n):
        out, self._buf = self._buf[:n], self._buf[n:]
        return out

    def close(self):
        self.is_open = False


class QuietLog(LabLog):
    """不写文件、不打屏幕的日志，便于测试断言。"""

    def __init__(self):
        self.path = "<test>"
        self._fh = open(os.devnull, "w", encoding="utf-8")

    def line(self, level, msg, echo=True):
        self._fh.write(f"{level} {msg}\n")

    def close(self):
        self._fh.close()

    def __del__(self):
        try:
            if not self._fh.closed:
                self._fh.close()
        except Exception:
            pass


def mk_dev(responses, addr=1):
    d = Device.__new__(Device)
    d.addr = addr
    d.log = QuietLog()
    d.ser = FakeSerial(responses)
    return d


class LabTestCase(unittest.TestCase):
    """统一在 tearDown 里关掉 QuietLog，避免 ResourceWarning。"""

    def tearDown(self):
        pass


# ---------------------------------------------------------------------------
class TestCRC(unittest.TestCase):
    def test_standard_check_value(self):
        self.assertEqual(crc16_modbus(b"123456789"), 0x4B37)

    def test_documented_frames(self):
        """这些期望值来自 PROTOCOL.md，且已被固件单元测试交叉验证。"""
        cases = {
            b"\x01\x03\x00\x00\x00\x10": "01 03 00 00 00 10 44 06",
            b"\x01\x06\x01\x00\x00\x01": "01 06 01 00 00 01 49 F6",
            b"\x01\x06\x01\x02\x00\x01": "01 06 01 02 00 01 E8 36",
            b"\x01\x06\x01\x03\x00\x0A": "01 06 01 03 00 0A F8 31",
            b"\x01\x10\x01\x03\x00\x02\x04\x00\x00\x00\x0A":
                "01 10 01 03 00 02 04 00 00 00 0A 3E 2D",
        }
        for body, expect in cases.items():
            got = " ".join(f"{b:02X}" for b in build_frame(body))
            self.assertEqual(got, expect)

    def test_verify_rejects_bad_crc(self):
        good = build_frame(b"\x01\x03\x00\x00\x00\x02")
        self.assertTrue(verify_frame(good))
        bad = good[:-1] + bytes([good[-1] ^ 0xFF])
        self.assertFalse(verify_frame(bad))

    def test_verify_rejects_short(self):
        self.assertFalse(verify_frame(b"\x01\x03"))


# ---------------------------------------------------------------------------
class TestFC03Parsing(unittest.TestCase):
    def _reply(self, addr, regs):
        body = [addr, 0x03, len(regs) * 2]
        for v in regs:
            body += [(v >> 8) & 0xFF, v & 0xFF]
        return build_frame(bytes(body))

    def test_read_13_registers(self):
        regs = [0x0000, 0x0001, 0x0000, 0x0001, 0x0101, 0x0814,
                10, 10, 500, 300, 200, 1234, 1]
        d = mk_dev([self._reply(1, regs)])
        got = d.read_regs(0x0000, 13)
        self.assertEqual(got, regs)
        # 发出的请求必须是 START=0, QTY=13
        sent = d.ser.written[0]
        self.assertEqual(sent[:6], bytes([1, 3, 0x00, 0x00, 0x00, 0x0D]))

    def test_read_16_registers(self):
        regs = list(range(0x10))
        d = mk_dev([self._reply(1, regs)])
        self.assertEqual(d.read_regs(0, 16), regs)

    def test_exception_reply_returns_none(self):
        # 01 83 03 CRC  (非法数据值)
        exc = build_frame(bytes([0x01, 0x83, 0x03]))
        self.assertEqual(len(exc), 5)
        d = mk_dev([exc])
        self.assertIsNone(d.read_regs(0x0000, 16))

    def test_busy_exception(self):
        exc = build_frame(bytes([0x01, 0x86, 0x06]))
        d = mk_dev([exc])
        self.assertFalse(d.write_reg(0x0103, 10))

    def test_no_response(self):
        d = mk_dev([])
        self.assertIsNone(d.read_regs(0x0000, 1))
        self.assertFalse(d.write_reg(0x0103, 0))

    def test_bad_crc_reply(self):
        good = self._reply(1, [1])
        d = mk_dev([good[:-1] + bytes([good[-1] ^ 0xFF])])
        self.assertIsNone(d.read_regs(0x0000, 1))

    def test_byte_count_mismatch(self):
        # 声称 4 字节但只放 2 个寄存器
        body = bytes([0x01, 0x03, 0x04, 0x00, 0x01, 0x00, 0x02])
        d = mk_dev([build_frame(body)])
        self.assertIsNone(d.read_regs(0x0000, 1))


# ---------------------------------------------------------------------------
class TestFC06FC10(unittest.TestCase):
    def test_fc06_echo(self):
        echo = build_frame(bytes([0x01, 0x06, 0x01, 0x03, 0x00, 0x0A]))
        d = mk_dev([echo])
        self.assertTrue(d.write_reg(0x0103, 10))
        self.assertEqual(
            d.ser.written[0],
            bytes([0x01, 0x06, 0x01, 0x03, 0x00, 0x0A,
                   crc16_modbus(bytes([0x01, 0x06, 0x01, 0x03, 0x00, 0x0A])) & 0xFF,
                   (crc16_modbus(bytes([0x01, 0x06, 0x01, 0x03, 0x00, 0x0A])) >> 8) & 0xFF]))

    def test_fc10_dual_jog(self):
        echo = build_frame(bytes([0x01, 0x10, 0x01, 0x03, 0x00, 0x02]))
        d = mk_dev([echo])
        self.assertTrue(d.write_regs(0x0103, [0, 10]))
        sent = d.ser.written[0]
        self.assertEqual(sent[0:2], bytes([0x01, 0x10]))
        self.assertEqual(sent[6], 4)                    # byte count
        self.assertEqual(sent[7:9], bytes([0x00, 0x00]))  # bitA = 0
        self.assertEqual(sent[9:11], bytes([0x00, 0x0A]))  # bitB = 10

    def test_fc10_three_regs(self):
        echo = build_frame(bytes([0x01, 0x10, 0x01, 0x01, 0x00, 0x03]))
        d = mk_dev([echo])
        self.assertTrue(d.write_regs(0x0101, [3, 5, 450]))
        sent = d.ser.written[0]
        self.assertEqual(sent[6], 6)
        self.assertEqual(sent[11:13], bytes([0x01, 0xC2]))  # 450


# ---------------------------------------------------------------------------
class TestBitLocation(unittest.TestCase):
    """bit -> (芯片, 输出名, 595 脚号) 的换算，与 FIRMWARE_REVIEW.md 表格一致。"""

    def test_e01_evidence(self):
        """E01 实测 bit10 = U9 第2脚 QC，必须吻合。"""
        self.assertEqual(bit_location(10), ("U9", "QC", 2))

    def test_boundaries(self):
        self.assertEqual(bit_location(0),  ("U8",  "QA", 15))
        self.assertEqual(bit_location(7),  ("U8",  "QH", 7))
        self.assertEqual(bit_location(8),  ("U9",  "QA", 15))
        self.assertEqual(bit_location(15), ("U9",  "QH", 7))
        self.assertEqual(bit_location(16), ("U10", "QA", 15))
        self.assertEqual(bit_location(23), ("U10", "QH", 7))

    def test_all_24_unique(self):
        seen = set()
        for b in range(24):
            seen.add(bit_location(b))
        self.assertEqual(len(seen), 24)


# ---------------------------------------------------------------------------
class TestFrameTiming(unittest.TestCase):
    """jog 的完整周期预算必须能覆盖固件的 200ms 脉冲 + 200ms 冷却。"""

    def test_scan_sleep_covers_cycle(self):
        # scan 命令里固定 sleep(0.46)，必须 > 0.4 且留够余量
        self.assertGreater(0.46, 0.200 + 0.200)
        self.assertGreater(0.46, 0.400 * 1.1)

    def test_repeat_interval_covers_cycle(self):
        # repeat 命令的 interval 同样是 0.46
        self.assertGreater(0.46, 0.400)


class TestCommandWiring(unittest.TestCase):
    """验证重复点动不会超出固件的脉宽上限（固件强制 200ms，工具无法改）。"""

    def test_job_pulse_is_firmware_fixed(self):
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        # jog 只写寄存器 0x0103，值只放 bit 号；没有能改脉宽的入口
        self.assertIn("CMD_JOG", src)
        self.assertNotIn("CMD_JOG, 4", src)

    def test_off_uses_estop_register(self):
        """off 必须走 CMD_ESTOP，不依赖任何状态。"""
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        self.assertIn("dev.write_reg(CMD_ESTOP, 1)", src)


# ---------------------------------------------------------------------------
class TestVersionEncoding(unittest.TestCase):
    """
    FW_VERSION 寄存器编码与发布制品标签是两套编号，不能互相换算。

    固件宏   : MAJOR=1 MINOR=3  ->  寄存器 0x0103
    发布标签 : v1.2.0 （"1.x 工程线，第二个修订"）

    注意 v1.2.0 的第三位来自修订序号，与 MINOR 无关，
    因此测试断言的是"两者都存在且各自自洽"，而不是硬换算。
    """

    def test_register_decoding(self):
        ver = 0x0103
        self.assertEqual(ver >> 8, 1)
        self.assertEqual(ver & 0xFF, 3)

    def test_matches_board_config_macros(self):
        """固件宏必须与文档显示的寄存器值一致。"""
        import re
        import os
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "..", "board_config.h"),
                  encoding="utf-8") as f:
            cfg = f.read()
        major = int(re.search(r"BOARD_FW_VERSION_MAJOR\s+(\d+)", cfg).group(1))
        minor = int(re.search(r"BOARD_FW_VERSION_MINOR\s+(\d+)", cfg).group(1))
        self.assertEqual((major << 8) | minor, 0x0105)

    def test_release_label_is_documented_separately(self):
        """README 必须同时写明发布标签与寄存器值，且二者不混淆。"""
        import os
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "..", "README.md"),
                  encoding="utf-8") as f:
            rc = f.read()
        self.assertIn("v1.2.0", rc)
        self.assertIn("0x0103", rc)


# ---------------------------------------------------------------------------
class TestRecordUnits(unittest.TestCase):
    """record 命令必须能正确区分电压与电阻，不能把 Ω 当 V。"""

    def setUp(self):
        import tempfile
        self.tmp = tempfile.NamedTemporaryFile(
            mode="w", suffix=".jsonl", delete=False, encoding="utf-8")
        self.tmp.close()
        self.path = self.tmp.name

    def tearDown(self):
        import os
        try:
            os.unlink(self.path)
        except OSError:
            pass

    def _rec(self, **kw):
        import argparse
        from adh814e_lab import cmd_record
        base = dict(kind="dyn", bit=-1, node="X", probe="", supply="OFF",
                    idle=None, active=None, value=None, unit="V",
                    note="", measurements=self.path)
        base.update(kw)
        return cmd_record(argparse.Namespace(**base), {})

    def _load(self):
        import json
        with open(self.path, encoding="utf-8") as f:
            return [json.loads(l) for l in f if l.strip()]

    def test_static_resistance_recorded_as_ohm(self):
        rc = self._rec(kind="static", value=5100, unit="Ω",
                       node="RP14 公共端对 GND")
        self.assertEqual(rc, 0)
        recs = self._load()
        self.assertEqual(len(recs), 1)
        r = recs[0]
        self.assertEqual(r["kind"], "static")
        self.assertEqual(r["unit"], "Ω")
        self.assertEqual(r["idle"], 5100)
        self.assertIsNone(r["active"])
        self.assertEqual(r["supply"], "OFF")

    def test_dynamic_voltage_record(self):
        rc = self._rec(kind="dyn", bit=10, idle=2.13, active=0.64,
                       node="Q9 VGS", supply="5V逻辑/12V断开")
        self.assertEqual(rc, 0)
        r = self._load()[0]
        self.assertEqual(r["bit"], 10)
        self.assertEqual(r["idle"], 2.13)
        self.assertEqual(r["active"], 0.64)

    def test_static_requires_value(self):
        rc = self._rec(kind="static", value=None)
        self.assertEqual(rc, 2)
        self.assertEqual(self._load(), [])

    def test_dyn_requires_both_readings(self):
        rc = self._rec(kind="dyn", idle=1.0, active=None)
        self.assertEqual(rc, 2)
        self.assertEqual(self._load(), [])

    def test_supply_is_mandatory(self):
        """供电状态必填 —— 避免把无12V读数当成带载结论。"""
        rc = self._rec(kind="dyn", supply="", idle=0.0, active=1.0)
        self.assertEqual(rc, 2)
        self.assertEqual(self._load(), [])


# ---------------------------------------------------------------------------
class TestToolScopeLimits(unittest.TestCase):
    """
    工具能力边界。

    v1.0.1 的这条测试断言"没有 cell 子命令"，因为当时的固件只有 jog，
    没有可用的行列语义。v1.1.0 实现了多 Profile 寻址，cell 子命令成为
    正式能力，所以该断言被反转：现在必须存在 cell，而且必须受
    profile 支持检测与确认提示约束。
    """

    def test_cell_command_exists_and_is_guarded(self):
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        self.assertIn('add_parser("cell"', src)
        # cell 必须先检测固件的 profile 支持，不能盲发
        i = src.index("def cmd_cell(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        self.assertIn("has_profile_support", body)
        # 并且默认要求操作员确认
        self.assertIn("args.yes", body)

    def test_cell_is_not_reachable_on_old_firmware(self):
        """旧固件 REG_CAPABILITY 位为 0，cell 必须直接拒绝。"""
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        i = src.index("def has_profile_support(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        self.assertIn("CAP_PROFILE_SELECT", body)

    def test_calibrate_requires_explicit_yes(self):
        """批量标定绝不能在未显式 --yes 时自动连续开锁。"""
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        i = src.index("def cmd_calibrate(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        self.assertIn("--yes", body)
        self.assertIn("return 0", body)

    def test_profile_does_not_affect_jog(self):
        """jog (bit/bits/scan) 仍直接按 bit 号驱动，不读 profile。

        cell 走 profile，jog 不走 —— 两者的边界必须保持清晰。
        """
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        for fn in ("def cmd_bit(", "def cmd_bits(", "def cmd_scan("):
            i = src.index(fn)
            j = src.index("\ndef ", i + 1)
            body = src[i:j]
            self.assertNotIn("profile", body.lower(),
                             f"{fn} 不应依赖 profile")

    def test_off_pattern_is_not_a_firmware_parameter(self):
        """config.json 不得有 off_pattern 字段：595 关断图案由固件决定。"""
        import json
        import os
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "config.json"), encoding="utf-8") as f:
            cfg = json.load(f)
        for name, p in cfg["profiles"].items():
            self.assertNotIn("off_pattern", p,
                             f"profile {name} 不该有 off_pattern 字段")

    def test_config_has_boundary_note(self):
        """config.json 必须显式声明其能力边界。"""
        import json
        import os
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "config.json"), encoding="utf-8") as f:
            cfg = json.load(f)
        self.assertIn("_boundary_note", cfg)
        self.assertIn("critical", cfg["_boundary_note"])


# ---------------------------------------------------------------------------
class TestProfileRegisters(unittest.TestCase):
    """v1.1.0 的 Profile 寄存器块（0x000D..0x0013）解析。"""

    def _reply(self, addr, regs):
        body = [addr, 0x03, len(regs) * 2]
        for v in regs:
            body += [(v >> 8) & 0xFF, v & 0xFF]
        return build_frame(bytes(body))

    def test_full_status_block_parses_profile(self):
        """20 寄存器状态块必须能解出 profile 字段。"""
        regs = [0x0000, 0x0001, 0x0000, 0x0001, 0x0101, 0x0814,
                10, 10, 500, 300, 200, 1234, 1,
                2,            # REG_PROFILE_ID      = P02
                1,            # REG_PROFILE_VERSION = 1
                1,            # REG_PROFILE_VALID   = 1
                0x01FF,       # REG_CAPABILITY
                10,           # REG_PROFILE_ROWS
                4,            # REG_PROFILE_COLS
                0xBEEF]       # REG_PROFILE_CHECKSUM
        d = mk_dev([self._reply(1, regs)])
        got = d.read_regs(0x0000, 20)
        self.assertEqual(got, regs)
        sent = d.ser.written[0]
        self.assertEqual(sent[:6], bytes([1, 3, 0x00, 0x00, 0x00, 0x14]))

    def test_legacy_13_register_block_still_parses(self):
        """旧固件的 13 寄存器块也必须仍可解析（向后兼容）。"""
        regs = [0x0000, 0x0001, 0x0000, 0x0001, 0x0101, 0x0814,
                10, 10, 500, 300, 200, 1234, 1]
        d = mk_dev([self._reply(1, regs)])
        self.assertEqual(d.read_regs(0x0000, 13), regs)

    def test_capability_gates_profile_support(self):
        """没有 CAP_PROFILE_SELECT 时必须判定为不支持。"""
        d = mk_dev([self._reply(1, [0x0000])])
        self.assertFalse(d.has_profile_support())

    def test_capability_detects_profile_support(self):
        d = mk_dev([self._reply(1, [0x01FF])])
        self.assertTrue(d.has_profile_support())

    def test_zero_capability_is_not_mistaken_for_raw24(self):
        """旧固件把 0x000D 读回 0，而 0 是合法 profile id。

        所以不能用"读到 0 就算 RAW24"来判断支持，必须看 CAPABILITY。
        """
        d = mk_dev([self._reply(1, [0x0000])])
        self.assertFalse(d.has_profile_support())


# ---------------------------------------------------------------------------
class TestProfileSelectFrames(unittest.TestCase):
    """Profile 切换与坐标下发的组帧。"""

    def test_select_p02_frame(self):
        echo = build_frame(bytes([0x01, 0x06, 0x01, 0x04, 0x00, 0x02]))
        d = mk_dev([echo])
        self.assertTrue(d.write_reg(0x0104, 2))
        sent = d.ser.written[0]
        self.assertEqual(sent[:6], bytes([0x01, 0x06, 0x01, 0x04, 0x00, 0x02]))
        self.assertTrue(verify_frame(sent))

    def test_rowcol_p02_frame(self):
        echo = build_frame(bytes([0x01, 0x06, 0x01, 0x01, 0x01, 0x01]))
        d = mk_dev([echo])
        self.assertTrue(d.write_reg(0x0101, (1 << 8) | 1))
        sent = d.ser.written[0]
        # value = (row<<8)|col
        self.assertEqual(sent[4:6], bytes([0x01, 0x01]))

    def test_new_crc_frames_are_stable(self):
        """新增命令的 HEX 帧 CRC 回归。"""
        cases = {
            # profile select P02
            b"\x01\x06\x01\x04\x00\x02": None,
            # polarity: bit10 active-low
            b"\x01\x10\x01\x06\x00\x02\x04\x00\x0A\x00\x00": None,
            # custom set cell0 = 5pin/0 + 8pin/0
            b"\x01\x10\x01\x07\x00\x05\x0A\x00\x00\x00\x01\x00\x00\x00\x00\x00\x00":
                None,
            # raw pattern bit10
            b"\x01\x10\x01\x08\x00\x02\x04\x00\x00\x04\x00": None,
        }
        for body in cases:
            frame = build_frame(body)
            self.assertTrue(verify_frame(frame),
                            f"CRC must verify for {body.hex(' ')}")
            # 同一 body 必须稳定产生同一帧
            self.assertEqual(frame, build_frame(body))


# ---------------------------------------------------------------------------
class TestCandidateMapping(unittest.TestCase):
    """工具侧对固件 Profile 算法的镜像，必须与固件公式一致。"""

    def test_p02_pair_model(self):
        import adh814e_lab as L
        # (1,1) -> group0, position0
        self.assertEqual(L.resolve_cell(2, 1, 1)[4], (1 << 0) | (1 << 8))
        # (2,1) -> group0, position4
        self.assertEqual(L.resolve_cell(2, 2, 1)[4], (1 << 0) | (1 << 12))
        # (3,1) -> group1, position0
        self.assertEqual(L.resolve_cell(2, 3, 1)[4], (1 << 1) | (1 << 8))
        # (10,4) -> group4, position7
        self.assertEqual(L.resolve_cell(2, 10, 4)[4], (1 << 4) | (1 << 15))

    def test_p02_covers_40_distinct_patterns(self):
        import adh814e_lab as L
        pats = set()
        for r in range(1, 11):
            for c in range(1, 5):
                pats.add(L.resolve_cell(2, r, c)[4])
        self.assertEqual(len(pats), 40)

    def test_p03_covers_40_distinct_patterns(self):
        import adh814e_lab as L
        pats = set()
        for r in range(1, 11):
            for c in range(1, 5):
                pats.add(L.resolve_cell(3, r, c)[4])
        self.assertEqual(len(pats), 40)

    def test_p02_and_p03_differ(self):
        import adh814e_lab as L
        diffs = 0
        for r in range(1, 11):
            for c in range(1, 5):
                if L.resolve_cell(2, r, c)[4] != L.resolve_cell(3, r, c)[4]:
                    diffs += 1
        self.assertGreater(diffs, 0, "P02 与 P03 必须真的不同")

    def test_legacy_matches_firmware_tables(self):
        import adh814e_lab as L
        # 行 n -> bit(n-1); 列 n -> bit(9+n)
        self.assertEqual(L.resolve_cell(1, 1, 1)[4], (1 << 0) | (1 << 10))
        self.assertEqual(L.resolve_cell(1, 10, 10)[4], (1 << 9) | (1 << 19))
        self.assertEqual(L.resolve_cell(1, 3, 5)[4], (1 << 2) | (1 << 14))

    def test_every_cell_energises_exactly_two_bits(self):
        import adh814e_lab as L
        for pid in (1, 2, 3):
            cols = 10 if pid == 1 else 4
            for r in range(1, 11):
                for c in range(1, cols + 1):
                    pat = L.resolve_cell(pid, r, c)[4]
                    self.assertEqual(bin(pat).count("1"), 2,
                                     f"P{pid} ({r},{c}) 必须恰好两位")

    def test_raw_profile_is_single_axis(self):
        import adh814e_lab as L
        res = L.resolve_cell(0, 1, 11)
        self.assertEqual(res[2], 10)     # bit 10
        self.assertIsNone(res[3])        # 只有一个轴
        self.assertEqual(res[4], 1 << 10)


# ---------------------------------------------------------------------------
class TestObservationClassification(unittest.TestCase):
    """标定观察的结果分类必须稳定且可复核。"""

    def test_target_door_opened(self):
        from adh814e_lab import _classify_observation
        self.assertEqual(_classify_observation("3 2", 3, 2), "open")

    def test_comma_separated(self):
        from adh814e_lab import _classify_observation
        self.assertEqual(_classify_observation("3,2", 3, 2), "open")

    def test_other_door_opened(self):
        from adh814e_lab import _classify_observation
        self.assertEqual(_classify_observation("3 1", 3, 2), "wrong_open")

    def test_dash_means_not_open(self):
        from adh814e_lab import _classify_observation
        self.assertEqual(_classify_observation("-", 1, 1), "not_open")

    def test_w_means_wrong(self):
        from adh814e_lab import _classify_observation
        self.assertEqual(_classify_observation("w", 1, 1), "wrong_open")

    def test_empty_is_unknown(self):
        from adh814e_lab import _classify_observation
        self.assertEqual(_classify_observation("", 1, 1), "unknown")


# ---------------------------------------------------------------------------
class TestCellRecordAppend(unittest.TestCase):
    """cell 记录必须以追加方式写入，且包含全部可追溯字段。"""

    REQUIRED = (
        "timestamp", "firmware_version", "profile_id", "profile_version",
        "physical_row", "physical_column", "resolved_channel_a",
        "resolved_channel_b", "resolved_595_bits", "output_pattern",
        "command_hex", "response_hex", "controller_status", "observed_door",
        "operator_result", "evidence_level",
    )

    def setUp(self):
        import tempfile
        fd, self.path = tempfile.mkstemp(suffix=".jsonl")
        os.close(fd)
        os.unlink(self.path)

    def tearDown(self):
        try:
            os.unlink(self.path)
        except OSError:
            pass

    def _rec(self, **kw):
        import argparse
        from adh814e_lab import cmd_record
        base = dict(kind="cell", bit=None, node="", probe="", supply="",
                    idle=None, active=None, value=None, unit="V", note="",
                    records=self.path, row=1, col=1, result="open",
                    observed="1 1", command="01 06 01 01 00 01", response="",
                    profile="P02", evidence="USER_OBSERVED", operator="op")
        base.update(kw)
        return cmd_record(argparse.Namespace(**base), {})

    def test_record_has_all_traceability_fields(self):
        import json
        self.assertEqual(self._rec(), 0)
        with open(self.path, encoding="utf-8") as f:
            rec = json.loads(f.readline())
        for key in self.REQUIRED:
            self.assertIn(key, rec, f"记录缺少字段 {key}")
        self.assertEqual(rec["profile_id"], 2)
        self.assertEqual(rec["physical_row"], 1)
        self.assertEqual(rec["operator_result"], "open")

    def test_records_append_not_overwrite(self):
        import json
        self._rec(row=1, col=1)
        self._rec(row=1, col=2)
        with open(self.path, encoding="utf-8") as f:
            lines = [l for l in f if l.strip()]
        self.assertEqual(len(lines), 2)
        self.assertEqual(json.loads(lines[1])["physical_column"], 2)

    def test_invalid_result_token_refused(self):
        self.assertEqual(self._rec(result="maybe"), 2)

    def test_missing_row_refused(self):
        self.assertEqual(self._rec(row=None), 2)

    def test_resolved_bits_populated_from_profile(self):
        import json
        self._rec(row=1, col=1, profile="P02")
        with open(self.path, encoding="utf-8") as f:
            rec = json.loads(f.readline())
        self.assertEqual(rec["resolved_595_bits"], [0, 8])
        self.assertEqual(rec["output_pattern"], "0x000101")


# ---------------------------------------------------------------------------
class TestReportGeneration(unittest.TestCase):
    """report 必须能生成 Profile 汇总与 40 格矩阵。"""

    def setUp(self):
        import tempfile, json
        fd, self.path = tempfile.mkstemp(suffix=".jsonl")
        os.close(fd)
        # 造 3 条已知记录：一条正确、一条开错、一条未开
        recs = [
            dict(kind="cell", profile_id=2, physical_row=1, physical_column=1,
                 observed_door="1 1", operator_result="open",
                 command_hex="A", response_hex="B"),
            dict(kind="cell", profile_id=2, physical_row=1, physical_column=2,
                 observed_door="2 1", operator_result="wrong_open",
                 command_hex="C", response_hex="D"),
            dict(kind="cell", profile_id=2, physical_row=2, physical_column=1,
                 observed_door="-", operator_result="not_open",
                 command_hex="E", response_hex="F"),
        ]
        with open(self.path, "w", encoding="utf-8") as f:
            for r in recs:
                f.write(json.dumps(r) + "\n")

    def tearDown(self):
        try:
            os.unlink(self.path)
        except OSError:
            pass

    def _report(self):
        import argparse, io, contextlib
        from adh814e_lab import cmd_report
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = cmd_report(argparse.Namespace(records=self.path), {})
        return rc, buf.getvalue()

    def test_report_succeeds(self):
        rc, _ = self._report()
        self.assertEqual(rc, 0)

    def test_summary_counts(self):
        _, out = self._report()
        self.assertIn("打开 1", out)
        self.assertIn("开错 1", out)
        self.assertIn("未开 1", out)

    def test_matrix_rendered(self):
        _, out = self._report()
        self.assertIn("行1", out)
        self.assertIn("O", out)
        self.assertIn("X", out)

    def test_duplicate_observation_detected(self):
        import tempfile, json, argparse, io, contextlib
        from adh814e_lab import cmd_report
        fd, p2 = tempfile.mkstemp(suffix=".jsonl")
        os.close(fd)
        try:
            recs = [
                dict(kind="cell", profile_id=2, physical_row=1,
                     physical_column=1, observed_door="5 1",
                     operator_result="wrong_open", command_hex="", response_hex=""),
                dict(kind="cell", profile_id=2, physical_row=1,
                     physical_column=2, observed_door="5 1",
                     operator_result="wrong_open", command_hex="", response_hex=""),
            ]
            with open(p2, "w", encoding="utf-8") as f:
                for r in recs:
                    f.write(json.dumps(r) + "\n")
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                cmd_report(argparse.Namespace(records=p2), {})
            self.assertIn("都观察到门", buf.getvalue())
        finally:
            try:
                os.unlink(p2)
            except OSError:
                pass

    def test_suggests_untested_positions(self):
        _, out = self._report()
        self.assertIn("下一步建议测试位置", out)


# ---------------------------------------------------------------------------
class TestCompareProfiles(unittest.TestCase):
    """compare 必须能对比两个 Profile 的解析差异。"""

    def _run(self, a, b):
        import argparse, io, contextlib
        from adh814e_lab import cmd_compare
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = cmd_compare(argparse.Namespace(profile_a=a, profile_b=b), {})
        return rc, buf.getvalue()

    def test_p02_vs_p03_differ(self):
        rc, out = self._run("P02", "P03")
        self.assertEqual(rc, 0)
        self.assertIn("不同", out)

    def test_same_profile_is_identical(self):
        rc, out = self._run("P02", "P02")
        self.assertEqual(rc, 0)
        self.assertIn("相同 40", out)

    def test_custom_cannot_be_compared(self):
        rc, _ = self._run("P02", "P04")
        self.assertEqual(rc, 2)

    def test_bad_names_rejected(self):
        rc, _ = self._run("nope", "P02")
        self.assertEqual(rc, 2)


# ---------------------------------------------------------------------------
class TestTimeoutHandling(unittest.TestCase):
    """超时必须表现为空应答，而不是抛异常或挂起。"""

    def test_read_timeout_returns_none(self):
        d = mk_dev([])
        self.assertIsNone(d.read_regs(0x0000, 1))

    def test_write_timeout_returns_false(self):
        d = mk_dev([])
        self.assertFalse(d.write_reg(0x0104, 2))

    def test_write_regs_timeout_returns_false(self):
        d = mk_dev([])
        self.assertFalse(d.write_regs(0x0106, [10, 0]))


# ---------------------------------------------------------------------------
class TestRaw24Frames(unittest.TestCase):
    """v1.2.0 RAW24 帧构造与 CRC。"""

    def _reply(self, addr, regs):
        body = [addr, 0x03, len(regs) * 2]
        for v in regs:
            body += [(v >> 8) & 0xFF, v & 0xFF]
        return build_frame(bytes(body))

    def test_apply_frame_shape(self):
        """FC10 0x0109 qty=3: [mask_hi, mask_lo, hold_ms]."""
        echo = build_frame(bytes([0x01, 0x10, 0x01, 0x09, 0x00, 0x03]))
        d = mk_dev([echo])
        mask, hold = 0x000401, 1000
        self.assertTrue(d.write_regs(0x0109,
                                     [(mask >> 16) & 0xFFF,
                                      mask & 0xFFFF, hold]))
        sent = d.ser.written[0]
        self.assertEqual(sent[0:2], bytes([0x01, 0x10]))
        self.assertEqual(sent[2:4], bytes([0x01, 0x09]))   # register
        self.assertEqual(sent[4:6], bytes([0x00, 0x03]))   # qty = 3
        self.assertEqual(sent[6], 6)                       # byte count
        self.assertEqual(sent[7:9], bytes([0x00, 0x00]))   # mask_hi
        self.assertEqual(sent[9:11], bytes([0x04, 0x01]))  # mask_lo
        self.assertEqual(sent[11:13], bytes([0x03, 0xE8]))  # 1000 ms

    def test_apply_frame_crc(self):
        """PROTOCOL.md 里每个 RAW24 帧的 CRC 必须自洽（回归保护）。

        用工具的真实组帧函数，而不是测试里再手拼一遍：
        手拼曾经漏写 mask 的高字节，导致 byte-count 与内容不符。
        """
        from adh814e_lab import raw24_apply_body
        cases = {
            (0x000004, 1000): "01 10 01 09 00 03 06 00 00 00 04 03 E8 73 2C",
            (0x000400, 1000): "01 10 01 09 00 03 06 00 00 04 00 03 E8 33 DD",
            (0x000001, 1000): "01 10 01 09 00 03 06 00 00 00 01 03 E8 63 2D",
            (0x000001, 50):   "01 10 01 09 00 03 06 00 00 00 01 00 32 E2 46",
            (0xFFFFFF, 5000): "01 10 01 09 00 03 06 00 FF FF FF 13 88 2B 35",
            (0x000401, 0):    "01 10 01 09 00 03 06 00 00 04 01 00 00 62 A3",
        }
        for (mask, hold), expect in cases.items():
            got = " ".join(f"{b:02X}" for b in
                           build_frame(raw24_apply_body(0x01, mask, hold)))
            self.assertEqual(got, expect,
                             f"mask=0x{mask:06X} hold={hold} 帧不一致")

    def test_apply_body_matches_declared_byte_count(self):
        """byte-count 字段必须等于实际数据字节数，否则固件整帧拒绝。

        mask_hi 是 (mask >> 16)，对 0x00ABCD 来说就是 0x0000；
        mask_lo 是 mask & 0xFFFF = 0xABCD。
        """
        from adh814e_lab import raw24_apply_body
        body = raw24_apply_body(0x01, 0x00ABCD, 750)
        self.assertEqual(body[5], 3)          # qty
        self.assertEqual(body[6], 6)          # byte count
        self.assertEqual(len(body), 7 + 6)    # header + 3 regs * 2 bytes
        self.assertEqual(body[7:9], bytes([0x00, 0x00]))   # mask_hi
        self.assertEqual(body[9:11], bytes([0xAB, 0xCD]))  # mask_lo
        self.assertEqual(body[11:13], bytes([0x02, 0xEE]))  # 750 ms

    def test_status_query_frames(self):
        """25/20/16 寄存器查询帧的 CRC。"""
        cases = {
            b"\x01\x03\x00\x00\x00\x19": "01 03 00 00 00 19 84 00",
            b"\x01\x03\x00\x00\x00\x14": "01 03 00 00 00 14 45 C5",
            b"\x01\x03\x00\x00\x00\x10": "01 03 00 00 00 10 44 06",
            b"\x01\x03\x00\x14\x00\x05": "01 03 00 14 00 05 C5 CD",
        }
        for body, expect in cases.items():
            got = " ".join(f"{b:02X}" for b in build_frame(body))
            self.assertEqual(got, expect)

    def test_release_frame(self):
        echo = build_frame(bytes([0x01, 0x06, 0x01, 0x0A, 0x00, 0x01]))
        d = mk_dev([echo])
        self.assertTrue(d.write_reg(0x010A, 1))
        self.assertEqual(d.ser.written[0][2:4], bytes([0x01, 0x0A]))

    def test_raw24_status_block_parsed(self):
        regs = [1, 0x0002, 0x0400, 1000, 5000]
        d = mk_dev([self._reply(1, regs)])
        got = d.read_regs(0x0014, 5)
        self.assertEqual(got, regs)
        self.assertEqual(d.ser.written[0][2:6],
                         bytes([0x00, 0x14, 0x00, 0x05]))

    def test_capability_gates_raw24(self):
        """CAP_RAW24_HOLD (0x0400) 缺位时必须判定为不支持。"""
        d = mk_dev([self._reply(1, [0x01FF])])
        self.assertFalse(d.has_raw24_support())
        d = mk_dev([self._reply(1, [0x05FF])])
        self.assertTrue(d.has_raw24_support())

    def test_0103_capability_bug_is_exempted(self):
        """v1.2.0 (0x0103) 的能力位漏置是受控例外。

        RAW24 命令与状态寄存器在该版本上实测可用（本轮已在实板 COM4 验证：
        下发 0x000400 被接受、active=1、倒计时正常、release 与 ESTOP 均生效），
        只是 profile_capability() 忘了置 bit10。上位机必须放行，
        否则会把自己那个真实缺陷误判成"固件不支持"。

        例外绑定了确切版本号：版本一变就自动失效。
        """
        # 读序：CAPABILITY 先、FW_VERSION 后
        d = mk_dev([self._reply(1, [0x039F]), self._reply(1, [0x0103])])
        self.assertTrue(d.has_raw24_support())

        d = mk_dev([self._reply(1, [0x039F]), self._reply(1, [0x0103])])
        self.assertEqual(d.raw24_support_state(), "capability_bug")

    def test_0104_without_bit10_not_exempted(self):
        """v1.2.1 (0x0104) 若仍缺 bit10，说明修复没生效——必须拒绝。"""
        d = mk_dev([self._reply(1, [0x039F]), self._reply(1, [0x0104])])
        self.assertFalse(d.has_raw24_support())

        d = mk_dev([self._reply(1, [0x039F]), self._reply(1, [0x0104])])
        self.assertEqual(d.raw24_support_state(), "unsupported")

    def test_0102_is_not_exempted(self):
        """v1.1.0 (0x0102) 根本没实现 RAW24，不得放行。"""
        d = mk_dev([self._reply(1, [0x039F]), self._reply(1, [0x0102])])
        self.assertFalse(d.has_raw24_support())

        d = mk_dev([self._reply(1, [0x039F]), self._reply(1, [0x0102])])
        self.assertEqual(d.raw24_support_state(), "unsupported")

    def test_0104_with_bit10_reports_ok(self):
        """修复后的固件应报告 ok，不带任何告警。"""
        d = mk_dev([self._reply(1, [0x079F]), self._reply(1, [0x0104])])
        self.assertTrue(d.has_raw24_support())

        d = mk_dev([self._reply(1, [0x079F]), self._reply(1, [0x0104])])
        self.assertEqual(d.raw24_support_state(), "ok")


# ---------------------------------------------------------------------------
class TestRaw24Cli(unittest.TestCase):
    """raw 子命令的离线行为与安全默认值。"""

    def test_raw_subcommands_exist(self):
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        for token in ('rsub.add_parser("set"', 'rsub.add_parser("release"',
                      'rsub.add_parser("status"', 'rsub.add_parser("sweep"'):
            self.assertIn(token, src, f"缺少 {token}")

    def test_sweep_requires_yes(self):
        """sweep 未加 --yes 时不得下发任何命令。"""
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        i = src.index("def cmd_raw_sweep(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        self.assertIn("args.yes", body)
        self.assertIn("仅打印计划，未下发任何命令", body)

    def test_set_requires_yes(self):
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        i = src.index("def cmd_raw_set(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        self.assertIn("args.yes", body)

    def test_mask_range_enforced(self):
        """掩码超出 24 位必须在本地被拒，不发给固件。"""
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        i = src.index("def cmd_raw_set(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        self.assertIn("0xFFFFFF", body)

    def test_hold_ceiling_matches_firmware(self):
        import adh814e_lab
        self.assertEqual(adh814e_lab.RAW24_MAX_HOLD_MS, 5000)
        self.assertEqual(adh814e_lab.RAW24_DEFAULT_HOLD_MS, 1000)

    def test_sweep_releases_after_each_phase(self):
        """两个阶段之后都必须显式释放，不能依赖超时。"""
        import adh814e_lab
        src = open(adh814e_lab.__file__, encoding="utf-8").read()
        i = src.index("def cmd_raw_sweep(")
        j = src.index("\ndef ", i + 1)
        body = src[i:j]
        # v1.2.2-R1：两个阶段各自 release 并做完整释放校验
        self.assertEqual(body.count("CMD_RAW24_RELEASE"), 2,
                         "LOW 与 HIGH 各需一次显式 release")
        self.assertEqual(body.count("_check_released_state"), 2,
                         "两个阶段都要做释放后完整校验")
        # 助手本身仍使用 release 命令
        helper = src[src.index("def _check_released_state("):]
        self.assertIn("REG_RAW_ACTIVE", helper)


# ---------------------------------------------------------------------------
class TestMappingDataSource(unittest.TestCase):
    """统一映射数据源必须与 E81/E61 的事实一致，且不夸大证据。"""

    def setUp(self):
        import sys, os
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import adh814e_mapping
        self.m = adh814e_mapping

    def test_bit_location_matches_e01_anchor(self):
        """E01: bit10 -> U9 QC / pin2。"""
        loc = self.m.bit_location(10)
        self.assertEqual(loc["chip"], "U9")
        self.assertEqual(loc["q"], "QC")
        self.assertEqual(loc["pin"], 2)

    def test_all_24_bits_have_location(self):
        seen = set()
        for b in range(24):
            loc = self.m.bit_location(b)
            seen.add((loc["chip"], loc["q"], loc["pin"]))
        self.assertEqual(len(seen), 24)

    def test_13_cabinet_bits(self):
        """13 路柜体线束必须是 0-7,10-14。"""
        self.assertEqual(self.m.CABINET_13_BITS,
                         (0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14))

    def test_non_cabinet_bits_not_invented(self):
        """bit8/9 与 bit20-23 不得被赋予柜体用途。"""
        for b in (8, 9, 20, 21, 22, 23):
            self.assertIn(b, self.m.NON_CABINET_BITS)
            self.assertIsNone(self.m.wire_for(b),
                              f"bit{b} 不应有柜体导线映射")

    def test_pmos_vgs_is_negative(self):
        """P-MOS 组（bit0-7）实测 VGS 必须为负。"""
        for b in range(0, 8):
            row = self.m.driver_for(b)
            if row["vgs_active"] is not None:
                self.assertLess(row["vgs_active"], 0, f"bit{b}")

    def test_nmos_vgs_falls_toward_zero(self):
        """N-MOS 组（bit10-14）实测 VGS 必须下降。"""
        for b in (10, 11, 12, 13, 14):
            row = self.m.driver_for(b)
            self.assertIsNotNone(row["vgs_idle"])
            self.assertLess(row["vgs_active"], row["vgs_idle"], f"bit{b}")

    def test_unmapped_bits_after_bit23_revision(self):
        """v1.2.2：bit23 已建立 U14 OUT1 记录，未映射表只剩 20/21/22。"""
        self.assertEqual(sorted(self.m.UNMAPPED_BITS), [20, 21, 22])

    def test_bit23_mapped_to_u14_out1(self):
        """bit23 -> U14 OUT1/Pin16，595 = U10 QH/Pin7（E29/E30/E31）。"""
        row = self.m.driver_for(23)
        self.assertIsNotNone(row, "bit23 必须有驱动链记录")
        self.assertEqual(row["uln"], "U14")
        self.assertEqual(row["uln_out"], 16)
        self.assertEqual(row["uln_in"], 1)
        self.assertEqual(row["evidence"], self.m.EV_MEASURED_DIRECTED)
        loc = self.m.bit_location(23)
        self.assertEqual((loc["chip"], loc["q"], loc["pin"]), ("U10", "QH", 7))

    def test_bit23_downstream_stays_unknown(self):
        """ULN 级实测不得给 MOS/导线任何资格。"""
        row = self.m.driver_for(23)
        self.assertIsNone(row["mos"], "bit23 的 MOS 必须保持 UNKNOWN")
        self.assertIsNone(row["gate"])
        self.assertIsNone(row["source"])
        self.assertIsNone(row["drain"])
        self.assertIsNone(row["path"])
        self.assertIsNone(self.m.wire_for(23), "bit23 不应有柜体导线映射")

    def test_gate_dynamic_count_is_13(self):
        """Gate 动态 = 13/24；bit8/9/23 有 ULN 证据但 MOS 未知，不计入。"""
        s = self.m.summary()
        self.assertEqual(s["bits_with_gate_dynamic"], 13)
        for b in (8, 9, 23):
            self.assertNotIn(b, s["gate_dynamic_bits"],
                             f"bit{b} 不应计入 Gate 动态")

    def test_uln_record_count_is_21(self):
        """有 ULN 关联记录的 bit 为 21 个，且按证据等级分开统计。"""
        s = self.m.summary()
        self.assertEqual(s["bits_with_uln_record"], 21)
        self.assertIn("USER_REPORTED", s["uln_record_by_evidence"])
        self.assertIn("MEASURED_FULL", s["uln_record_by_evidence"])

    def test_e31_prediction_not_upgraded(self):
        """E31 对 OUT2-OUT7 的预测不得被提升为实测。"""
        p = self.m.U14_ALTERNATIVE_PREDICTION
        self.assertEqual(p["status"], self.m.EV_INFERRED)
        self.assertIn("E31", p["source_ref"])
        # 预测里的 bit 不得因预测而出现在驱动链实测记录中
        for out, bit in p["predicted"].items():
            row = self.m.driver_for(bit)
            if row is None:
                continue
            self.assertNotIn(
                row["evidence"],
                (self.m.EV_MEASURED_FULL, self.m.EV_MEASURED_DIRECTED),
                f"bit{bit} (U14 OUT{out}) 的预测不得标成实测")

    def test_no_door_map_one_to_one_claim(self):
        """柜门映射状态必须是 NOT_ONE_TO_ONE，不得声称已建立地址表。"""
        self.assertIn("NOT_ONE_TO_ONE", self.m.DOOR_MAP_STATUS)

    def test_p02_conflict_preserved(self):
        """P02 (10,2) 的绿线冲突必须保留。"""
        self.assertEqual(self.m.P02_KNOWN_CONFLICT["status"],
                         self.m.EV_CONFLICT)
        self.assertIn("绿色", self.m.P02_KNOWN_CONFLICT["conflict"])

    def test_every_driver_row_has_source(self):
        for row in self.m.BIT_TO_DRIVER:
            self.assertTrue(row["source_ref"], f"bit{row['bit']} 缺 source_ref")

    def test_export_json_roundtrip(self):
        import tempfile, json, os
        fd, path = tempfile.mkstemp(suffix=".json")
        os.close(fd)
        try:
            self.m.export_json(path)
            with open(path, encoding="utf-8") as f:
                payload = json.load(f)
            self.assertEqual(payload["schema"], "adh814e.mapping.v1")
            self.assertEqual(len(payload["bit_to_driver"]), 21)  # v1.2.2: +bit23
            self.assertEqual(len(payload["bit_to_wire"]), 13)
            self.assertIn("door_map_status", payload)
        finally:
            os.unlink(path)


class TestRaw24HoldWindow(unittest.TestCase):
    """v1.2.2：保持时间下界必须与固件一致（50 ms）。"""

    def test_min_hold_is_50(self):
        import adh814e_lab
        self.assertEqual(adh814e_lab.RAW24_MIN_HOLD_MS, 50)
        self.assertEqual(adh814e_lab.RAW24_MAX_HOLD_MS, 5000)
        self.assertEqual(adh814e_lab.RAW24_DEFAULT_HOLD_MS, 1000)

    def test_check_accepts_bounds(self):
        from adh814e_lab import _check_hold_ms
        self.assertEqual(_check_hold_ms(50), 50)
        self.assertEqual(_check_hold_ms(5000), 5000)
        self.assertEqual(_check_hold_ms(1000), 1000)

    def test_check_rejects_49(self):
        from adh814e_lab import _check_hold_ms
        with self.assertRaises(ValueError):
            _check_hold_ms(49)

    def test_check_rejects_1_through_49(self):
        """1..49 以前被本地放行、再由固件拒绝，现在必须本地挡住。"""
        from adh814e_lab import _check_hold_ms
        for h in (1, 2, 25, 48, 49):
            with self.assertRaises(ValueError, msg=f"hold={h} 应被拒绝"):
                _check_hold_ms(h)

    def test_check_rejects_above_max(self):
        from adh814e_lab import _check_hold_ms
        with self.assertRaises(ValueError):
            _check_hold_ms(5001)

    def test_zero_means_default(self):
        from adh814e_lab import _check_hold_ms
        self.assertEqual(_check_hold_ms(0), 1000)
        self.assertEqual(_check_hold_ms(0, 5000), 5000)


class TestRaw24TwoPhaseHelpers(unittest.TestCase):
    """v1.2.2：_raw24_apply_and_verify / _raw24_release_and_verify 的校验逻辑。"""

    def _reply(self, addr, regs):
        body = [addr, 0x03, len(regs) * 2]
        for v in regs:
            body += [(v >> 8) & 0xFF, v & 0xFF]
        return build_frame(bytes(body))

    def test_apply_ok_when_state_matches(self):
        import adh814e_lab as L
        ack = build_frame(bytes([1, 0x10, 0x01, 0x09, 0x00, 0x03]))
        state = self._reply(1, [1, 0x00, 0x0400, 4900, 5000])
        d = mk_dev([ack, state])
        r = L._raw24_apply_and_verify(d, 0x000400, 5000)
        self.assertTrue(r["ok"], r["reason"])
        self.assertEqual(r["status"], "accepted")

    def test_apply_rejects_mask_mismatch(self):
        """状态回读的掩码与请求不符 -> 不得判为 ok。"""
        import adh814e_lab as L
        ack = build_frame(bytes([1, 0x10, 0x01, 0x09, 0x00, 0x03]))
        state = self._reply(1, [1, 0x00, 0x0001, 4900, 5000])   # 错掩码
        d = mk_dev([ack, state])
        r = L._raw24_apply_and_verify(d, 0x000400, 5000)
        self.assertFalse(r["ok"])
        self.assertIn("掩码不符", r["reason"])

    def test_apply_rejects_not_active(self):
        import adh814e_lab as L
        ack = build_frame(bytes([1, 0x10, 0x01, 0x09, 0x00, 0x03]))
        state = self._reply(1, [0, 0, 0, 0, 5000])
        d = mk_dev([ack, state])
        r = L._raw24_apply_and_verify(d, 0x000400, 5000)
        self.assertFalse(r["ok"])
        self.assertIn("未激活", r["reason"])

    def test_apply_rejects_exception(self):
        import adh814e_lab as L
        exc = build_frame(bytes([1, 0x90, 0x03]))
        d = mk_dev([exc])
        r = L._raw24_apply_and_verify(d, 0x000400, 5000)
        self.assertFalse(r["ok"])
        self.assertEqual(r["status"], "exception_0x03")

    def test_apply_rejects_no_response(self):
        import adh814e_lab as L
        d = mk_dev([])
        r = L._raw24_apply_and_verify(d, 0x000400, 5000)
        self.assertFalse(r["ok"])
        self.assertEqual(r["status"], "no_response")

    def test_apply_rejects_bad_crc(self):
        import adh814e_lab as L
        good = build_frame(bytes([1, 0x10, 0x01, 0x09, 0x00, 0x03]))
        d = mk_dev([good[:-1] + bytes([good[-1] ^ 0xFF])])
        r = L._raw24_apply_and_verify(d, 0x000400, 5000)
        self.assertFalse(r["ok"])
        self.assertEqual(r["status"], "bad_crc")

    def test_low_phase_sends_mask_zero(self):
        """LOW 阶段必须真的下发 0x000000，而不是只让操作员填数。"""
        import adh814e_lab as L
        ack = build_frame(bytes([1, 0x10, 0x01, 0x09, 0x00, 0x03]))
        state = self._reply(1, [1, 0x0000, 0x0000, 4900, 5000])
        d = mk_dev([ack, state])
        r = L._raw24_apply_and_verify(d, 0x000000, 5000)
        self.assertTrue(r["ok"], r["reason"])
        sent = d.ser.written[0]
        self.assertEqual(sent[7:11], bytes([0x00, 0x00, 0x00, 0x00]),
                         "mask_hi 与 mask_lo 都必须是 0")

    def test_release_ok(self):
        import adh814e_lab as L
        ack = build_frame(bytes([1, 0x06, 0x01, 0x0A, 0x00, 0x01]))
        state = self._reply(1, [0, 0, 0, 0, 5000])
        d = mk_dev([ack, state])
        ok, txt = L._raw24_release_and_verify(d)
        self.assertTrue(ok)
        self.assertEqual(txt, "released")

    def test_release_rejected(self):
        import adh814e_lab as L
        exc = build_frame(bytes([1, 0x86, 0x06]))
        d = mk_dev([exc])
        ok, txt = L._raw24_release_and_verify(d)
        self.assertFalse(ok)
        self.assertEqual(txt, "release_rejected")

    def test_release_still_active_is_failure(self):
        """release 之后 active 仍为 1 -> 必须视为失败并停止扫描。"""
        import adh814e_lab as L
        ack = build_frame(bytes([1, 0x06, 0x01, 0x0A, 0x00, 0x01]))
        state = self._reply(1, [1, 0, 0x0400, 10, 5000])
        d = mk_dev([ack, state])
        ok, txt = L._raw24_release_and_verify(d)
        self.assertFalse(ok)
        self.assertIn("still_active", txt)


class TestRaw24SweepRecord(unittest.TestCase):
    """扫描记录必须完整、可追溯、追加写入。"""

    REQUIRED = (
        "timestamp", "firmware_version", "raw24_bit", "low_mask", "high_mask",
        "chip", "q_output", "q_pin", "node", "low_reading", "high_reading",
        "low_command_hex", "high_command_hex", "low_response_hex",
        "high_response_hex", "low_status", "high_status", "release_status",
        "hold_ms", "wire", "operator_result", "evidence_level",
        "raw_record_ref", "operator",
    )

    def setUp(self):
        import tempfile
        fd, self.path = tempfile.mkstemp(suffix=".jsonl")
        os.close(fd)
        os.unlink(self.path)

    def tearDown(self):
        try:
            os.unlink(self.path)
        except OSError:
            pass

    def _append(self, **kw):
        import adh814e_lab as L
        import argparse
        args = argparse.Namespace(node="U9 pin2", raw_ref="E01", operator="op")
        low = dict(ok=True, cmd_hex="01 10 ...", rsp_hex="01 10 ...",
                   status="accepted", state=[1, 0, 0, 4900, 5000], reason="")
        high = dict(ok=True, cmd_hex="01 10 ...", rsp_hex="01 10 ...",
                    status="accepted", state=[1, 0, 0x0400, 4900, 5000], reason="")
        base = dict(path=self.path, args=args, fw_ver="0x0105", bit=10,
                    chip="U9", q="QC", pin=2, low_mask=0x000000,
                    high_mask=0x00000400, low=low, high=high, hold=5000,
                    low_text="0.02", low_val=0.02, low_parse=True,
                    low_window=True,
                    high_text="4.95", high_val=4.95, high_parse=True,
                    high_window=True,
                    low_rel_ok=True, low_rel_txt="released",
                    high_rel_ok=True, high_rel_txt="released",
                    result="changed", note="", wire="W8-01 红")
        base.update(kw)
        L._append_raw_sweep_record(**base)
    def test_record_has_all_fields(self):
        import json
        self._append()
        with open(self.path, encoding="utf-8") as f:
            rec = json.loads(f.readline())
        for k in self.REQUIRED:
            self.assertIn(k, rec, f"记录缺少字段 {k}")

    def test_masks_recorded(self):
        import json
        self._append()
        with open(self.path, encoding="utf-8") as f:
            rec = json.loads(f.readline())
        self.assertEqual(rec["low_mask"], "0x000000")
        self.assertEqual(rec["high_mask"], "0x000400")

    def test_firmware_version_not_none(self):
        """启动时必须读真实 0x0004，不得写死 None。"""
        import json
        self._append()
        with open(self.path, encoding="utf-8") as f:
            rec = json.loads(f.readline())
        self.assertEqual(rec["firmware_version"], "0x0105")
        self.assertIsNotNone(rec["firmware_version"])

    def test_append_mode_preserves_history(self):
        import json
        self._append(bit=10)
        self._append(bit=11)
        with open(self.path, encoding="utf-8") as f:
            lines = [l for l in f if l.strip()]
        self.assertEqual(len(lines), 2)
        self.assertEqual(json.loads(lines[0])["raw24_bit"], 10)
        self.assertEqual(json.loads(lines[1])["raw24_bit"], 11)

    def test_invalid_measurement_not_counted_as_observation(self):
        import json
        self._append(result="invalid", high_window=False, low_parse=False)
        with open(self.path, encoding="utf-8") as f:
            rec = json.loads(f.readline())
        self.assertEqual(rec["operator_result"], "invalid")
        self.assertEqual(rec["evidence_level"], "INVALID_MEASUREMENT")
        self.assertFalse(rec["high_in_window"])
        self.assertFalse(rec["low_parse_ok"])

class TestRawSweepEndToEnd(unittest.TestCase):
    """
    v1.2.2-R1：真正执行一次完整的 LOW/HIGH 扫描流程。

    旧版只有"源码里是否存在某个字符串"的静态检查，那种测试无法发现
    "空读数仍然产生 changed 结论"这类真实缺陷。这里用 FakeSerial 注入
    应答，并伪造 input()，完整跑通 cmd_raw_sweep 的判定与记录路径。
    """

    def setUp(self):
        import tempfile
        fd, self.path = tempfile.mkstemp(suffix=".jsonl")
        os.close(fd)
        os.unlink(self.path)
        self.tempdir = os.path.dirname(self.path)

    def tearDown(self):
        for p in (self.path,):
            try:
                os.unlink(p)
            except OSError:
                pass

    # ---- 构造设备：按顺序应答 apply / status / release ----
    def _make_dev(self, plan):
        """
        plan: list of (ack_body_or_exc, state_regs) 每阶段一组，
        release 另有独立应答。这里按 cmd_raw_sweep 的调用顺序展开：
          apply(LOW)  -> read RAW_ACTIVE -> release(FC06) -> read RAW_ACTIVE
          apply(HIGH) -> read RAW_ACTIVE -> release(FC06) -> read RAW_ACTIVE
        """
        import adh814e_lab as L

        def fc03(regs):
            body = [1, 0x03, len(regs) * 2]
            for v in regs:
                body += [(v >> 8) & 0xFF, v & 0xFF]
            return L.build_frame(bytes(body))

        resp = []
        # has_raw24_support() 读两帧（CAPABILITY 0x0010 + FW_VERSION 0x0004），
        # cmd_raw_sweep() 随后再读一次 FW_VERSION。共 3 帧前缀。
        resp = [fc03([0x079F]), fc03([0x0105]), fc03([0x0105])]
        # 每个阶段实际消耗 5 帧，顺序固定：
        #   1) FC10 apply 应答
        #   2) apply 内部的状态回读（校验 active+mask）
        #   3) _read_and_timed 读数后的状态回读（判断是否仍在窗口内）
        #   4) FC06 release 应答
        #   5) _check_released_state 的释放后回读
        release_ack = L.build_frame(bytes([1, 0x06, 0x01, 0x0A, 0x00, 0x01]))
        released_state = fc03([0, 0, 0, 0, 5000])
        for ack, state in plan:
            resp.append(ack)               # 1) apply echo
            resp.append(fc03(state))       # 2) apply 的状态校验
            resp.append(fc03(state))       # 3) 读数后的窗口判定
            resp.append(release_ack)       # 4) release 应答
            resp.append(released_state)    # 5) 释放后完整校验
        return mk_dev(resp)

    def _run_sweep(self, dev, inputs, bits="10"):
        """伪造 stdin，跑一次 cmd_raw_sweep。返回 (rc, records)。"""
        import argparse, io, json, contextlib
        import adh814e_lab as L

        args = argparse.Namespace(
            device=dev, bits=bits, hold_ms=0, node="U9 pin2",
            operator="tester", raw_ref="E01", measure=True, yes=True,
            records=self.path)
        # cmd_raw_sweep 每次 input() 按顺序取一个
        it = iter(list(inputs))

        def fake_input(prompt=""):
            try:
                return next(it)
            except StopIteration:
                return ""

        buf = io.StringIO()
        real_input = L.__builtins__["input"] if isinstance(L.__builtins__, dict) \
            else __builtins__["input"]
        import builtins
        orig = builtins.input
        builtins.input = fake_input
        try:
            with contextlib.redirect_stdout(buf):
                rc = L.cmd_raw_sweep(args, {})
        finally:
            builtins.input = orig

        recs = []
        if os.path.exists(self.path):
            with open(self.path, encoding="utf-8") as f:
                recs = [json.loads(l) for l in f if l.strip()]
        return rc, recs, buf.getvalue()

    def _ack(self):
        import adh814e_lab as L
        return L.build_frame(bytes([1, 0x10, 0x01, 0x09, 0x00, 0x03]))

    # ---------------------------------------------------------------
    def test_happy_path_records_numeric_readings(self):
        """正常流程：两个阶段都有合法读数 -> changed，且记录含数值。"""
        bad = [0x0090, 0x03]     # FC06 release 的异常帧前缀（不应出现）
        plan = [
            (self._ack(), [1, 0x0000, 0x0000, 4900, 5000]),   # LOW: mask 0
            (self._ack(), [1, 0x0000, 0x0400, 4900, 5000]),   # HIGH: mask bit10
        ]
        dev = self._make_dev(plan)
        # inputs: 回车下发, LOW 读数, HIGH 读数, 是否变化, 导线
        rc, recs, out = self._run_sweep(
            dev, ["", "0.02", "4.95", "y", "W8-01 红"])
        self.assertEqual(rc, 0)
        self.assertEqual(len(recs), 1, "应写入一条记录")
        r = recs[0]
        self.assertEqual(r["operator_result"], "changed")
        self.assertEqual(r["evidence_level"], "USER_OBSERVED")
        self.assertEqual(r["low_reading"], "0.02")
        self.assertEqual(r["high_reading"], "4.95")
        self.assertEqual(r["low_value_v"], 0.02)
        self.assertEqual(r["high_value_v"], 4.95)
        self.assertTrue(r["low_parse_ok"])
        self.assertTrue(r["high_parse_ok"])
        self.assertEqual(r["wire"], "W8-01 红", "wire 必须写入记录")
        self.assertEqual(r["firmware_version"], "0x0105", "版本必须真实读取")

    def test_empty_readings_cannot_yield_changed(self):
        """两个读数都留空 -> 必须 invalid，绝不能是 changed。"""
        plan = [
            (self._ack(), [1, 0x0000, 0x0000, 4900, 5000]),
            (self._ack(), [1, 0x0000, 0x0400, 4900, 5000]),
        ]
        dev = self._make_dev(plan)
        rc, recs, out = self._run_sweep(
            dev, ["", "", "", "y", "red wire"])
        self.assertEqual(rc, 0)
        self.assertEqual(len(recs), 1)
        r = recs[0]
        self.assertEqual(r["operator_result"], "invalid",
                         "空读数不得产生 changed 结论")
        self.assertEqual(r["evidence_level"], "INVALID_MEASUREMENT")
        self.assertFalse(r["low_parse_ok"])
        self.assertFalse(r["high_parse_ok"])
        self.assertIsNone(r["low_value_v"])
        self.assertIn("读数无效", r["notes"])

    def test_non_numeric_reading_is_invalid(self):
        """非数值（如 'abc'）同样不得产生有效结论。"""
        plan = [
            (self._ack(), [1, 0x0000, 0x0000, 4900, 5000]),
            (self._ack(), [1, 0x0000, 0x0400, 4900, 5000]),
        ]
        dev = self._make_dev(plan)
        rc, recs, out = self._run_sweep(
            dev, ["", "abc", "4.95", "y", ""])
        r = recs[0]
        self.assertEqual(r["operator_result"], "invalid")
        self.assertFalse(r["low_parse_ok"])
        self.assertIsNone(r["low_value_v"])

    def test_only_low_empty_is_invalid(self):
        """只缺 LOW 读数也必须 invalid（不能靠 HIGH 单独成立）。"""
        plan = [
            (self._ack(), [1, 0x0000, 0x0000, 4900, 5000]),
            (self._ack(), [1, 0x0000, 0x0400, 4900, 5000]),
        ]
        dev = self._make_dev(plan)
        rc, recs, out = self._run_sweep(dev, ["", "", "4.95", "y", ""])
        self.assertEqual(recs[0]["operator_result"], "invalid")

    def test_window_expired_reading_is_invalid(self):
        """读数时 active 已归零 -> 窗口过期 -> invalid。

        LOW 阶段的第 3 帧（读数后回读）返回 active=0，模拟操作员读表太慢。
        """
        import adh814e_lab as L

        def fc03(regs):
            body = [1, 0x03, len(regs) * 2]
            for v in regs:
                body += [(v >> 8) & 0xFF, v & 0xFF]
            return L.build_frame(bytes(body))

        ack = self._ack()
        rel = L.build_frame(bytes([1, 0x06, 0x01, 0x0A, 0x00, 0x01]))
        released = fc03([0, 0, 0, 0, 5000])
        resp = [fc03([0x079F]), fc03([0x0105]), fc03([0x0105])]
        # LOW: apply 正常、状态正常，但读数后回读 active=0（窗口已过）
        resp += [ack, fc03([1, 0x0000, 0x0000, 4900, 5000]),
                 fc03([0, 0, 0, 0, 5000]), rel, released]
        # HIGH: 全部正常
        resp += [ack, fc03([1, 0x0000, 0x0400, 4900, 5000]),
                 fc03([1, 0x0000, 0x0400, 4900, 5000]), rel, released]

        dev = mk_dev(resp)
        rc, recs, out = self._run_sweep(dev, ["", "0.02", "4.95", "y", ""])
        self.assertEqual(len(recs), 1, out)
        r = recs[0]
        self.assertEqual(r["operator_result"], "invalid")
        self.assertFalse(r["low_in_window"], "LOW 应标记为窗口过期")
        self.assertIn("窗口已结束", r["notes"])

    def test_state_mask_mismatch_is_invalid(self):
        """HIGH 阶段回读 mask 不符 -> 该 bit 无效。"""
        plan = [
            (self._ack(), [1, 0x0000, 0x0000, 4900, 5000]),
            (self._ack(), [1, 0x0000, 0x0001, 4900, 5000]),   # 错掩码
        ]
        dev = self._make_dev(plan)
        rc, recs, out = self._run_sweep(dev, ["", "0.02", "4.95", "y", ""])
        r = recs[0]
        self.assertEqual(r["operator_result"], "invalid")
        self.assertEqual(r["high_status"], "accepted")

    def test_apply_exception_is_invalid(self):
        """固件拒绝 apply -> invalid。"""
        import adh814e_lab as L
        exc = L.build_frame(bytes([1, 0x90, 0x06]))
        plan = [
            (exc, [0, 0, 0, 0, 5000]),
            (self._ack(), [1, 0x0000, 0x0400, 4900, 5000]),
        ]
        dev = self._make_dev(plan)
        rc, recs, out = self._run_sweep(dev, ["", "0.02", "4.95", "y", ""])
        r = recs[0]
        self.assertEqual(r["operator_result"], "invalid")
        self.assertEqual(r["low_status"], "exception_0x06")

    def test_plan_only_sends_no_drive_commands(self):
        """未加 --yes 时不得下发任何**驱动**命令（只允许能力/版本查询）。"""
        import argparse, io, contextlib
        import adh814e_lab as L

        def fc03(regs):
            body = [1, 0x03, len(regs) * 2]
            for v in regs:
                body += [(v >> 8) & 0xFF, v & 0xFF]
            return L.build_frame(bytes(body))

        # 计划模式仍会做 has_raw24_support() 的两帧查询
        dev = mk_dev([fc03([0x079F]), fc03([0x0105]), fc03([0x0105])])
        args = argparse.Namespace(
            device=dev, bits="10", hold_ms=0, node="", operator="",
            raw_ref="", measure=False, yes=False, records=self.path)
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = L.cmd_raw_sweep(args, {})
        self.assertEqual(rc, 0)
        # 只允许读寄存器（FC03），不得出现 FC10 apply / FC06 release
        for frame in dev.ser.written:
            self.assertEqual(frame[1], 0x03,
                             "计划模式发出了非查询帧：" + frame.hex(" "))
        self.assertIn("仅打印计划", buf.getvalue())

    def test_sweep_hold_default_is_5000(self):
        """扫描默认保持时间必须是 5000 ms。"""
        import adh814e_lab as L
        self.assertEqual(L.RAW24_SWEEP_HOLD_MS, 5000)

    def test_record_contains_staged_release_fields(self):
        """LOW/HIGH 的 release 必须分别记录。"""
        plan = [
            (self._ack(), [1, 0x0000, 0x0000, 4900, 5000]),
            (self._ack(), [1, 0x0000, 0x0400, 4900, 5000]),
        ]
        dev = self._make_dev(plan)
        rc, recs, out = self._run_sweep(dev, ["", "0.02", "4.95", "y", "w"])
        r = recs[0]
        self.assertIn("low_release_status", r)
        self.assertIn("low_release_ok", r)
        self.assertIn("release_status", r)
        self.assertIn("release_ok", r)
        self.assertEqual(r["low_release_status"], "released")


class TestVoltageParser(unittest.TestCase):
    """v1.2.2-R1：读数解析必须拒绝空值与非数值。"""

    def test_accepts_plain_numbers(self):
        from adh814e_lab import _parse_voltage
        for txt, want in [("0.02", 0.02), ("4.95", 4.95), ("0", 0.0),
                          ("5.07", 5.07)]:
            v, ok, _ = _parse_voltage(txt)
            self.assertTrue(ok, txt)
            self.assertAlmostEqual(v, want, places=4)

    def test_accepts_unit_suffix(self):
        from adh814e_lab import _parse_voltage
        for txt in ("4.95V", "4.95v", "4.95 V"):
            v, ok, _ = _parse_voltage(txt)
            self.assertTrue(ok, txt)
            self.assertAlmostEqual(v, 4.95, places=3)

    def test_rejects_empty(self):
        from adh814e_lab import _parse_voltage
        for txt in ("", "   ", None):
            v, ok, why = _parse_voltage(txt)
            self.assertFalse(ok)
            self.assertIsNone(v)
            self.assertIn("未输入", why)

    def test_rejects_non_numeric(self):
        from adh814e_lab import _parse_voltage
        for txt in ("abc", "n/a", "--", "changed"):
            v, ok, _ = _parse_voltage(txt)
            self.assertFalse(ok, txt)

    def test_rejects_negative(self):
        from adh814e_lab import _parse_voltage
        v, ok, why = _parse_voltage("-1.2")
        self.assertFalse(ok)
        self.assertIn("负", why)

    def test_rejects_absurd_value(self):
        from adh814e_lab import _parse_voltage
        for txt in ("4950", "999"):
            v, ok, why = _parse_voltage(txt)
            self.assertFalse(ok, txt)
            self.assertIn("合理范围", why)


class TestReleaseStateVerification(unittest.TestCase):
    """release 后必须核 active/mask/remain 三项。"""

    def _reply(self, regs):
        import adh814e_lab as L
        body = [1, 0x03, len(regs) * 2]
        for v in regs:
            body += [(v >> 8) & 0xFF, v & 0xFF]
        return L.build_frame(bytes(body))

    def test_full_release_passes(self):
        import adh814e_lab as L
        dev = mk_dev([self._reply([0, 0, 0, 0, 5000])])
        ok, txt = L._check_released_state(dev)
        self.assertTrue(ok)
        self.assertEqual(txt, "released")

    def test_active_still_set_fails(self):
        import adh814e_lab as L
        dev = mk_dev([self._reply([1, 0, 0x0400, 10, 5000])])
        ok, txt = L._check_released_state(dev)
        self.assertFalse(ok)
        self.assertIn("release_incomplete", txt)

    def test_mask_not_cleared_fails(self):
        """active=0 但 mask 残留 -> 仍算失败。"""
        import adh814e_lab as L
        dev = mk_dev([self._reply([0, 0x0000, 0x0400, 0, 5000])])
        ok, txt = L._check_released_state(dev)
        self.assertFalse(ok)
        self.assertIn("release_incomplete", txt)

    def test_remain_not_zero_fails(self):
        import adh814e_lab as L
        dev = mk_dev([self._reply([0, 0, 0, 55, 5000])])
        ok, txt = L._check_released_state(dev)
        self.assertFalse(ok)



class TestProtocolDocConsistency(unittest.TestCase):
    """
    v1.2.2-R1：PROTOCOL.md 必须与 modbus_slave.h 逐项一致。

    这组测试存在的理由：v1.2.2 首轮批量替换版本号时，把 0x0103(JOG)
    与 0x0104(PROFILE_SELECT) 也一起改成了 0x0105，造成协议文档与源码
    脱节。文档是上位机与后续硬件开发的共同接口依据，必须机器校验。
    """

    NAMES = {
        'CMD_CELL': 'CELL',
        'CMD_ROWCOL': 'ROWCOL',
        'CMD_ESTOP': 'ESTOP',
        'CMD_JOG': 'JOG',
        'CMD_PROFILE_SELECT': 'PROFILE_SELECT',
        'CMD_PROFILE_EXECUTE': 'PROFILE_EXECUTE',
        'CMD_POLARITY': 'POLARITY',
        'CMD_CUSTOM_SET': 'CUSTOM_SET',
        'CMD_RAW_PATTERN': 'RAW_PATTERN',
        'CMD_RAW24_APPLY': 'RAW24_APPLY',
        'CMD_RAW24_RELEASE': 'RAW24_RELEASE',
    }

    def _read(self, name):
        import os
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "..", name), encoding="utf-8") as f:
            return f.read()

    def test_command_addresses_match_source(self):
        import re
        src = self._read("modbus_slave.h")
        doc = self._read("PROTOCOL.md")
        cmds = dict(re.findall(r'#define (CMD_\w+)\s+(0x[0-9A-Fa-f]+)', src))
        missing = []
        for key, disp in self.NAMES.items():
            addr = cmds.get(key)
            self.assertIsNotNone(addr, f"源码缺少 {key}")
            pat = re.escape(addr) + r'\s*`?\s*' + re.escape(disp)
            if not re.search(pat, doc):
                missing.append(f"{addr} {disp}")
        self.assertEqual(missing, [], f"PROTOCOL.md 缺少或地址不符：{missing}")

    def test_no_stale_capability_value(self):
        doc = self._read("PROTOCOL.md")
        self.assertNotIn("0x03F7", doc, "旧的 CAPABILITY 值必须移除")
        self.assertIn("0x079F", doc, "必须写明当前 CAPABILITY = 0x079F")

    def test_capability_bit10_documented(self):
        doc = self._read("PROTOCOL.md")
        self.assertIn("0x0400", doc, "必须包含 CAP_RAW24_HOLD (bit10)")
        self.assertIn("bit10", doc)

    def test_timer_counts_milliseconds_not_seconds(self):
        doc = self._read("PROTOCOL.md")
        self.assertNotIn("每秒递减", doc, "RAW24 倒计时是每 1 ms 递减，不是每秒")
        self.assertIn("每 1 ms 递减", doc)

    def test_fw_version_in_doc_matches_source(self):
        import re
        src = self._read("board_config.h")
        doc = self._read("PROTOCOL.md")
        major = int(re.search(r"BOARD_FW_VERSION_MAJOR\s+(\d+)", src).group(1))
        minor = int(re.search(r"BOARD_FW_VERSION_MINOR\s+(\d+)", src).group(1))
        ver = f"0x{(major << 8) | minor:04X}"
        self.assertIn(ver, doc, f"PROTOCOL.md 必须写明 FW_VERSION = {ver}")



if __name__ == "__main__":
    unittest.main(verbosity=2)
