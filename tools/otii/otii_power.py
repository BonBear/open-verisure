"""Switch the Otii Arc main output on and off from a script, without an Otii licence.

Starts its own ``otii_core`` (from the installed Otii 3 app) on the named pipe
``\\\\.\\pipe\\com.qoitech.otii3`` and talks to it directly. Windows only.

  py -3.12 tools/otii/otii_power.py on 3.3 0.5 --seconds 900
  py -3.12 tools/otii/otii_power.py off

``on`` holds the output on until the time runs out or Ctrl+C, then turns it
off. Killing the process hard (TerminateProcess) leaves the Arc output ON:
always run ``off`` afterwards in that case. See tools/otii/README.md.
"""

import argparse
import ctypes
import glob
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes

PIPE = r"\\.\pipe\com.qoitech.otii3"
V_MIN, V_MAX = 0.5, 5.0
I_MAX = 5.0

GENERIC_RW = 0xC0000000  # GENERIC_READ | GENERIC_WRITE
OPEN_EXISTING = 3
INVALID_HANDLE = wintypes.HANDLE(-1).value


def find_core():
    """Return the otii_core.exe path: OTII_CORE, else the newest installed Otii 3 app."""
    env = os.environ.get("OTII_CORE")
    if env:
        return env
    base = os.path.join(os.environ.get("LOCALAPPDATA", ""), "otii3")
    hits = glob.glob(os.path.join(base, "app-*", "resources", "otii_core.exe"))
    if not hits:
        sys.exit(
            f"otii_core.exe not found under {base}; install Otii 3 or set OTII_CORE"
        )

    def version(path):
        tag = os.path.basename(os.path.dirname(os.path.dirname(path)))[4:]
        return tuple(int(x) if x.isdigit() else 0 for x in tag.split("."))

    return max(hits, key=version)


def core_running():
    """True if an Otii 3 app or otii_core already runs (it would own the pipe and the Arc)."""
    out = subprocess.run(
        ["tasklist", "/fo", "csv", "/nh"], capture_output=True, text=True, check=False
    ).stdout.lower()
    return '"otii_core.exe"' in out or '"otii.exe"' in out or '"otii 3.exe"' in out


def open_pipe():
    k32 = ctypes.windll.kernel32
    k32.CreateFileW.restype = wintypes.HANDLE
    for _ in range(100):
        h = k32.CreateFileW(PIPE, GENERIC_RW, 0, None, OPEN_EXISTING, 0, None)
        if h != INVALID_HANDLE:
            return h
        time.sleep(0.1)
    raise RuntimeError(f"could not open {PIPE}")


def send(h, cmd):
    raw = f"::{len(cmd)}:{cmd}".encode()
    n = wintypes.DWORD(0)
    ctypes.windll.kernel32.WriteFile(h, raw, len(raw), ctypes.byref(n), None)


def read(h, timeout_s):
    k32 = ctypes.windll.kernel32
    buf = bytearray()
    t0 = time.time()
    while time.time() - t0 < timeout_s:
        avail = wintypes.DWORD(0)
        if not k32.PeekNamedPipe(h, None, 0, None, ctypes.byref(avail), None):
            break
        if avail.value:
            tmp = ctypes.create_string_buffer(avail.value)
            got = wintypes.DWORD(0)
            k32.ReadFile(h, tmp, avail.value, ctypes.byref(got), None)
            buf.extend(tmp.raw[: got.value])
        else:
            time.sleep(0.05)
    return bytes(buf)


def find_arc(raw):
    """Return the id of the physical Arc from the core's startup messages."""
    arc = None
    for line in raw.splitlines():
        try:
            msg = json.loads(line)
        except ValueError:
            continue
        data = msg.get("data")
        devs = (
            data
            if isinstance(data, list)
            else (data or {}).get("devices", [])
            if isinstance(data, dict)
            else []
        )
        for d in devs:
            if isinstance(d, dict) and (
                d.get("type") == "Arc" or "Arc" in str(d.get("name", ""))
            ):
                arc = d.get("id")
    return arc


class Core:
    """otii_core in a throw-away project directory, with one client session."""

    def __init__(self):
        if core_running():
            sys.exit(
                "Otii 3 or otii_core is already running: close it (or run `off` from the same tool) first"
            )
        self.dir = tempfile.mkdtemp(prefix="otii_power_")
        self.log_path = os.path.join(self.dir, "core.log")
        self.log = open(self.log_path, "wb")  # noqa: SIM115 - kept open for the core process lifetime
        self.log_pos = 0
        self.proc = subprocess.Popen(
            [
                find_core(),
                "--init",
                "restore",
                "--project",
                os.path.join(self.dir, "data"),
                "--listen-socket",
                PIPE,
            ],
            stdout=self.log,
            stderr=subprocess.STDOUT,
        )
        # The core exits if no session arrives soon, so connect at once.
        try:
            self.h = open_pipe()
        except RuntimeError:
            self.h = None
            self.close()
            sys.exit(
                "otii_core did not open its pipe; is the Otii 3 app installed correctly?"
            )
        send(self.h, "init client persist")
        time.sleep(1.5)
        self.arc = find_arc(read(self.h, 1.5))
        if not self.arc:
            self.close()
            sys.exit("no Otii Arc found: check USB and that the Arc is switched on")

    def new_alerts(self):
        """Core log lines with WARN/ERROR alerts since the last call (e.g. main-overcurr)."""
        with open(self.log_path, "rb") as f:
            f.seek(self.log_pos)
            chunk = f.read()
        self.log_pos += len(chunk)
        lines = chunk.decode(errors="ignore").splitlines()
        return [
            ln.strip()
            for ln in lines
            if "alert" in ln and ("WARN" in ln or "ERROR" in ln)
        ]

    def main_off(self):
        send(self.h, f"device {self.arc} set_bool main off")
        time.sleep(1.0)
        read(self.h, 0.3)

    def close(self):
        if self.h:
            ctypes.windll.kernel32.CloseHandle(self.h)
        self.proc.terminate()
        try:
            self.proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()
        shutil.rmtree(self.dir, ignore_errors=True)


def cmd_on(args):
    if not V_MIN <= args.volts <= V_MAX:
        sys.exit(f"voltage must be {V_MIN}-{V_MAX} V")
    if not 0 < args.amps <= I_MAX:
        sys.exit(f"current limit must be above 0 and at most {I_MAX} A")
    stop = False

    def on_signal(*_):
        nonlocal stop
        stop = True

    for sig in ("SIGINT", "SIGTERM", "SIGBREAK"):
        if hasattr(signal, sig):
            signal.signal(getattr(signal, sig), on_signal)

    core = Core()
    try:
        send(core.h, f"device {core.arc} set_float mainvolt {args.volts}")
        send(core.h, f"device {core.arc} set_float maxcur {args.amps}")
        send(core.h, f"device {core.arc} set_bool main on")
        print(f"ON: {args.volts} V, limit {args.amps} A, Arc {core.arc}", flush=True)
        t0 = time.time()
        while not stop and time.time() - t0 < args.seconds:
            read(core.h, 0.5)
            for a in core.new_alerts():
                print("ALERT:", a, flush=True)
                if "overcurr" in a:
                    print("over-current: the Arc cut the output; stopping", flush=True)
                    stop = True
    finally:
        core.main_off()
        core.close()
        print("OFF", flush=True)


def cmd_off(_args):
    core = Core()
    try:
        core.main_off()
        print(f"OFF: Arc {core.arc}", flush=True)
    finally:
        core.close()


def main():
    ap = argparse.ArgumentParser(
        description="Otii Arc main output on/off via otii_core."
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    on = sub.add_parser("on", help="turn the output on and hold it, then turn it off")
    on.add_argument(
        "volts", type=float, help=f"main output voltage ({V_MIN}-{V_MAX} V)"
    )
    on.add_argument("amps", type=float, help=f"current limit (max {I_MAX} A)")
    on.add_argument(
        "--seconds", type=float, default=900.0, help="how long to hold (default 900)"
    )
    on.set_defaults(func=cmd_on)
    off = sub.add_parser("off", help="turn the output off now")
    off.set_defaults(func=cmd_off)
    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
