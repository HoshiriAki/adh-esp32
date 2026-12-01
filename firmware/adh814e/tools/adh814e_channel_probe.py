#!/usr/bin/env python3
"""ADH814E v1.1.0: one-bit electrical response sweep with operator logging.

Place beside adh814e_lab.py in tools/.
The script uses P00 RAW24 through CMD_PROFILE_EXECUTE, one 595 bit per pulse.
It does not change the runtime polarity table or the compiled driver map.
"""
from __future__ import annotations

import argparse
import getpass
import importlib
import json
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import Any

HERE = Path(__file__).resolve().parent

# U8/U9/U10 output order: QA..QH = pins 15,1,2,3,4,5,6,7.
Q_NAMES = ("QA", "QB", "QC", "QD", "QE", "QF", "QG", "QH")
Q_PINS = (15, 1, 2, 3, 4, 5, 6, 7)
CANDIDATE_BITS = tuple(range(0, 5)) + tuple(range(8, 16))
PROFILE_RAW24 = 0
CMD_PROFILE_EXECUTE = 0x0105
EXPECTED_FW = 0x0102
EXPECTED_MODEL = 0x0814

lab = None


def require_lab():
    global lab
    if lab is None:
        try:
            lab = importlib.import_module("adh814e_lab")
        except SystemExit as exc:
            raise RuntimeError("无法导入 adh814e_lab.py；请将本脚本放在同一个 tools 目录") from exc
    return lab


def now_iso() -> str:
    return datetime.now().astimezone().isoformat(timespec="seconds")


def bit_location(bit: int) -> dict[str, Any]:
    chip_index, q_index = divmod(bit, 8)
    return {
        "bit": bit,
        "chip": ("U8", "U9", "U10")[chip_index],
        "q": Q_NAMES[q_index],
        "pin": Q_PINS[q_index],
    }


def parse_bits(spec: str) -> list[int]:
    value = spec.strip().lower()
    if value == "all":
        return list(range(24))
    if value == "candidate":
        return list(CANDIDATE_BITS)
    bits: set[int] = set()
    for token in value.replace(";", ",").split(","):
        token = token.strip()
        if not token:
            continue
        if "-" in token:
            left, right = token.split("-", 1)
            lo, hi = int(left), int(right)
            if lo > hi:
                raise ValueError(f"位范围顺序错误：{token}")
            bits.update(range(lo, hi + 1))
        else:
            bits.add(int(token))
    result = sorted(bits)
    if not result or any(bit < 0 or bit > 23 for bit in result):
        raise ValueError("bits 必须是 0..23 范围内的编号")
    return result


def build_fc10_body(addr: int, reg: int, values: list[int]) -> bytes:
    qty = len(values)
    payload = b"".join(int(v).to_bytes(2, "big") for v in values)
    return bytes([
        addr, 0x10, (reg >> 8) & 0xFF, reg & 0xFF,
        (qty >> 8) & 0xFF, qty & 0xFF, qty * 2,
    ]) + payload


def execute_raw_bit(dev, bit: int, pulse_ms: int) -> tuple[str, bytes, str]:
    api = require_lab()
    # Atomic P00 selection + one raw bit coordinate + explicit pulse.
    body = build_fc10_body(
        dev.addr, CMD_PROFILE_EXECUTE,
        [PROFILE_RAW24, 1, bit + 1, pulse_ms],
    )
    request = api.hexs(api.build_frame(body))
    response = dev.transact(body)
    if not response:
        return "no_response", response, request
    if not api.verify_frame(response):
        return "bad_crc", response, request
    if response[1] & 0x80:
        return f"exception_0x{response[2]:02X}", response, request
    expected = bytes([dev.addr, 0x10, 0x01, 0x05, 0x00, 0x04])
    if response[:6] != expected:
        return "response_echo_mismatch", response, request
    return "accepted", response, request


def wait_idle(dev, timeout_s: float = 2.0) -> tuple[bool, str]:
    api = require_lab()
    deadline = time.monotonic() + timeout_s
    last = "status_unavailable"
    while time.monotonic() < deadline:
        values = dev.read_regs(api.REG_STATUS, 3)
        if values:
            state = values[0] & 0x03
            remain = values[2]
            last = f"state={state}, remain_ms={remain}"
            if state == 0 and remain == 0:
                return True, last
        time.sleep(0.05)
    return False, last


def ask_result() -> tuple[str, str | None, str | None, str, bool]:
    while True:
        answer = input("目标测点是否发生变化？ [y=是 / n=否 / u=不确定 / q=记录并退出]：").strip().lower()
        if answer in {"y", "yes"}:
            pair = input("可选：输入空闲电压,激活电压（例如 2.14,0.86），不测留空：").strip()
            if pair:
                parts = [x.strip() for x in pair.replace("，", ",").split(",", 1)]
                if len(parts) == 2:
                    return "changed", parts[0], parts[1], "", False
            return "changed", None, None, "", False
        if answer in {"n", "no"}:
            return "no_change", None, None, "", False
        if answer in {"u", "?"}:
            note = input("不确定原因/观察备注（可留空）：").strip()
            return "uncertain", None, None, note, False
        if answer == "q":
            return "unknown", None, None, "operator requested stop", True
        print("请输入 y / n / u / q。")


def append_record(path: Path, record: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a", encoding="utf-8") as fh:
        fh.write(json.dumps(record, ensure_ascii=False) + "\n")


def read_preflight(dev) -> list[int]:
    api = require_lab()
    values = dev.read_status_full()
    if values is None:
        raise RuntimeError("无法读取完整状态块，停止扫描")
    if values[4] != EXPECTED_FW:
        raise RuntimeError(f"固件版本不符：期望 0x{EXPECTED_FW:04X}，实际 0x{values[4]:04X}")
    if values[5] != EXPECTED_MODEL:
        raise RuntimeError(f"型号代码不符：期望 0x{EXPECTED_MODEL:04X}，实际 0x{values[5]:04X}")
    required = api.CAP_PROFILE_SELECT | api.CAP_CELL_COMMAND
    if (values[16] & required) != required:
        raise RuntimeError(f"固件能力不足：CAPABILITY=0x{values[16]:04X}")
    if (values[0] & 0x03) != 0 or values[2] != 0:
        raise RuntimeError(f"控制器不在 IDLE：STATUS=0x{values[0]:04X}, remain={values[2]}")
    return values


def restore_profile(dev, profile_id: int) -> bool:
    api = require_lab()
    if not wait_idle(dev, 2.0)[0]:
        return False
    if not dev.write_reg(api.CMD_PROFILE_SELECT, profile_id):
        return False
    current = dev.read_regs(api.REG_PROFILE_ID, 1)
    return bool(current and current[0] == profile_id)


def run(args: argparse.Namespace) -> int:
    api = require_lab()
    bits = parse_bits(args.bits)
    target = args.target.strip() or input("测量目标名称（例如 U13 OUT4 / Q9 G1 / 8芯插座第1脚）：").strip()
    probe = args.probe.strip() or input("表笔位置（例如 黑=GND；红=U13 pin13）：").strip()
    if not target:
        raise ValueError("必须填写测量目标名称")
    if not 100 <= args.pulse_ms <= 500:
        raise ValueError("pulse-ms 必须在 100..500 ms")
    if not 1 <= args.repeat <= 10:
        raise ValueError("repeat 必须在 1..10")

    log = api.LabLog(str(Path(args.log).expanduser()))
    dev = None
    original_profile = None
    records_path = Path(args.records).expanduser()
    changed_bits: list[int] = []
    completed = 0
    try:
        dev = api.Device(args.port, args.baud, args.addr, args.timeout, log)
        status = read_preflight(dev)
        original_profile = status[13]
        checksum_before = status[19]

        print("\nADH814E 单通道测点扫描")
        print(f"  测量目标：{target}")
        print(f"  表笔位置：{probe or '(未填写)'}")
        print(f"  扫描 bit：{', '.join(map(str, bits))}")
        print(f"  单次脉宽：{args.pulse_ms} ms；每 bit 重复：{args.repeat} 次")
        print(f"  原 Profile：P{original_profile:02d}；映射校验值：0x{checksum_before:04X}")
        print("  本脚本只切换到 P00 RAW24 执行单 bit 脉冲；不修改 driver_map 或极性表。")
        print()

        if not args.yes:
            print("开始前确认：两个白色锁具线束已从控制板拔下，J5 12V 已断开，仅保留 5V 逻辑供电。")
            print("万用表已接到上述测点；本轮只观察电压变化，不执行柜门开锁。")
            if input("输入 yes 开始：").strip().lower() != "yes":
                print("已取消，没有发送点动命令。")
                return 1

        for bit in bits:
            loc = bit_location(bit)
            print(f"\nbit {bit:02d} → {loc['chip']} {loc['q']} / pin {loc['pin']}")
            last_request = ""
            last_response = b""
            controller_status = "accepted"
            for repeat_index in range(args.repeat):
                status_text, response, request = execute_raw_bit(dev, bit, args.pulse_ms)
                last_request, last_response = request, response
                controller_status = status_text
                if status_text != "accepted":
                    raise RuntimeError(f"bit {bit} 第 {repeat_index + 1} 次执行失败：{status_text}")
                idle_ok, idle_state = wait_idle(dev, args.pulse_ms / 1000.0 + 1.5)
                if not idle_ok:
                    raise RuntimeError(f"bit {bit} 脉冲后未恢复 IDLE：{idle_state}")
                if repeat_index + 1 < args.repeat:
                    time.sleep(0.15)

            result, idle_v, active_v, operator_note, quit_after = ask_result()
            if result == "changed":
                changed_bits.append(bit)
            record = {
                "timestamp": now_iso(),
                "record_source": "channel_probe",
                "kind": "electrical_channel_probe",
                "firmware_version": f"0x{EXPECTED_FW:04X}",
                "model_code": f"0x{EXPECTED_MODEL:04X}",
                "profile_test": PROFILE_RAW24,
                "profile_before": original_profile,
                "profile_checksum_before": f"0x{checksum_before:04X}",
                "target": target,
                "probe": probe,
                "bit": bit,
                "chip": loc["chip"],
                "q_output": loc["q"],
                "q_pin": loc["pin"],
                "pulse_ms": args.pulse_ms,
                "repeat": args.repeat,
                "controller_status": controller_status,
                "operator_result": result,
                "idle_voltage_v": idle_v,
                "active_voltage_v": active_v,
                "command_hex": last_request,
                "response_hex": api.hexs(last_response) if last_response else "",
                "operator": args.operator or getpass.getuser(),
                "operator_note": operator_note,
                "notes": "P00 RAW24 单 bit 扫描；未修改运行期极性表；锁具线束应保持断开。",
            }
            append_record(records_path, record)
            completed += 1
            print(f"  记录：{result} → {records_path}")
            if quit_after:
                break

        print("\n========== SCAN SUMMARY ==========")
        print(f"记录目标：{target}")
        print(f"完成 bit：{completed}/{len(bits)}")
        print(f"观察到变化：{', '.join(map(str, changed_bits)) if changed_bits else '无'}")
        print(f"记录文件：{records_path}")
        return 0
    finally:
        if dev is not None:
            if original_profile is not None:
                if restore_profile(dev, original_profile):
                    print(f"已恢复原 Profile P{original_profile:02d}")
                else:
                    print("未能自动恢复原 Profile；设备保持当前 Profile，请用 profile select 手动恢复。")
            dev.close()
        log.close()


def main() -> int:
    parser = argparse.ArgumentParser(description="ADH814E v1.1.0 单 bit 测点扫描与 JSONL 记录")
    parser.add_argument("--port", required=True, help="串口，例如 COM4")
    parser.add_argument("--baud", type=int, default=9600)
    parser.add_argument("--addr", type=lambda s: int(s, 0), default=1)
    parser.add_argument("--timeout", type=float, default=0.4)
    parser.add_argument("--target", default="", help="测量目标名称，如 U13 OUT4")
    parser.add_argument("--probe", default="", help="表笔位置，如 黑=GND；红=U13 pin13")
    parser.add_argument("--bits", default="all", help="all / candidate / 0-23 / 0,1,10")
    parser.add_argument("--pulse-ms", type=int, default=500)
    parser.add_argument("--repeat", type=int, default=2, help="每个 bit 重复次数，1..10")
    parser.add_argument("--operator", default="")
    parser.add_argument("--records", default=str(HERE / "channel_probe_measurements.jsonl"))
    parser.add_argument("--log", default=str(HERE / "channel_probe.log"))
    parser.add_argument("--yes", action="store_true", help="跳过启动确认；仍会逐 bit 询问测量结果")
    parser.add_argument("--plan-only", action="store_true", help="只显示 bit 与 U8/U9/U10 引脚对应关系")
    args = parser.parse_args()

    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    try:
        bits = parse_bits(args.bits)
        if args.plan_only:
            for bit in bits:
                loc = bit_location(bit)
                print(f"bit {bit:02d} -> {loc['chip']} {loc['q']} pin {loc['pin']}")
            return 0
        return run(args)
    except (RuntimeError, ValueError, OSError) as exc:
        print(f"停止：{exc}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
