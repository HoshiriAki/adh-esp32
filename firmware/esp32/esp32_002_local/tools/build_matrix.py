#!/usr/bin/env python3
"""Build isolated ESP-IDF 5.5.6 variants; never flash or modify partitions on hardware."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

VARIANTS = {
    "production": ["sdkconfig.production.defaults"],
    "erp": ["sdkconfig.erp.defaults"],
    "lab": ["sdkconfig.lab.defaults"],
    "combined": ["sdkconfig.combined.defaults"],
    "recovery": [],
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-dir", required=True, type=Path)
    parser.add_argument("--variant", choices=list(VARIANTS) + ["all"], default="all")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    idf = Path(os.environ["IDF_PATH"]) / "tools/idf.py"
    version = subprocess.run([sys.executable, str(idf), "--version"], check=True,
                             text=True, capture_output=True).stdout.strip()
    if version != "ESP-IDF v5.5.6":
        parser.error("exact ESP-IDF v5.5.6 required, found " + version)
    selected = VARIANTS if args.variant == "all" else [args.variant]
    args.output_dir.mkdir(parents=True, exist_ok=True)
    for variant in selected:
        output = args.output_dir.resolve() / variant
        # OTA last overrides the legacy ERP partition setting without rewriting it.
        project = root / "recovery" if variant == "recovery" else root
        defaults = ["sdkconfig.defaults"] if variant == "recovery" else [
            "sdkconfig.defaults", *VARIANTS[variant], "sdkconfig.ota.defaults"]
        command = [sys.executable, str(idf), "-C", str(project), "-B", str(output),
                   "-D", "IDF_TARGET=esp32s3", "-D", "SDKCONFIG=" + str(output / "sdkconfig"),
                   "-D", "SDKCONFIG_DEFAULTS=" + ";".join(str(project / f) for f in defaults), "build"]
        print("BUILD", variant, flush=True)
        subprocess.run(command, check=True)


if __name__ == "__main__":
    main()
