#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ADH814E N-MOS VGS batch measurement helper.

Place this file beside adh814e_lab.py in ADH814E-V1.0/tools/.

Default test set: RAW24 bit11..bit14 (Q9 G2, Q10 G1/G2, Q11 G1).
The script reuses the v1.2.2-R1 Modbus/RAW24 implementation and records
one append-only JSONL result per MOS channel.

Example:
    python tools\\adh814e_vgs_batch.py --port COM4
    python tools\\adh814e_vgs_batch.py --port COM4 --yes
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
import uuid
from datetime import datetime
from pathlib import Path

try:
    import adh814e_lab as lab
except SystemExit:
    raise
except Exception as exc:
    print("无法导入同目录的 adh814e_lab.py：", exc)
    raise

TOOLS_DIR = Path(__file__).resolve().parent
ROOT_DIR = TOOLS_DIR.parent
DEFAULT_CONFIG = TOOLS_DIR / "config.json"
DEFAULT_LOG = TOOLS_DIR / "lab_log.txt"
DEFAULT_OUTPUT = TOOLS_DIR / "nmos_vgs_measurements.jsonl"

EXPECTED_FW_VERSION = 0x0105
HOLD_MIN_MS = 50
HOLD_MAX_MS = 5000
DEFAULT_HOLD_MS = 5000
RESPONSE_THRESHOLD_V = 0.20

# Pin assignments and historical readings are taken from
# docs/HARDWARE_MAPPING.md, section 3.1 (N-MOS group).
# VGS = V(Gate) - V(Source): RED on Gate, BLACK on Source.
CHANNELS = [
    {
        "bit": 11,
        "mos": "Q9",
        "gate": "G2",
        "gate_pin": 2,
        "source": "S2",
        "source_pin": 1,
        "wire": "W5-02 绿白",
        "reference_idle_v": 2.13,
        "reference_active_v": 0.43,
        "evidence": "E69",
    },
    {
        "bit": 12,
        "mos": "Q10",
        "gate": "G1",
        "gate_pin": 4,
        "source": "S1",
        "source_pin": 3,
        "wire": "W5-03 紫白",
        "reference_idle_v": 2.13,
        "reference_active_v": 0.64,
        "evidence": "E70",
    },
    {
        "bit": 13,
        "mos": "Q10",
        "gate": "G2",
        "gate_pin": 2,
        "source": "S2",
        "source_pin": 1,
        "wire": "W5-04 棕白",
        "reference_idle_v": 2.13,
        "reference_active_v": 0.60,
        "evidence": "E71",
    },
    {
        "bit": 14,
        "mos": "Q11",
        "gate": "G1",
        "gate_pin": 4,
        "source": "S1",
        "source_pin": 3,
        "wire": "W5-05 蓝白",
        "reference_idle_v": 2.14,
        "reference_active_v": 0.65,
        "evidence": "E48",
    },
]


class UserAbort(Exception):
    pass


class HardwareAbort(Exception):
    pass


def now_iso() -> str:
    return datetime.now().astimezone().isoformat(timespec="milliseconds")


def color_enabled(args) -> bool:
    return bool(sys.stdout.isatty() and not args.no_color and
                os.environ.get("NO_COLOR") is None)


def tag(label: str, fg_bg: str, enabled: bool) -> str:
    if not enabled:
        return f"[{label}]"
    # White text on a saturated red / black background.
    return f"\033[1;37;{fg_bg}m {label} \033[0m"


def show_probe_map(ch: dict, use_color: bool) -> None:
    red = tag("RED", "41", use_color)
    black = tag("BLACK", "40", use_color)
    print(f"  {red} → {ch['mos']} Pin{ch['gate_pin']} ({ch['gate']}, Gate)")
    print(f"  {black} → {ch['mos']} Pin{ch['source_pin']} ({ch['source']}, Source)")
    print("  VGS = V(RED / Gate) - V(BLACK / Source)")


def show_channel(ch: dict, index: int, total: int, use_color: bool) -> None:
    print()
    print("=" * 68)
    print(f"通道 {index}/{total}   RAW24 bit{ch['bit']}   mask=0x{1 << ch['bit']:06X}")
    print(f"{ch['mos']} {ch['gate']}/{ch['source']}   {ch['wire']}")
    show_probe_map(ch, use_color)
    print(f"历史参考：LOW {ch['reference_idle_v']:.2f} V"
          f" → HIGH {ch['reference_active_v']:.2f} V（{ch['evidence']}）")
    print("本组 N-MOS 的历史响应方向：bit=1 时 VGS 下降。")
    print("=" * 68)


def append_jsonl(path: Path, record: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a", encoding="utf-8", newline="\n") as fh:
        fh.write(json.dumps(record, ensure_ascii=False, separators=(",", ":")) + "\n")
        fh.flush()


def release_and_verify(dev):
    if not dev.write_reg(lab.CMD_RAW24_RELEASE, 1):
        return False, "release_command_rejected"
    return lab._check_released_state(dev)


def verify_firmware(dev):
    probe = dev.read_raw24_probe()
    if probe is None:
        raise HardwareAbort("无法读取 CAPABILITY / FW_VERSION。")
    cap, version = probe
    if version != EXPECTED_FW_VERSION:
        raise HardwareAbort(
            f"固件版本不符：读到 0x{version:04X}，本脚本要求 0x{EXPECTED_FW_VERSION:04X}。")
    if not (cap & lab.CAP_RAW24_HOLD):
        raise HardwareAbort(
            f"RAW24 capability bit10 未置位：CAPABILITY=0x{cap:04X}。")
    state = lab.raw24_status(dev)
    if state is None:
        raise HardwareAbort("无法读取 RAW24 状态块。")
    return version, cap, state


def wait_for_meter_ready(stage: str, mask: int, hold_ms: int) -> None:
    print()
    print(f"{stage}: 即将下发 mask=0x{mask:06X}，保持 {hold_ms} ms。")
    print("请先确认万用表已在 DC 20 V 档，红/黑表笔固定在屏幕指定引脚。")
    answer = input("准备好后按 Enter 开始；输入 q 退出：").strip().lower()
    if answer == "q":
        raise UserAbort()


def measure_phase(dev, ch: dict, stage: str, mask: int, hold_ms: int,
                  use_color: bool) -> dict:
    """测量阶段：先在保持窗口内确认采样时刻，再释放后输入数字。

    不再要求操作员在 5 秒窗口内完成数字输入。操作员看到稳定读数后
    立即按 Enter 标记采样时刻；脚本马上核对状态并 release，随后才询问
    电压数值。为覆盖串口回读开销，采样确认需早于固件剩余时间 300ms。
    """
    attempts = []
    while True:
        wait_for_meter_ready(stage, mask, hold_ms)
        applied = lab._raw24_apply_and_verify(dev, mask, hold_ms)

        if not applied["ok"]:
            print(f"  RAW24 下发/状态核验失败：{applied['reason']}")
            rel_ok, rel_msg = release_and_verify(dev)
            if not rel_ok:
                raise HardwareAbort(f"下发失败后 release 也未确认：{rel_msg}")
            attempts.append({
                "command_ok": False,
                "command_status": applied["status"],
                "reason": applied["reason"],
                "cmd_hex": applied["cmd_hex"],
                "rsp_hex": applied["rsp_hex"],
            })
            retry = input("按 Enter 重试本阶段，输入 q 退出：").strip().lower()
            if retry == "q":
                raise UserAbort()
            continue

        state_at_apply = applied.get("state")
        remain_ms = state_at_apply[3] if state_at_apply and len(state_at_apply) > 3 else 0
        if remain_ms <= 0:
            rel_ok, rel_msg = release_and_verify(dev)
            if not rel_ok:
                raise HardwareAbort(f"初始状态异常后 release 未确认：{rel_msg}")
            print("  初始状态回读时保持窗口已经结束，本次不接受测量。")
            retry = input("按 Enter 重试本阶段，输入 q 退出：").strip().lower()
            if retry == "q":
                raise UserAbort()
            continue

        print(f"  RAW24 已接受：mask=0x{mask:06X}，回读剩余约 {remain_ms} ms。")
        print("  请观察万用表。读数稳定后，立即只按 Enter 标记采样时刻。")
        print("  不要在这里输入电压数字；脚本释放输出后再输入读数。")
        capture_started = time.monotonic()
        capture_ack = input("  已观察到稳定读数时按 Enter（输入 q 退出）：").strip().lower()
        capture_elapsed_ms = (time.monotonic() - capture_started) * 1000.0

        if capture_ack == "q":
            release_ok, release_msg = release_and_verify(dev)
            if not release_ok:
                raise HardwareAbort(f"退出前 release 未确认：{release_msg}")
            raise UserAbort()

        # 留出 300ms 给状态回读和 release 的串口往返时间。
        capture_window_ok = capture_elapsed_ms <= max(0, remain_ms - 300)
        state = lab.raw24_status(dev)
        state_ok = bool(
            state and state["active"] == 1 and
            state["mask"] == mask and state["remain_ms"] > 0
        )
        release_ok, release_msg = release_and_verify(dev)

        if not release_ok:
            raise HardwareAbort(f"测量采样后 release 未确认：{release_msg}")

        print(f"  采样确认耗时：{capture_elapsed_ms:.0f} ms；"
              f"保持窗口：{'有效' if capture_window_ok else '已超时'}。")
        attempt = {
            "command_ok": True,
            "command_status": applied["status"],
            "cmd_hex": applied["cmd_hex"],
            "rsp_hex": applied["rsp_hex"],
            "capture_ack": True,
            "capture_elapsed_ms": round(capture_elapsed_ms, 1),
            "initial_remaining_ms": remain_ms,
            "capture_window_ok": capture_window_ok,
            "state_at_capture_check": state,
            "state_check_ok": state_ok,
            "release_ok": release_ok,
            "release_status": release_msg,
        }
        attempts.append(attempt)

        if not capture_window_ok or not state_ok:
            reasons = []
            if not capture_window_ok:
                reasons.append("按 Enter 确认采样时已超出保持窗口或安全余量")
            if not state_ok:
                reasons.append("采样确认后的状态回读未显示预期 active/mask")
            print("  本次采样无效：" + "；".join(reasons))
            retry = input("按 Enter 重新测量本阶段，输入 q 退出：").strip().lower()
            if retry == "q":
                raise UserAbort()
            continue

        reading = input("  输出已释放。请输入刚才观察到的电压 V（例如 2.14）：").strip()
        if reading.lower() == "q":
            raise UserAbort()
        value, parse_ok, parse_reason = lab._parse_voltage(reading)
        attempt["reading_text"] = reading
        attempt["reading_v"] = value
        attempt["reading_parse_ok"] = parse_ok
        attempt["reading_parse_reason"] = parse_reason

        if parse_ok:
            return {
                "value_v": value,
                "reading_text": reading,
                "command": applied,
                "state_after_read": state,
                "capture_elapsed_ms": capture_elapsed_ms,
                "release_status": release_msg,
                "attempts": attempts,
            }

        print(f"  电压读数无效：{parse_reason}")
        retry = input("按 Enter 重新测量本阶段，输入 q 退出：").strip().lower()
        if retry == "q":
            raise UserAbort()


def record_channel(output: Path, session_id: str, fw_version: int,
                   ch: dict, low: dict | None, high: dict | None,
                   hold_ms: int, operator: str, result: str, note: str = ""):
    low_v = low["value_v"] if low else None
    high_v = high["value_v"] if high else None
    delta = (high_v - low_v) if low_v is not None and high_v is not None else None
    decrease = (low_v - high_v) if low_v is not None and high_v is not None else None
    responsive = bool(decrease is not None and decrease >= RESPONSE_THRESHOLD_V)

    record = {
        "schema": "protorhexis.adh814e.nmos_vgs_measurement.v1",
        "timestamp": now_iso(),
        "session_id": session_id,
        "record_source": "adh814e_vgs_batch",
        "kind": "nmos_gate_source_dynamic",
        "firmware_version": f"0x{fw_version:04X}",
        "raw24_bit": ch["bit"],
        "low_mask": "0x000000",
        "high_mask": f"0x{1 << ch['bit']:06X}",
        "mos": ch["mos"],
        "gate": ch["gate"],
        "gate_pin": ch["gate_pin"],
        "source": ch["source"],
        "source_pin": ch["source_pin"],
        "red_probe": f"{ch['mos']} Pin{ch['gate_pin']} ({ch['gate']}/Gate)",
        "black_probe": f"{ch['mos']} Pin{ch['source_pin']} ({ch['source']}/Source)",
        "measurement": "VGS = V(Gate) - V(Source)",
        "meter_range": "DC 20 V",
        "wire": ch["wire"],
        "historical_evidence": ch["evidence"],
        "historical_low_v": ch["reference_idle_v"],
        "historical_high_v": ch["reference_active_v"],
        "low_v": low_v,
        "high_v": high_v,
        "delta_high_minus_low_v": delta,
        "vgs_decrease_v": decrease,
        "response_detected": responsive,
        "result": result,
        "hold_ms": hold_ms,
        "low_capture_elapsed_ms": low.get("capture_elapsed_ms") if low else None,
        "high_capture_elapsed_ms": high.get("capture_elapsed_ms") if high else None,
        "low_attempts": low["attempts"] if low else [],
        "high_attempts": high["attempts"] if high else [],
        "operator": operator,
        "notes": note,
    }
    append_jsonl(output, record)
    return record


def run(args) -> int:
    cfg = lab.load_config(str(args.config))
    serial_cfg = cfg.get("serial", {})
    port = args.port or serial_cfg.get("port")
    baud = args.baud or serial_cfg.get("baud", 9600)
    addr = args.addr if args.addr is not None else serial_cfg.get("addr", 1)
    timeout = serial_cfg.get("timeout", 0.4)

    if not port:
        print("未指定串口。请使用 --port COM4，或填写 tools/config.json。")
        return 2
    if not (HOLD_MIN_MS <= args.hold_ms <= HOLD_MAX_MS):
        print(f"--hold-ms 必须在 {HOLD_MIN_MS}..{HOLD_MAX_MS} ms。")
        return 2

    use_color = color_enabled(args)
    print("ADH814E N-MOS VGS 批量测量")
    print(f"串口：{port} @ {baud} 8N1，地址 {addr}")
    print(f"固件要求：0x{EXPECTED_FW_VERSION:04X}")
    print(f"每阶段保持：{args.hold_ms} ms")
    print(f"结果追加到：{args.output}")
    print()
    print("硬件条件（必须全部满足）：")
    print("  • 仅 5V 逻辑供电")
    print("  • J5 12V 已断开")
    print("  • W8 / W5 锁具线束均已从板端拔下")
    print("  • 没有连接锁具负载")
    print("  • 万用表 DC 20 V 档")
    print("  • 红表笔接 Gate，黑表笔接 Source")
    print()

    for i, ch in enumerate(CHANNELS, 1):
        show_channel(ch, i, len(CHANNELS), use_color)

    if not args.yes:
        print()
        print("当前为预览模式，没有打开串口，也没有下发输出。")
        print("确认接线和供电条件后，使用 --yes 开始交互测量。")
        return 0

    confirm = input("确认上述硬件条件全部满足？输入 READY 开始：").strip()
    if confirm != "READY":
        print("已取消，未下发任何 RAW24 命令。")
        return 1

    log_path = args.log
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log = lab.LabLog(str(log_path))
    dev = None
    session_id = str(uuid.uuid4())
    fw_version = None
    completed = []
    active_channel = None
    low_result = None
    high_result = None

    try:
        dev = lab.Device(port, baud, addr, timeout, log)
        fw_version, capability, state = verify_firmware(dev)
        print(f"\n设备确认：FW=0x{fw_version:04X}，CAPABILITY=0x{capability:04X}")
        print(f"RAW24：active={state['active']} mask=0x{state['mask']:06X}"
              f" remain={state['remain_ms']} ms")

        rel_ok, rel_msg = release_and_verify(dev)
        if not rel_ok:
            raise HardwareAbort(f"启动前无法确认 RAW24 release：{rel_msg}")

        for index, ch in enumerate(CHANNELS, 1):
            active_channel = ch
            low_result = None
            high_result = None
            show_channel(ch, index, len(CHANNELS), use_color)

            if index == 1:
                prompt = (
                    "请先关闭板上 5V，固定表笔：\n"
                    f"  {tag('RED', '41', use_color)} → {ch['mos']} Pin{ch['gate_pin']} ({ch['gate']}/Gate)\n"
                    f"  {tag('BLACK', '40', use_color)} → {ch['mos']} Pin{ch['source_pin']} ({ch['source']}/Source)\n"
                    "确认夹子没有碰到相邻引脚后，重新接通 5V；"
                    "确认 J5 仍断开、W8/W5 仍拔下，然后按 Enter："
                )
            else:
                prompt = (
                    "请先关闭板上 5V，再移动表笔夹：\n"
                    f"  {tag('RED', '41', use_color)} → {ch['mos']} Pin{ch['gate_pin']} ({ch['gate']}/Gate)\n"
                    f"  {tag('BLACK', '40', use_color)} → {ch['mos']} Pin{ch['source_pin']} ({ch['source']}/Source)\n"
                    "固定好后重新接通 5V，确认 J5 仍断开、W8/W5 仍拔下，按 Enter："
                )
            answer = input("\n" + prompt).strip().lower()
            if answer == "q":
                raise UserAbort()
            time.sleep(0.8)

            fw_now, cap_now, state_now = verify_firmware(dev)
            if fw_now != fw_version:
                raise HardwareAbort(
                    f"重新上电后固件版本变化：0x{fw_version:04X} → 0x{fw_now:04X}")
            if state_now["active"]:
                rel_ok, rel_msg = release_and_verify(dev)
                if not rel_ok:
                    raise HardwareAbort(f"重新上电后无法释放 RAW24：{rel_msg}")

            low_result = measure_phase(
                dev, ch, "LOW（RAW24 全零图样）", 0x000000,
                args.hold_ms, use_color)
            high_result = measure_phase(
                dev, ch, "HIGH（仅当前 bit 置 1）", 1 << ch["bit"],
                args.hold_ms, use_color)

            low_v = low_result["value_v"]
            high_v = high_result["value_v"]
            decrease = low_v - high_v
            responsive = decrease >= RESPONSE_THRESHOLD_V
            historical_match = (
                abs(low_v - ch["reference_idle_v"]) <= 0.40 and
                abs(high_v - ch["reference_active_v"]) <= 0.30
            )
            result = "VGS_DECREASED" if responsive else "NO_CLEAR_CHANGE"
            note = (
                "与历史参考范围一致" if historical_match
                else "与历史参考值存在差异；保留实测，不自动判故障"
            )
            record = record_channel(
                args.output, session_id, fw_version, ch,
                low_result, high_result, args.hold_ms,
                args.operator, result, note)

            print()
            print(f"结果：LOW {low_v:.2f} V → HIGH {high_v:.2f} V")
            print(f"VGS 下降：{decrease:.2f} V")
            print(f"响应判定：{result}")
            print(f"历史对照：{'一致' if historical_match else '有差异，需复核'}")
            print(f"记录已追加：{args.output}")
            completed.append(record)

        print()
        print("=" * 68)
        print("批量测量完成")
        print(f"已完成：{len(completed)}/{len(CHANNELS)} 路")
        print(f"记录文件：{args.output}")
        print("每路均已执行 LOW → release → HIGH → release。")
        print("当前仍为 5V-only 测量；没有测试功率输出或锁具动作。")
        return 0

    except UserAbort:
        print("\n操作员中止测量。")
        return 130
    except KeyboardInterrupt:
        print("\n收到 Ctrl+C，中止测量。")
        return 130
    except HardwareAbort as exc:
        print(f"\n硬件/通信检查失败：{exc}")
        return 2
    finally:
        if dev is not None:
            try:
                ok, msg = release_and_verify(dev)
                if ok:
                    print("退出前 RAW24 release 已确认。")
                else:
                    print(f"警告：退出前 release 未确认：{msg}")
            except Exception as exc:
                print(f"警告：退出前 release 异常：{exc}")
            dev.close()
        log.close()


def build_parser():
    parser = argparse.ArgumentParser(
        description="ADH814E Q9/Q10/Q11 N-MOS Gate-Source 批量测量")
    parser.add_argument("--config", type=Path, default=DEFAULT_CONFIG)
    parser.add_argument("--port", help="串口，如 COM4；默认读取 config.json")
    parser.add_argument("--baud", type=int, help="默认 9600")
    parser.add_argument("--addr", type=lambda s: int(s, 0), help="从机地址，默认 1")
    parser.add_argument("--hold-ms", type=int, default=DEFAULT_HOLD_MS,
                        help="每个 LOW/HIGH 阶段保持时间，50..5000，默认 5000")
    parser.add_argument("--log", type=Path, default=DEFAULT_LOG)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--operator", default="", help="操作员标识")
    parser.add_argument("--no-color", action="store_true",
                        help="关闭红/黑 ANSI 颜色")
    parser.add_argument("--yes", action="store_true",
                        help="执行真实测量；不加时只显示接线计划")
    return parser


def main():
    args = build_parser().parse_args()
    return run(args)


if __name__ == "__main__":
    raise SystemExit(main())
