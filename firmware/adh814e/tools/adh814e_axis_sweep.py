#!/usr/bin/env python3
"""ADH814E P02 orthogonal scan: hold 8-pin GREEN, vary the 5-pin line.

Place this file beside adh814e_lab.py in the project's tools/ directory.
It sends one atomic FC10 CMD_PROFILE_EXECUTE per candidate and records each
operator observation in measurements.jsonl. It does not change polarity.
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

# Photo order only; these are not manufacturer connector pin numbers.
CONN5_WIRE_COLORS = ["浅蓝灰", "绿", "粉", "棕", "蓝"]
CONN8_WIRE_COLORS = ["红", "黑", "灰", "黄", "绿", "橙", "棕", "紫"]

PROFILE_P02 = 2
PROFILE_EXECUTE = 0x0105
FIXED_8PIN_INDEX = 4  # green
KNOWN_ANCHOR_GROUP = 4  # 5-pin blue; P02 (10,1)
SWEEP_ID = "p02-fixed-8pin-green-v1"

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
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def frame_hex(body: bytes) -> str:
    crc = crc16_modbus(body)
    return " ".join(f"{b:02X}" for b in body + bytes((crc & 0xFF, crc >> 8)))


def resolve_candidate(group: int) -> dict[str, Any]:
    # Hold 8-pin position index 4 (green). In P02, an even row with col=1
    # resolves to 8-pin position 4; rows 2,4,6,8,10 represent groups 0..4.
    row = group * 2 + 2
    col = 1
    position = 4
    bit_5 = group
    bit_8 = position + 8
    mask = (1 << bit_5) | (1 << bit_8)
    return {
        "row": row,
        "col": col,
        "group_index": group,
        "position_index": position,
        "candidate_5pin_line_index": group,
        "candidate_5pin_color": CONN5_WIRE_COLORS[group],
        "fixed_8pin_line_index": FIXED_8PIN_INDEX,
        "fixed_8pin_color": CONN8_WIRE_COLORS[FIXED_8PIN_INDEX],
        "bit_5": bit_5,
        "bit_8": bit_8,
        "candidate_bit_mask": mask,
        "slot_5": f"5芯第{group + 1}根({CONN5_WIRE_COLORS[group]})",
        "slot_8": f"8芯第{position + 1}根(绿)",
        "known_anchor": group == KNOWN_ANCHOR_GROUP,
    }


def build_candidates(include_anchor: bool = False) -> list[dict[str, Any]]:
    groups = [0, 1, 2, 3, 4]
    if not include_anchor:
        groups.remove(KNOWN_ANCHOR_GROUP)
    return [resolve_candidate(g) for g in groups]


def load_records(path: str) -> list[dict[str, Any]]:
    p = Path(path)
    if not p.exists():
        return []
    rows = []
    with p.open("r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if line:
                rows.append(json.loads(line))
    return rows


def append_record(path: str, record: dict[str, Any]) -> None:
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    with p.open("a", encoding="utf-8") as fh:
        fh.write(json.dumps(record, ensure_ascii=False) + "\n")


def completed_groups(path: str) -> set[int]:
    done = set()
    for rec in load_records(path):
        if rec.get("sweep_id") != SWEEP_ID:
            continue
        group = rec.get("candidate_5pin_line_index")
        if (isinstance(group, int)
                and rec.get("operator_result") in {"not_open", "open", "multi_open", "open_unlocated"}
                and rec.get("reset_confirmed") is True):
            done.add(group)
    return done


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
    expected = bytes([dev.addr, 0x10, (reg >> 8) & 0xFF, reg & 0xFF, 0x00, len(values)])
    if response[:6] != expected:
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


def parse_positions(raw: str) -> list[dict[str, int]]:
    positions = []
    for part in raw.replace("；", ";").split(";"):
        token = part.strip().replace("，", ",").replace(" ", "")
        if not token:
            continue
        pair = token.split(",")
        if len(pair) == 2 and all(v.isdigit() for v in pair):
            positions.append({"row": int(pair[0]), "col": int(pair[1])})
    return positions


def ask_observation() -> tuple[str, str, str, list[dict[str, int]], bool]:
    while True:
        answer = input("本次是否打开了柜门？ [y=是 / n=否 / u=不确定 / q=记录并退出]：").strip().lower()
        if answer in {"y", "yes"}:
            doors = input("记录本次打开的全部位置；多个用分号分隔，如 10,1;7,1;5,1：").strip()
            wires = input("观察到的锁具侧导线颜色（可多个，用分号分隔）：").strip()
            parsed = parse_positions(doors)
            if len(parsed) >= 2:
                result = "multi_open"
            elif len(parsed) == 1:
                result = "open"
            else:
                result = "open_unlocated"
            reset = input("是否已将所有打开的门逐一按回，并确认全部重新锁定？ [y/n]：").strip().lower()
            return result, doors, wires, parsed, reset in {"y", "yes"}
        if answer in {"n", "no"}:
            reset = input("是否确认所有柜门均处于锁定状态？ [y/n]：").strip().lower()
            return "not_open", "", "", [], reset in {"y", "yes"}
        if answer in {"u", "?"}:
            doors = input("可选：记录观察到的位置（多个用分号分隔）：").strip()
            wires = input("可选：导线颜色：").strip()
            reset = input("是否确认所有柜门均已复位/锁定？ [y/n]：").strip().lower()
            return "unknown", doors, wires, parse_positions(doors), reset in {"y", "yes"}
        if answer == "q":
            return "unknown", "", "", [], False
        print("请输入 y / n / u / q。")


def make_record(c: dict[str, Any], operator: str, status: str,
                request_hex: str, response: bytes, result: str,
                observed_door: str, observed_wire: str,
                parsed_positions: list[dict[str, int]], reset_confirmed: bool,
                idle_state: str, pulse_ms: int, cooldown_ms: int) -> dict[str, Any]:
    api = require_lab()
    return {
        "timestamp": now_iso(),
        "kind": "cell",
        "record_source": "orthogonal_group_sweep",
        "sweep_id": SWEEP_ID,
        "profile_id": PROFILE_P02,
        "profile_version": None,
        "physical_row": c["row"],
        "physical_column": c["col"],
        "resolved_channel_a": c["slot_5"],
        "resolved_channel_b": c["slot_8"],
        "resolved_595_bits": [c["bit_5"], c["bit_8"]],
        "output_pattern": f"candidate-bit-mask:0x{c['candidate_bit_mask']:06X}",
        "command_hex": request_hex,
        "response_hex": api.hexs(response) if response else "",
        "controller_status": status,
        "observed_door": observed_door,
        "observed_door_positions": parsed_positions,
        "observed_wire_color": observed_wire,
        "operator_result": result,
        "evidence_level": "USER_OBSERVED" if result != "unknown" else "USER_UNCERTAIN",
        "operator": operator,
        "fixed_8pin_color": "绿",
        "fixed_8pin_line_index": FIXED_8PIN_INDEX,
        "candidate_5pin_color": c["candidate_5pin_color"],
        "candidate_5pin_line_index": c["candidate_5pin_line_index"],
        "pulse_ms": pulse_ms,
        "cooldown_ms": cooldown_ms,
        "idle_state_after_pulse": idle_state,
        "reset_confirmed": reset_confirmed,
        "notes": (
            "正交扫描：固定 8 芯绿色线，只改变 5 芯线。使用当前运行期极性，不修改极性表。"
            "一次动作允许打开 0..N 个柜门；位置列表与复位确认分别记录。"
            "未开门不能单独证明映射错误，仍可能受未验证极性影响。"
        ),
    }


def print_plan(candidates: list[dict[str, Any]], done: set[int], pulse: int | None) -> None:
    print("\nADH814E / P02 正交扫描：固定 8 芯绿色，扫描 5 芯")
    print("=" * 78)
    print("固定轴：8 芯第 5 根（绿色，候选 bit 12）")
    print("变化轴：5 芯浅蓝灰、绿色、粉色、棕色；蓝色为已知锚点默认跳过")
    if pulse is not None:
        print(f"每次脉宽：{pulse} ms")
    print("\n序号  P02坐标  变化5芯线  固定8芯线  候选595 bit  掩码")
    print("-" * 78)
    for i, c in enumerate(candidates, 1):
        print(f"{i:>3}   ({c['row']:>2},{c['col']})   "
              f"{c['candidate_5pin_color']:<5}     绿        "
              f"{c['bit_5']} + {c['bit_8']:<3}      0x{c['candidate_bit_mask']:06X}")
    if done:
        print("已完成且确认复位的 5 芯组索引：", ", ".join(map(str, sorted(done))))
    print("=" * 78)


def run(args: argparse.Namespace) -> int:
    api = require_lab()
    operator = args.operator or getpass.getuser()
    records_path = str(Path(args.records).expanduser())
    log_path = str(Path(args.log).expanduser())

    done = set() if args.repeat_recorded else completed_groups(records_path)
    candidates = [c for c in build_candidates(args.repeat_anchor)
                  if args.repeat_recorded or c["group_index"] not in done]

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
        print("本轮不修改任何极性；每次使用原子 P02 + 坐标命令。")
        print("每次动作后必须记录全部打开位置，并确认所有柜门复位后才会继续。")
        if not candidates:
            print("没有待测候选。需要重测时添加 --repeat-recorded。")
            return 0

        start = input("开始本轮正交扫描？ [y/n]：").strip().lower()
        if start not in {"y", "yes"}:
            print("已取消，没有发送开锁命令。")
            return 0

        counts = {"open": 0, "multi_open": 0, "open_unlocated": 0,
                  "not_open": 0, "unknown": 0, "controller_error": 0}
        for index, c in enumerate(candidates, 1):
            row, col = c["row"], c["col"]
            print("\n" + "─" * 78)
            print(f"[{index}/{len(candidates)}] P02 ({row},{col})")
            print(f"  固定：8 芯绿色（第 5 根 / 候选 bit 12）")
            print(f"  变化：5 芯{c['candidate_5pin_color']}（第 {c['candidate_5pin_line_index'] + 1} 根 / 候选 bit {c['bit_5']}）")
            print(f"  候选 bit 组合：{c['bit_5']} + 12；掩码 0x{c['candidate_bit_mask']:06X}")

            idle_ok, idle_desc = wait_idle(dev, 2.0)
            if not idle_ok:
                print(f"控制器未回到 IDLE（{idle_desc}），停止。")
                counts["controller_error"] += 1
                break

            status, rsp, request_hex = transact_fc10(
                dev, PROFILE_EXECUTE, [PROFILE_P02, row, col, pulse_ms]
            )
            print(f"  控制器：{status}")
            if status != "accepted":
                rec = make_record(c, operator, status, request_hex, rsp, "unknown",
                                  "", "", [], False, idle_desc, pulse_ms, cooldown_ms)
                append_record(records_path, rec)
                counts["controller_error"] += 1
                print("命令未获正常确认，已记录并停止。")
                break

            wait_ok, wait_desc = wait_idle(dev, (pulse_ms + cooldown_ms) / 1000.0 + 2.0)
            if not wait_ok:
                rec = make_record(c, operator, status, request_hex, rsp, "unknown",
                                  "", "", [], False, wait_desc, pulse_ms, cooldown_ms)
                append_record(records_path, rec)
                counts["controller_error"] += 1
                print(f"输出状态未恢复 IDLE（{wait_desc}），已记录并停止。")
                break

            result, doors, wires, positions, reset_ok = ask_observation()
            rec = make_record(c, operator, status, request_hex, rsp, result,
                              doors, wires, positions, reset_ok, wait_desc,
                              pulse_ms, cooldown_ms)
            append_record(records_path, rec)
            counts[result] = counts.get(result, 0) + 1
            print(f"已记录：{result}; reset_confirmed={reset_ok}")
            if not reset_ok:
                print("未确认全部柜门复位；停止后续动作。")
                break

        print("\n========== ORTHOGONAL SWEEP SUMMARY ==========")
        for key, value in counts.items():
            print(f"{key:>18}: {value}")
        print(f"记录文件：{records_path}")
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
        description="固定 8 芯绿色线、扫描 5 芯线的 ADH814E P02 正交映射实验"
    )
    parser.add_argument("--config", default=str(PROJECT_ROOT / "tools" / "config.json"))
    parser.add_argument("--log", default=str(PROJECT_ROOT / "tools" / "lab_log.txt"))
    parser.add_argument("--records", default=str(PROJECT_ROOT / "tools" / "measurements.jsonl"))
    parser.add_argument("--port", help="串口，例如 COM4")
    parser.add_argument("--baud", type=int)
    parser.add_argument("--addr", type=lambda s: int(s, 0))
    parser.add_argument("--operator", default="")
    parser.add_argument("--pulse-ms", type=int, help="单次脉宽；默认读取固件 PULSE_DEFAULT")
    parser.add_argument("--repeat-anchor", action="store_true", help="把已知锚点 P02 (10,1) 也纳入重测")
    parser.add_argument("--repeat-recorded", action="store_true", help="重测本 sweep_id 中已完成且复位确认的组")
    parser.add_argument("--plan-only", action="store_true", help="只显示计划，不连接串口、不动作")
    args = parser.parse_args()

    if args.plan_only:
        done = set() if args.repeat_recorded else completed_groups(args.records)
        candidates = [c for c in build_candidates(args.repeat_anchor)
                      if args.repeat_recorded or c["group_index"] not in done]
        print_plan(candidates, done, args.pulse_ms)
        return 0
    try:
        return run(args)
    except (RuntimeError, ValueError, OSError) as exc:
        print(f"\n停止：{exc}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
