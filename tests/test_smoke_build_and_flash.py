"""Host unit tests for SMOKE_DETECTOR/build_and_flash.py (no hardware or SDK needed)."""
import os
import sys
from unittest import mock

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from SMOKE_DETECTOR import build_and_flash as baf


def test_build_make_command_default_and_options():
    cmd = baf.build_make_command("make", "C:/Tools/gecko_sdk_4.4.6")
    assert cmd == ["make", "GECKO_SDK=C:/Tools/gecko_sdk_4.4.6", "BUILD=build"]

    cmd2 = baf.build_make_command(
        "make",
        r"C:\Tools\gecko_sdk_4.4.6",
        build_dir="build/bench",
        extra_cflags="-DHEARTBEAT_PERIOD_S=10",
        target="clean",
    )
    assert cmd2 == [
        "make",
        "GECKO_SDK=C:/Tools/gecko_sdk_4.4.6",
        "BUILD=build/bench",
        "EXTRA_CFLAGS=-DHEARTBEAT_PERIOD_S=10",
        "clean",
    ]


def test_parse_args_rejects_conflicting_modes():
    with pytest.raises(SystemExit):
        baf.parse_args(["--compile-only", "--flash-only"])


def test_validate_gecko_sdk_checks_rail_library(tmp_path):
    missing = tmp_path / "nope"
    with pytest.raises(FileNotFoundError, match="directory not found"):
        baf.validate_gecko_sdk(str(missing))

    sdk = tmp_path / "sdk"
    sdk.mkdir()
    with pytest.raises(FileNotFoundError, match="RAIL library missing"):
        baf.validate_gecko_sdk(str(sdk))

    rail = sdk / "platform" / "radio" / "rail_lib" / "autogen" / "librail_release" / "librail_efr32xg14_gcc_release.a"
    rail.parent.mkdir(parents=True)
    rail.write_bytes(b"!<arch>\n")
    baf.validate_gecko_sdk(str(sdk))


def test_main_compile_only_writes_config_and_invokes_make(tmp_path, monkeypatch):
    sdk = tmp_path / "sdk"
    rail = sdk / "platform" / "radio" / "rail_lib" / "autogen" / "librail_release" / "librail_efr32xg14_gcc_release.a"
    rail.parent.mkdir(parents=True)
    rail.write_bytes(b"!<arch>\n")

    fw_dir = tmp_path / "firmware"
    (fw_dir / "src").mkdir(parents=True)
    cfg = fw_dir / "src" / "config.h"
    out_hex = fw_dir / "build" / "smoke.hex"

    monkeypatch.setattr(baf, "FW_DIR", str(fw_dir))
    monkeypatch.setattr(baf, "CONFIG_H", str(cfg))

    def fake_write_config(dev_id, path):
        assert dev_id == "3EA8 W6D6"
        assert path == str(cfg)
        cfg.write_text('#define DEVICE_ID "3EA8W6D6"\n', encoding="utf-8")
        return "3EA8W6D6"

    calls = []

    def fake_run(cmd, cwd=None, check=False):
        calls.append((cmd, cwd))
        out_hex.parent.mkdir(parents=True, exist_ok=True)
        out_hex.write_text(":00000001FF\n", encoding="utf-8")
        return mock.Mock(returncode=0)

    monkeypatch.setattr(baf.cc1110_tools, "write_config", fake_write_config)
    monkeypatch.setattr(baf.subprocess, "run", fake_run)

    rc = baf.main(["--id", "3EA8 W6D6", "--gecko-sdk", str(sdk), "--make", "make", "--compile-only"])
    assert rc == 0
    assert len(calls) == 1
    assert calls[0][0][0] == "make"
    assert calls[0][1] == str(fw_dir)


def test_main_fails_without_config_or_id(tmp_path, monkeypatch):
    monkeypatch.setattr(baf, "CONFIG_H", str(tmp_path / "missing_config.h"))
    rc = baf.main(["--compile-only"])
    assert rc == 1


def test_main_flash_only_invokes_flash_py(tmp_path, monkeypatch):
    fw_dir = tmp_path / "firmware"
    hex_file = fw_dir / "build" / "smoke.hex"
    hex_file.parent.mkdir(parents=True)
    hex_file.write_text(":00000001FF\n", encoding="utf-8")
    flash_py = fw_dir / "tools" / "flash.py"

    monkeypatch.setattr(baf, "FW_DIR", str(fw_dir))
    monkeypatch.setattr(baf, "FLASH_PY", str(flash_py))

    calls = []

    def fake_run(cmd, cwd=None, check=False):
        calls.append((cmd, cwd))
        return mock.Mock(returncode=0)

    monkeypatch.setattr(baf.subprocess, "run", fake_run)

    rc = baf.main(["--flash-only", "--frequency", "200000"])
    assert rc == 0
    assert calls == [([sys.executable, str(flash_py), str(hex_file), "--frequency", "200000"], str(fw_dir))]
