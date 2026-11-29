"""Builds and runs the GW-SD3 smoke detector firmware host tests (tests/test_smoke_firmware.c).

The C tests cover the packet layout and CRC-16, battery_pct() and the persistent counter log on an
emulated flash. They need a host gcc (present on the Ubuntu CI runners); the test is skipped
where none is installed (e.g. plain Windows).
"""
import os
import platform
import re
import shutil
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "SMOKE_DETECTOR", "firmware", "src")
GCC = shutil.which("gcc")


MIN_TESTS = 20


def test_smoke_firmware_host(tmp_path):
    if GCC is None:
        if sys.platform.startswith("linux"):
            pytest.fail("no host gcc on Linux: the smoke firmware host tests must run in CI")
        pytest.skip("no host gcc")
    exe = str(tmp_path / "test_smoke")
    cmd = [GCC, "-std=c99", "-Wall", "-Wextra", "-Werror", "-DHOST_TEST",
           "-I", os.path.join(ROOT, "tests", "smoke_host"), "-I", SRC,
           os.path.join(ROOT, "tests", "test_smoke_firmware.c"),
           os.path.join(SRC, "packet.c"), os.path.join(SRC, "battery.c"),
           os.path.join(SRC, "ctr_log.c"), os.path.join(SRC, "policy.c"), "-o", exe]
    if sys.platform.startswith("linux"):
        cmd[1:1] = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
    build = subprocess.run(cmd, check=False, capture_output=True, text=True)
    assert build.returncode == 0, build.stderr
    argv = [exe]
    if sys.platform.startswith("linux") and shutil.which("setarch"):
        # Without address-space randomisation: GCC 13 ASan can crash at start-up on Ubuntu 24.04
        # runners with high mmap_rnd_bits (the workflow's other ASan jobs lower it with sysctl).
        argv = ["setarch", platform.machine(), "-R", exe]
    run = subprocess.run(argv, check=False, capture_output=True, text=True, timeout=60)
    assert run.returncode == 0, run.stdout + run.stderr
    m = re.search(r"^(\d+) tests, 0 failures$", run.stdout, re.MULTILINE)
    assert m and int(m.group(1)) >= MIN_TESTS, run.stdout
