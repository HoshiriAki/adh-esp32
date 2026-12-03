#!/usr/bin/env python3
"""Record one executed validation against an exact clean commit and tree, outside Git."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import platform
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if not args.command:
        parser.error("a command is required")
    root = Path(__file__).resolve().parents[4]
    def git(*params):
        return subprocess.check_output(["git", "-C", str(root), *params], text=True).strip()
    if git("status", "--porcelain", "--untracked-files=normal"):
        parser.error("worktree must be clean (including untracked source); commit implementation first")
    output = args.output.resolve()
    if output.is_relative_to(root):
        parser.error("evidence output must be outside the repository to avoid circular commit attribution")
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists() or output.with_suffix(".log").exists():
        parser.error("evidence path exists; never overwrite earlier evidence")
    command = args.command[1:] if args.command[0] == "--" else args.command
    commit, tree = git("rev-parse", "HEAD"), git("rev-parse", "HEAD^{tree}")
    started = datetime.now(timezone.utc).isoformat()
    log = output.with_suffix(".log")
    with log.open("xb") as stream:
        result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT)
    stable = git("rev-parse", "HEAD") == commit and not git("status", "--porcelain", "--untracked-files=normal")
    record = {"schema": 1, "commit": commit, "tree": tree, "command": command,
              "started_utc": started, "finished_utc": datetime.now(timezone.utc).isoformat(),
              "platform": platform.platform(), "python": sys.version,
              "exit_code": result.returncode, "implementation_unchanged": stable,
              "result": "PASS" if result.returncode == 0 and stable else "FAIL",
              "log": str(log), "log_sha256": hashlib.sha256(log.read_bytes()).hexdigest(),
              "hardware_test": False}
    output.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(record, indent=2))
    return 0 if record["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
