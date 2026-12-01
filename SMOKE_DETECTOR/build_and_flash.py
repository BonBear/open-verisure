#!/usr/bin/env python3
"""
build_and_flash.py - Unified Build & SWD Flash Tool for GW-SD3 Smoke Detector (EFR32FG14)

Automates the GW-SD3 build and flashing workflow:
1. Optional config generation (`--id`): derives the per-device AES-128 key from
   `868Receiver/src/secrets.h` (printing only the master key check value) and writes
   the git-ignored `SMOKE_DETECTOR/firmware/src/config.h`.
2. Bare-metal build via GNU `make` + `arm-none-eabi-gcc` against Silicon Labs Gecko SDK v4.4.6.
3. Sector-erase SWD flashing via `SMOKE_DETECTOR/firmware/tools/flash.py` (pyOCD, preserving the
   persistent counter log in the last two flash pages).

Usage examples:
    python SMOKE_DETECTOR/build_and_flash.py --id "3EA8 W6D6"
    python SMOKE_DETECTOR/build_and_flash.py --id 3EA8W6D6 --compile-only
    python SMOKE_DETECTOR/build_and_flash.py --gecko-sdk /opt/gecko_sdk_4.4.6 --frequency 200000
    python SMOKE_DETECTOR/build_and_flash.py --flash-only
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys

SMOKE_DIR = os.path.dirname(os.path.abspath(__file__))
WORKSPACE = os.path.dirname(SMOKE_DIR)
if WORKSPACE not in sys.path:
    sys.path.insert(0, WORKSPACE)

import cc1110_tools

FW_DIR = os.path.join(SMOKE_DIR, "firmware")
CONFIG_H = os.path.join(FW_DIR, "src", "config.h")
FLASH_PY = os.path.join(FW_DIR, "tools", "flash.py")
DEFAULT_WIN_GECKO_SDK = "C:/Tools/gecko_sdk_4.4.6"
DEFAULT_WIN_MAKE = r"C:\Program Files (x86)\GnuWin32\bin\make.exe"


def find_make(explicit: str | None = None) -> str:
    """Locate GNU make on PATH (or GnuWin32 default on Windows)."""
    if explicit:
        return explicit
    found = shutil.which("make")
    if found:
        return found
    if os.name == "nt" and os.path.isfile(DEFAULT_WIN_MAKE):
        return DEFAULT_WIN_MAKE
    raise FileNotFoundError(
        "GNU make not found on PATH. Install make (Windows: GnuWin32 make) or pass --make."
    )


def resolve_gecko_sdk(explicit: str | None = None) -> str:
    """Resolve the Gecko SDK directory from CLI, env, or platform default."""
    sdk = explicit or os.environ.get("GECKO_SDK")
    if not sdk:
        if os.name == "nt":
            sdk = DEFAULT_WIN_GECKO_SDK
        else:
            sdk = os.path.expanduser("~/gecko_sdk_4.4.6")
    return sdk.replace("\\", "/")


def validate_gecko_sdk(sdk_path: str) -> None:
    """Fail fast with an actionable message if the Gecko SDK path looks incomplete."""
    rail_lib = os.path.join(
        sdk_path,
        "platform",
        "radio",
        "rail_lib",
        "autogen",
        "librail_release",
        "librail_efr32xg14_gcc_release.a",
    )
    if not os.path.isdir(sdk_path):
        raise FileNotFoundError(
            f"Gecko SDK directory not found: {sdk_path}. Set GECKO_SDK or pass --gecko-sdk."
        )
    if not os.path.isfile(rail_lib):
        raise FileNotFoundError(
            f"RAIL library missing in Gecko SDK: {rail_lib} (see SMOKE_DETECTOR/firmware/README.md)."
        )


def build_make_command(
    make_exe: str,
    gecko_sdk: str,
    build_dir: str = "build",
    extra_cflags: str = "",
    target: str | None = None,
) -> list[str]:
    """Construct the GNU make command line for SMOKE_DETECTOR/firmware."""
    cmd = [
        make_exe,
        f"GECKO_SDK={gecko_sdk.replace(os.sep, '/')}",
        f"BUILD={build_dir.replace(os.sep, '/')}",
    ]
    if extra_cflags:
        cmd.append(f"EXTRA_CFLAGS={extra_cflags}")
    if target:
        cmd.append(target)
    return cmd


def compile_firmware(
    gecko_sdk: str,
    make_exe: str,
    build_dir: str = "build",
    extra_cflags: str = "",
    clean: bool = False,
) -> str:
    """Build smoke.hex via GNU make and return its absolute path."""
    validate_gecko_sdk(gecko_sdk)
    if clean:
        clean_cmd = build_make_command(make_exe, gecko_sdk, build_dir=build_dir, target="clean")
        print(f"[*] Running: {' '.join(clean_cmd)}")
        res = subprocess.run(clean_cmd, cwd=FW_DIR, check=False)
        if res.returncode != 0:
            raise RuntimeError(f"make clean failed with exit code {res.returncode}")

    cmd = build_make_command(make_exe, gecko_sdk, build_dir=build_dir, extra_cflags=extra_cflags)
    print(f"[*] Running: {' '.join(cmd)}")
    res = subprocess.run(cmd, cwd=FW_DIR, check=False)
    if res.returncode != 0:
        raise RuntimeError(f"make failed with exit code {res.returncode}")

    hex_path = os.path.join(FW_DIR, build_dir, "smoke.hex")
    if not os.path.isfile(hex_path):
        raise FileNotFoundError(f"Build succeeded but expected hex was not created: {hex_path}")
    return hex_path


def flash_firmware(hex_path: str, frequency: int = 1_000_000) -> None:
    """Flash hex_path over SWD using tools/flash.py."""
    if not os.path.isfile(hex_path):
        raise FileNotFoundError(f"Firmware image not found: {hex_path}")
    cmd = [sys.executable, FLASH_PY, hex_path, "--frequency", str(frequency)]
    print(f"[*] Running: {' '.join(cmd)}")
    res = subprocess.run(cmd, cwd=FW_DIR, check=False)
    if res.returncode != 0:
        raise RuntimeError(f"flash.py failed with exit code {res.returncode}")


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Build and flash GW-SD3 smoke detector firmware.")
    ap.add_argument("--id", dest="device_id", help="8-char device ID (writes src/config.h from secrets.h)")
    ap.add_argument("--gecko-sdk", help="Path to Silicon Labs Gecko SDK v4.4.6 (default: $GECKO_SDK)")
    ap.add_argument("--make", dest="make_exe", help="Path to GNU make executable")
    ap.add_argument("--build-dir", default="build", help="Build directory inside SMOKE_DETECTOR/firmware")
    ap.add_argument("--extra-cflags", default="", help="Extra compiler flags (e.g. '-DHEARTBEAT_PERIOD_S=10')")
    ap.add_argument("--clean", action="store_true", help="Run 'make clean' before building")
    ap.add_argument("--compile-only", action="store_true", help="Build firmware without flashing")
    ap.add_argument("--flash-only", action="store_true", help="Flash existing smoke.hex without rebuilding")
    ap.add_argument("--frequency", type=int, default=1_000_000, help="SWD clock in Hz (default: 1000000)")
    args = ap.parse_args(argv)
    if args.compile_only and args.flash_only:
        ap.error("--compile-only and --flash-only cannot be used together")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)

    if args.device_id:
        dev = cc1110_tools.write_config(args.device_id, CONFIG_H)
        print(f"[+] Wrote {CONFIG_H} for device {dev}")
    elif not args.flash_only:
        dev = cc1110_tools.config_device_id(CONFIG_H)
        if not dev:
            print(f"[-] No valid DEVICE_ID in {CONFIG_H}. Pass --id <8-char ID> first.")
            return 1
        print(f"[+] Using existing {CONFIG_H} (device {dev})")

    hex_path = os.path.join(FW_DIR, args.build_dir, "smoke.hex")
    try:
        if not args.flash_only:
            make_exe = find_make(args.make_exe)
            gecko_sdk = resolve_gecko_sdk(args.gecko_sdk)
            hex_path = compile_firmware(
                gecko_sdk=gecko_sdk,
                make_exe=make_exe,
                build_dir=args.build_dir,
                extra_cflags=args.extra_cflags,
                clean=args.clean,
            )
            print(f"[+] Built {hex_path}")
        if not args.compile_only:
            flash_firmware(hex_path, frequency=args.frequency)
    except (FileNotFoundError, RuntimeError) as exc:
        print(f"[-] {exc}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
