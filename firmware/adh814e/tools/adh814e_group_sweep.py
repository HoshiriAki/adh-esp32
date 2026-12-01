#!/usr/bin/env python3
"""ADH814E: hold the 5-pin BLUE line and test the eight 8-pin candidates.

Place beside adh814e_lab.py in tools/.

The script uses P02's candidate 8x5 resolver, sends one P02 coordinate at a
 time via atomic CMD_PROFILE_EXECUTE, then records the operator's y/n result
in the existing measurements.jsonl file. It does not change any polarity.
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
PROJECT_ROOT = HERE.parent

# E04 photo order; indices are zero-based and are not manufacturer pin numbers.
CONN5_WIRE_COLORS = ["浅蓝灰", "绿", "粉", "棕", "蓝"]
CONN8_WIRE_COLORS = ["红", "黑", "灰", "黄", "绿", "橙", "棕", "紫"]
PROFILE_P02 = 2
PROFILE_EXECUTE = 0x0105
KNOWN_ANCHOR = (10, 2)
SWEEP_ID = "p02-fixed-5pin-blue-v1"

lab = None


def require_lab():
    global lab
    if lab is None:
        try:
            lab = importlib.import_module("adh814e_lab")
        except SystemExit as exc:
            raise RuntimeError("缺少 pyserial；请执行 python -m pip install pyserial") from exc
    return lab


def now_iso() -> str:
    return datetime.now().astimezone().isoformat(timespec="seconds")


def crc16_modbus(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0xA001 if crc & 1 else 0)
    return crc


def frame_hex(body: bytes) -> str:
    crc = crc16_modbus(body)
    frame = body + bytes((crc & 0xFF, (crc >> 8) & 0xFF))
    return " ".join(f"{b:02X}" for b in frame)


def resolve_p02(row: int, col: int) -> dict[str, Any]:
    group = (row - 1) // 2
    position = ((row - 1) % 2) * 4 + col - 1
    bit_a = group
    bit_b = position + 8
    return {
        "row": row,
        "col": col,
        "group_index": group,
        "position_index": position,
        "fixed_5pin_line_index": group,
        "fixed_5pin_color": CONN5_WIRE_COLORS[group],
        "candidate_8pin_line_index": position,
        "candidate_8pin_color": CONN8_WIRE_COLORS[position],
        "bit_a": bit_a,
        "bit_b": bit_b,
        "candidate_bit_mask": (1 << bit_a) | (1 << bit_b),
        "slot_a": f"5芯第{group + 1}根({CONN5_WIRE_COLORS[group]})",
        "slot_b": f"8芯第{position + 1}根({CONN8_WIRE_COLORS[position]})",
        "known_anchor": (row, col) == KNOWN_ANCHOR and group == 4,
    }


def build_candidates(order: str, repeat_anchor: bool) -> list[dict[str, Any]]:
    positions = list(range(8))
    if order == "green-first":
        green_index = CONN8_WIRE_COLORS.index("绿")
        positions.remove(green_index)
        positions.insert(0, green_index)
    candidates = []
    for position in positions:
        row = 9 + position // 4
        col = position % 4 + 1
        candidate = resolve_p02(row, col)
        if repeat_anchor or not candidate["known_anchor"]:
            candidates.append(candidate)
    return candidates


def load_records(path: str) -> list[dict[str, Any]]:
    p = Path(path)
    if not p.exists():
        return []
    records = []
    with p.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if line:
                records.append(json.loads(line))
    return records


def append_record(path: str, record: dict[str, Any]) -> None:
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a", encoding="utf-8") as fh:
        fh.write(json.dumps(record, ensure_ascii=False) + "\n")


def completed_positions(records_path: str) -> set[int]:
    done = set()
    for rec in load_records(records_path):
        if rec.get("sweep_id") != SWEEP_ID or rec.get("record_source") != "group_sweep":
            continue
        if rec.get("operator_result") in {"open", "not_open", "wrong_open"}:
            idx = rec.get("candidate_8pin_line_index")
            if isinstance(idx, int):
                done.add(idx)
    return done


def anchor_record(addr: int, operator: str) -> dict[str, Any]:
    c = resolve_p02(*KNOWN_ANCHOR)
    body = bytes([addr, 0x06, 0x01, 0x01, KNOWN_ANCHOR[0], KNOWN_ANCHOR[1]])
    return {
        "timestamp": now_iso(),
        "kind": "cell",
        "record_source": "user_reported_anchor",
        "sweep_id": SWEEP_ID,
        "profile_id": PROFILE_P02,
        "profile_version": None,
        "physical_row": KNOWN_ANCHOR[0],
        "physical_column": KNOWN_ANCHOR[1],
        "resolved_channel_a": c["slot_a"],
        "resolved_channel_b": c["slot_b"],
        "resolved_595_bits": [c["bit_a"], c["bit_b"]],
        "output_pattern": f"candidate-bit-mask:0x{c['candidate_bit_mask']:06X}",
        "command_hex": frame_hex(body),
        "response_hex": "",
        "controller_status": "user_reported_open; raw response not captured",
        "observed_door": "最下面最左边",
        "observed_wire_color": "绿色",
        "operator_result": "open",
        "evidence_level": "USER_REPORTED",
        "operator": operator,
        "fixed_5pin_color": "蓝",
        "fixed_5pin_line_index": 4,
        "candidate_8pin_color": "橙",
        "candidate_8pin_line_index": 5,
        "notes": (
            "用户报告：P02 (10,2) 成功打开最下面最左边柜门，现场观察到绿色线。"
            "P02 候选解析为 5芯蓝 + 8芯橙 (bit4+bit13)。绿色观察与候选颜色不一致，"
            "保留为独立观察，不强行改写映射；原始响应帧未提供。"
        ),
    }


def ensure_anchor_record(records_path: str, addr: int, operator: str) -> bool:
    for rec in load_records(records_path):
        if (rec.get("record_source") == "user_reported_anchor"
                and rec.get("sweep_id") == SWEEP_ID):
            return False
    append_record(records_path, anchor_record(addr, operator))
    return True


def build_fc10_body(addr: int, reg: int, values: list[int]) -> bytes:
    qty = len(values)
    payload = b"".join(int(v).to_bytes(2, "big") for v in values)
    return bytes([
        addr, 0x10, (reg >> 8) & 0xFF, reg & 0xFF,
        (qty >> 8) & 0xFF, qty & 0xFF, qty * 2,
    ]) + payload


def transact_fc10(dev, reg: int, values: list[int]) -> tuple[str, bytes, str]:
    api = require_lab()
    body = build_fc10_body(dev.addr, reg, values)
    request = frame_hex(body)
    response = dev.transact(body)
    if not response:
        return "no_response", response, request
    if not api.verify_frame(response):
        return "bad_crc", response, request
    if response[1] & 0x80:
        return f"exception_0x{response[2]:02X}", response, request
    if response[1] != 0x10:
        return f"unexpected_fc_0x{response[1]:02X}", response, request
    expected_echo = bytes([
        dev.addr, 0x10, (reg >> 8) & 0xFF, reg & 0xFF,
        0x00, len(values),
    ])
    if response[:6] != expected_echo:
        return "response_echo_mismatch", response, request
    return "accepted", response, request


def read_preflight(dev) -> tuple[list[int], int, int]:
    api = require_lab()
    vals = dev.read_status_full()
    if vals is None:
        raise RuntimeError("无法读取完整状态块；停止，不发送开锁命令")
    if vals[4] != 0x0102:
        raise RuntimeError(f"固件版本不是已核对的 0x0102，实际 0x{vals[4]:04X}")
    if vals[5] != 0x0814:
        raise RuntimeError(f"型号代码不符：0x{vals[5]:04X}")
    required = api.CAP_PROFILE_SELECT | api.CAP_CELL_COMMAND
    if (vals[16] & required) != required:
        raise RuntimeError(f"固件能力不足：CAPABILITY=0x{vals[16]:04X}")
    pulse_ms, cooldown_ms = vals[9], vals[10]
    if not 100 <= pulse_ms <= 500:
        raise RuntimeError(f"固件默认脉宽不在 100..500ms：{pulse_ms}")
    if (vals[0] & 0x03) != 0 or vals[2] != 0:
        raise RuntimeError(f"控制器当前不在 IDLE：STATUS=0x{vals[0]:04X}, remain={vals[2]}")
    return vals, pulse_ms, cooldown_ms


def wait_idle(dev, timeout_s: float) -> tuple[bool, str]:
    api = require_lab()
    deadline = time.monotonic() + timeout_s
    last = "status_unavailable"
    while time.monotonic() < deadline:
        vals = dev.read_regs(api.REG_STATUS, 3)
        if vals:
            state, remain = vals[0] & 0x03, vals[2]
            last = f"state={state}, remain_ms={remain}"
            if state == 0 and remain == 0:
                return True, last
        time.sleep(0.05)
    return False, last


def record_trial(records_path: str, c: dict[str, Any], operator: str,
                 controller_status: str, request_hex: str, response: bytes,
                 result: str, observed_door: str = "", observed_wire: str = "",
                 idle_state: str = "", pulse_ms: int | None = None,
                 cooldown_ms: int | None = None) -> None:
    api = require_lab()
    rec = {
        "timestamp": now_iso(),
        "kind": "cell",
        "record_source": "group_sweep",
        "sweep_id": SWEEP_ID,
        "profile_id": PROFILE_P02,
        "profile_version": None,
        "physical_row": c["row"],
        "physical_column": c["col"],
        "resolved_channel_a": c["slot_a"],
        "resolved_channel_b": c["slot_b"],
        "resolved_595_bits": [c["bit_a"], c["bit_b"]],
        "output_pattern": f"candidate-bit-mask:0x{c['candidate_bit_mask']:06X}",
        "command_hex": request_hex,
        "response_hex": api.hexs(response) if response else "",
        "controller_status": controller_status,
        "observed_door": observed_door,
        "observed_wire_color": observed_wire,
        "operator_result": result,
        "evidence_level": "USER_OBSERVED" if result != "unknown" else "USER_UNCERTAIN",
        "operator": operator,
        "fixed_5pin_color": "蓝",
        "fixed_5pin_line_index": 4,
        "candidate_8pin_color": c["candidate_8pin_color"],
        "candidate_8pin_line_index": c["candidate_8pin_line_index"],
        "pulse_ms": pulse_ms,
        "cooldown_ms": cooldown_ms,
        "idle_state_after_pulse": idle_state,
        "notes": (
            "固定 5芯蓝线候选，只改变 8芯线；使用原有运行期极性，不修改极性表。"
            "bit10 的 E01 实测显示 595 高电平会使对应 N-MOS 趋向关断；"
            "因此包含 bit10 的候选若未开门，不能据此判定线路不通。"
            "其余未开门结果同样可能受未测极性影响。"
        ),
    }
    append_record(records_path, rec)


def print_plan(candidates: list[dict[str, Any]], skipped: set[int], pulse_ms: int | None) -> None:
    print("\nADH814E / P02 固定 5 芯蓝线，扫描 8 芯线")
    print("=" * 76)
    print("固定轴：5 芯第 5 根（蓝）；P02 候选组 5，对应候选物理行 9–10")
    print("变化轴：8 芯 8 根线，颜色顺序来自 E04 照片（不是厂家 pin 编号）")
    if pulse_ms is not None:
        print(f"每次脉宽：{pulse_ms} ms；冷却时间由固件状态机管理")
    print("已知锚点：P02 (10,2) 曾打开最下面最左边柜门，观察到绿色线；默认跳过")
    print("注意：候选 bit 映射仍待验证；未开门不等于该线映射错误")
    print("\n序号  P02坐标  固定5芯  变化8芯  候选595 bit  候选bit掩码")
    print("-" * 76)
    for i, c in enumerate(candidates, 1):
        bits = f"{c['bit_a']} + {c['bit_b']}"
        print(f"{i:>3}   ({c['row']:>2},{c['col']})   蓝       "
              f"{c['candidate_8pin_color']:<4}    {bits:<10}  0x{c['candidate_bit_mask']:06X}")
    if skipped:
        colors = [CONN8_WIRE_COLORS[i] for i in sorted(skipped)]
        print(f"\n续跑跳过已完成候选：{', '.join(colors)}")
    print("=" * 76)


def ask_result(candidate_row: int, candidate_col: int) -> tuple[str, str, str, bool]:
    while True:
        answer = input("柜门是否打开？ [y=是 / n=否 / u=不确定 / q=记录不确定并结束]：").strip().lower()
        if answer in {"y", "yes"}:
            door = input("实际打开位置（例如‘最下面最左边’或‘10,1’，回车跳过）：").strip()
            wire = input("观察到的锁具导线颜色（回车跳过）：").strip()
            coords = door.replace("，", ",").replace(" ", "").split(",")
            if len(coords) == 2 and all(part.isdigit() for part in coords):
                result = "open" if (int(coords[0]), int(coords[1])) == (candidate_row, candidate_col) else "wrong_open"
            else:
                result = "open"
            return result, door, wire, False
        if answer in {"n", "no"}:
            return "not_open", "", "", False
        if answer in {"u", "?"}:
            return "unknown", "", "", False
        if answer == "q":
            return "unknown", "", "", True
        print("请输入 y / n / u / q。")


def run(args: argparse.Namespace) -> int:
    api = require_lab()
    operator = args.operator or getpass.getuser()
    records_path = str(Path(args.records).expanduser())
    log_path = str(Path(args.log).expanduser())

    done = set() if args.repeat_recorded else completed_positions(records_path)
    candidates = [c for c in build_candidates(args.order, args.repeat_anchor)
                  if c["candidate_8pin_line_index"] not in done]

    cfg = api.load_config(args.config)
    serial_cfg = cfg.get("serial", {})
    port = args.port or serial_cfg.get("port")
    baud = args.baud or serial_cfg.get("baud", 9600)
    addr = args.addr if args.addr is not None else serial_cfg.get("addr", 1)
    timeout = serial_cfg.get("timeout", 0.4)

    if args.plan_only:
        print_plan(candidates, done, args.pulse_ms)
        return 0
    if not port:
        print("未指定串口：使用 --port COM4")
        return 2

    Path(records_path).parent.mkdir(parents=True, exist_ok=True)
    Path(log_path).parent.mkdir(parents=True, exist_ok=True)
    log = api.LabLog(log_path)
    dev = None
    try:
        dev = api.Device(port, baud, addr, timeout, log)
        vals, pulse_default, cooldown_ms = read_preflight(dev)
        pulse_ms = args.pulse_ms if args.pulse_ms is not None else pulse_default
        if not 100 <= pulse_ms <= 500:
            raise RuntimeError(f"脉宽必须在 100..500ms：{pulse_ms}")

        print_plan(candidates, done, pulse_ms)
        print(f"设备：{port} @ {baud}, 地址 {addr}; FW=0x{vals[4]:04X}; "
              f"Profile 当前值=P{vals[13]:02d}; checksum=0x{vals[19]:04X}")
        print("本轮不修改任何通道极性；保持此前开门测试使用的运行期配置。")
        print("每个候选使用原子 P02 + 坐标命令，单次脉冲；结果立即追加 JSONL。")
        if not candidates:
            print("没有待测候选。需要重测时添加 --repeat-recorded。")
            return 0

        start = input("开始本轮 8×1 组内测试？ [y/n]：").strip().lower()
        if start not in {"y", "yes"}:
            print("已取消，没有发送开锁命令。")
            return 0

        added = ensure_anchor_record(records_path, addr, operator)
        if added:
            print(f"已把已知开门锚点 P02 (10,2) 追加记录到 {records_path}")

        result_counts = {"open": 0, "not_open": 0, "wrong_open": 0,
                         "unknown": 0, "controller_error": 0}
        for index, c in enumerate(candidates, 1):
            row, col = c["row"], c["col"]
            print("\n" + "─" * 76)
            print(f"[{index}/{len(candidates)}] P02 ({row},{col})")
            print(f"  固定：5芯蓝（候选第5根 / bit {c['bit_a']}）")
            print(f"  变化：8芯{c['candidate_8pin_color']}（候选第{c['candidate_8pin_line_index'] + 1}根 / bit {c['bit_b']}）")
            print(f"  候选 bit 组合：{c['bit_a']} + {c['bit_b']}；掩码 0x{c['candidate_bit_mask']:06X}")
            if c["bit_b"] == 10:
                print("  [E01] bit10 已知高电平会使对应 N-MOS 趋向关断；本轮不改极性，阴性结果需单独解释。")

            idle_ok, idle_desc = wait_idle(dev, 2.0)
            if not idle_ok:
                print(f"控制器未回到 IDLE（{idle_desc}），停止后续测试。")
                result_counts["controller_error"] += 1
                break

            status, rsp, request_hex = transact_fc10(
                dev, PROFILE_EXECUTE, [PROFILE_P02, row, col, pulse_ms]
            )
            print(f"  控制器：{status}")
            if status not in {"accepted", "no_response"}:
                record_trial(records_path, c, operator, status, request_hex,
                             rsp, "unknown", idle_state=idle_desc,
                             pulse_ms=pulse_ms, cooldown_ms=cooldown_ms)
                result_counts["controller_error"] += 1
                print("  命令未获正常确认，已记录并停止本轮。")
                break

            wait_ok, wait_desc = wait_idle(dev, (pulse_ms + cooldown_ms) / 1000.0 + 2.0)
            if not wait_ok:
                record_trial(records_path, c, operator, status, request_hex,
                             rsp, "unknown", idle_state=wait_desc)
                result_counts["controller_error"] += 1
                print(f"输出状态未恢复 IDLE（{wait_desc}），已记录并停止。")
                break

            result, observed_door, observed_wire, quit_after = ask_result(row, col)
            record_trial(records_path, c, operator, status, request_hex,
                         rsp, result, observed_door, observed_wire, wait_desc,
                         pulse_ms, cooldown_ms)
            result_counts[result] = result_counts.get(result, 0) + 1
            print(f"已记录：{result} → {records_path}")

            if result in {"open", "wrong_open"}:
                print("请把刚打开的柜门手动按回锁定位置。")
                cont = input("确认柜门已复位后按 Enter 继续；输入 q 结束：").strip().lower()
                if cont == "q":
                    break
            if quit_after:
                break

        print("\n========== GROUP SWEEP SUMMARY ==========")
        for key, value in result_counts.items():
            print(f"{key:>18}: {value}")
        print(f"记录文件：{records_path}")
        print("查看汇总：python tools\\adh814e_lab.py report")
        return 0

    except KeyboardInterrupt:
        print("\n用户中断；不自动重发当前命令。已完成记录均已写入。")
        return 130
    finally:
        if dev is not None:
            dev.close()
        log.close()


def main() -> int:
    parser = argparse.ArgumentParser(
        description="固定 5 芯蓝线、扫描 8 芯线的 ADH814E 组内映射实验"
    )
    parser.add_argument("--config", default=str(PROJECT_ROOT / "tools" / "config.json"))
    parser.add_argument("--log", default=str(PROJECT_ROOT / "tools" / "lab_log.txt"))
    parser.add_argument("--records", default=str(PROJECT_ROOT / "tools" / "measurements.jsonl"))
    parser.add_argument("--port", help="串口，例如 COM4")
    parser.add_argument("--baud", type=int)
    parser.add_argument("--addr", type=lambda s: int(s, 0))
    parser.add_argument("--operator", default="")
    parser.add_argument("--pulse-ms", type=int, help="单次脉宽；默认读取固件 PULSE_DEFAULT")
    parser.add_argument("--order", choices=["green-first", "wire-order"], default="green-first")
    parser.add_argument("--repeat-anchor", action="store_true", help="把已知成功的 P02 (10,2) 也纳入重测")
    parser.add_argument("--repeat-recorded", action="store_true", help="重新测试 JSONL 中已完成的候选")
    parser.add_argument("--plan-only", action="store_true", help="只显示计划，不连接串口、不动作")
    args = parser.parse_args()

    if args.plan_only:
        done = set() if args.repeat_recorded else completed_positions(args.records)
        candidates = [c for c in build_candidates(args.order, args.repeat_anchor)
                      if c["candidate_8pin_line_index"] not in done]
        print_plan(candidates, done, args.pulse_ms)
        return 0
    try:
        return run(args)
    except (RuntimeError, ValueError, OSError) as exc:
        print(f"\n停止：{exc}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
