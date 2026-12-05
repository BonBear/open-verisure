"""Shared GW-SVK bench helpers: Otii Arc power over the otii_core named pipe (Windows) and
pyOCD SWD access (CMSIS-DAP probe such as the Raspberry Pi Debug Probe).

The Otii is optional: pass --no-otii to the tools when the board runs from a bench PSU, and
power-cycle it by hand when asked. With the Otii, `OtiiArc` always switches the main output OFF
in `close()` (also on errors) because stopping otii_core.exe alone leaves the output ON.

Environment: OTII_CORE = path to otii_core.exe (Otii 3 desktop app).
"""
import ctypes
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time

from pyocd.core.helpers import ConnectHelper
from pyocd.flash.file_programmer import FileProgrammer

TARGET = "efr32bg13p532f512gm48"
SWD_HZ = 1_000_000
SVK_VOLT = 4.5   # battery pack voltage (6x AAA as 3S2P)
SVK_OCP_A = 0.8  # boot inrush peaks at ~390 mA; 200 mA trips OCP

OTII_PIPE = r"\\.\pipe\com.qoitech.otii3"
OTII_CORE_DEFAULT = os.path.expandvars(r"%LOCALAPPDATA%\otii3\app-3.7.6\resources\otii_core.exe")


def crc16(data: bytes) -> int:
    """Low 16 bits of CRC-32/MPEG-2, as in msp430_crc16()."""
    crc = 0xFFFFFFFF
    for b in data:
        crc ^= b << 24
        for _ in range(8):
            crc = ((crc << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if crc & 0x80000000 else (crc << 1) & 0xFFFFFFFF
    return crc & 0xFFFF


def frame_len(raw: bytes) -> int:
    """Length of the shortest CRC-valid MSP430 frame at the start of raw (0 if none)."""
    for n in range(4, len(raw) + 1):
        c = crc16(raw[:n - 2])
        if raw[n - 2] == (c & 0xFF) and raw[n - 1] == (c >> 8):
            return n
    return 0


def load_syms(elf_path: str) -> dict:
    out = subprocess.check_output(["arm-none-eabi-nm", "-n", elf_path], text=True)
    syms = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) == 3:
            syms[p[2]] = int(p[0], 16)
    return syms


def swd_session():
    return ConnectHelper.session_with_chosen_probe(target_override=TARGET, frequency=SWD_HZ)


def flash(hex_path: str) -> None:
    with swd_session() as s:
        s.target.reset_and_halt()
        FileProgrammer(s, chip_erase="sector").program(hex_path)
        s.target.reset()


def restore_production(prod_hex: str) -> None:
    """Best effort after an error or Ctrl+C: never leave a probe image on the board."""
    try:
        flash(prod_hex)
        print("[+] Production firmware restored", flush=True)
    except Exception as exc:  # noqa: BLE001 - report and keep going to the power-off
        print(f"[!] Could not restore {prod_hex}: {exc} - flash it by hand", file=sys.stderr, flush=True)


def read_u16_array(t, addr: int, count: int) -> list:
    raw = bytes(t.read_memory_block8(addr, count * 2))
    return [int.from_bytes(raw[i:i + 2], "little") for i in range(0, len(raw), 2)]


class OtiiArc:
    """Minimal otii_core client: set voltage/OCP, switch the main output, always OFF on close."""

    def __init__(self, core: str = ""):
        if sys.platform != "win32":
            raise RuntimeError("OtiiArc uses the Windows named pipe; use --no-otii elsewhere")
        from ctypes import wintypes
        self._wt = wintypes
        self._k32 = ctypes.windll.kernel32
        self._k32.CreateFileW.restype = wintypes.HANDLE
        core = core or os.environ.get("OTII_CORE", OTII_CORE_DEFAULT)
        self._project = tempfile.mkdtemp(prefix="svk_otii_")   # private, removed in close()
        project_dir = self._project
        self._proc = subprocess.Popen(
            [core, "--init", "restore", "--project", os.path.join(project_dir, "data"),
             "--listen-socket", OTII_PIPE],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            # Own process group: Ctrl+C in the console must not kill otii_core before close()
            # has sent "main off" (killing otii_core leaves the Arc output ON).
            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        self._h = None
        self.arc = None
        try:
            self._connect()
        except BaseException:   # includes Ctrl+C: never leave otii_core running
            self.close()
            raise

    def _send(self, cmd: str) -> bool:
        raw = f"::{len(cmd)}:{cmd}".encode()
        n = self._wt.DWORD(0)
        ok = self._k32.WriteFile(self._h, raw, len(raw), ctypes.byref(n), None)
        return bool(ok) and n.value == len(raw)

    def _read(self, seconds: float) -> list:
        buf = bytearray()
        t0 = time.time()
        while time.time() - t0 < seconds:
            avail = self._wt.DWORD(0)
            if not self._k32.PeekNamedPipe(self._h, None, 0, None, ctypes.byref(avail), None):
                break
            if avail.value:
                tmp = ctypes.create_string_buffer(avail.value)
                got = self._wt.DWORD(0)
                self._k32.ReadFile(self._h, tmp, avail.value, ctypes.byref(got), None)
                buf.extend(tmp.raw[:got.value])
            else:
                time.sleep(0.05)
        msgs = []
        for line in bytes(buf).splitlines():
            try:
                msgs.append(json.loads(line))
            except ValueError:
                continue
        return msgs

    def _connect(self) -> None:
        invalid = self._wt.HANDLE(-1).value
        for _ in range(50):
            self._h = self._k32.CreateFileW(OTII_PIPE, 0xC0000000, 0, None, 3, 0, None)
            if self._h != invalid:
                break
            time.sleep(0.1)
        else:
            raise RuntimeError("otii_core pipe did not open")
        self._send("init client persist")
        time.sleep(1.5)
        hw_id = None
        for msg in self._read(1.5):
            data = msg.get("data")
            devs = data if isinstance(data, list) else (data.get("devices", []) if isinstance(data, dict) else [])
            for d in devs:
                if isinstance(d, dict) and (d.get("type") == "Arc" or "Arc" in str(d.get("name", ""))):
                    hw_id = d.get("id")
        if hw_id is None:
            raise RuntimeError("no Otii Arc found")
        self._send(f"device add {hw_id}")
        time.sleep(0.5)
        for msg in self._read(1.0):
            if msg.get("type") == "project":
                for d in msg.get("data", {}).get("devices", []):
                    if d.get("type") == "Arc":
                        self.arc = d.get("id")
        self.arc = self.arc or hw_id
        self._send(f"device {self.arc} set_float mainvolt {SVK_VOLT}")
        self._send(f"device {self.arc} set_float maxcur {SVK_OCP_A}")

    def power(self, on: bool) -> None:
        if not self._send(f"device {self.arc} set_bool main {'on' if on else 'off'}"):
            raise RuntimeError("otii_core pipe write failed")

    def cycle(self, off_s: float = 1.5, settle_s: float = 1.0) -> None:
        self.power(False)
        time.sleep(off_s)
        self.power(True)
        time.sleep(settle_s)

    def close(self) -> None:
        off_sent = False
        try:
            if self._h and self.arc and self._proc.poll() is None:
                off_sent = self._send(f"device {self.arc} set_bool main off")
                time.sleep(0.8)
        finally:
            if self._h:
                self._k32.CloseHandle(self._h)
                self._h = None
            alive = self._proc.poll() is None
            self._proc.terminate()
            try:
                self._proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self._proc.kill()
            shutil.rmtree(self._project, ignore_errors=True)
            if off_sent and alive:
                print("[+] Otii Arc output OFF", flush=True)
            elif self.arc is None:
                print("[+] Otii Arc was never switched on", flush=True)
            else:
                print("[!] COULD NOT CONFIRM THE OTII ARC OUTPUT IS OFF - switch it off by hand "
                      "(Otii desktop app: Arc main output OFF)", file=sys.stderr, flush=True)


class ManualPower:
    """Stand-in for OtiiArc when the board runs from a bench supply."""

    def power(self, on: bool) -> None:
        input(f"Switch the SVK supply {'ON (4.5 V)' if on else 'OFF'} and press Enter... ")

    def cycle(self, off_s: float = 1.5, settle_s: float = 1.0) -> None:
        input("Power-cycle the SVK (OFF >= 1.5 s, then ON) and press Enter... ")
        time.sleep(settle_s)

    def close(self) -> None:
        pass
