#!/usr/bin/env python3
"""Resolve the current XYAuto ARM32 config against the LibreHU source tree."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


BOARD_OPTIONS = (
    "CONFIG_ARM",
    "CONFIG_MACH_AC8257",
    "CONFIG_MODVERSIONS",
    "CONFIG_MTK_LCM",
    "CONFIG_LCM_TRANSFER_IC_SUPPORT",
    "CONFIG_TOUCHSCREEN_MTK",
    "CONFIG_TOUCHSCREEN_MTK_GT928",
    "CONFIG_ATC_BACKCAR",
    "CONFIG_ATC_AVIN",
    "CONFIG_ATC_METAZONE",
)


def read_config(path):
    values = {}
    for line in path.read_text().splitlines():
        if line.startswith("CONFIG_"):
            key, value = line.split("=", 1)
            values[key] = value
        elif line.startswith("# CONFIG_") and line.endswith(" is not set"):
            values[line[2:-11]] = "n"
    return values


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True, help="LibreHU kernel checkout")
    parser.add_argument("--stock-config", type=Path, required=True, help="Extracted installed boot config")
    parser.add_argument("--output", type=Path, required=True, help="Directory for a fresh Kconfig work area")
    args = parser.parse_args()
    source = args.source.resolve()
    stock_config = args.stock_config.resolve()
    stock = read_config(stock_config)
    if stock.get("CONFIG_ARM") != "y" or stock.get("CONFIG_MACH_AC8257") != "y":
        parser.error("Expected the stock 32-bit AC8257 configuration")
    if any(stock.get(option) != "y" for option in BOARD_OPTIONS):
        parser.error("Stock config does not match the YT5760B 1.80.3 hardware evidence")
    if not (source / "scripts/kconfig/Makefile").is_file():
        parser.error("Expected a complete Linux kernel checkout")

    args.output.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="config-", dir=args.output.resolve()))
    target_config = output / ".config"
    shutil.copyfile(stock_config, target_config)
    subprocess.run(
        [str(source / "scripts/config"), "--file", str(target_config), "--disable", "KSU"],
        check=True,
    )
    env = dict(os.environ, LC_ALL="C", KCONFIG_CONFIG=str(target_config))
    with (output / "kconfig.log").open("w") as log:
        result = subprocess.run(
            ["make", "-C", str(source), f"O={output}", "ARCH=arm", "olddefconfig"],
            env=env, stdout=log, stderr=subprocess.STDOUT,
        )
    print(output, flush=True)
    if result.returncode:
        print("Kconfig failed. See kconfig.log.")
        return result.returncode

    resolved = read_config(target_config)
    if resolved.get("CONFIG_KSU", "n") != "n":
        print("Kconfig enabled KernelSU in the stock compatibility candidate.")
        return 2
    changed = {
        key: {"stock": stock.get(key), "candidate": resolved.get(key)}
        for key in sorted(stock.keys() | resolved.keys())
        if stock.get(key, "n") != resolved.get(key, "n")
    }
    board_delta = {key: changed[key] for key in BOARD_OPTIONS if key in changed}
    report = {
        "configuration_only": True,
        "release_ready": False,
        "kernel_su_enabled": False,
        "board_option_changes": board_delta,
        "config_changes": changed,
    }
    (output / "config-delta.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"{len(changed)} config changes, {len(board_delta)} required board option changes")
    return 2 if board_delta else 0


if __name__ == "__main__":
    raise SystemExit(main())
