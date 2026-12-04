"""SirenVoiceKeypad msp430_sbw_dump.py: read-only command guard, lock decode, md/ihex parsing (no hardware)."""
import itertools
import json
import os
import re
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                "SirenVoiceKeypad", "firmware", "tools"))
import msp430_sbw_dump as sd


def _ihex(start: int, data: bytes) -> str:
    """Intel HEX with type 04 records, 16 bytes per line."""
    lines, upper = [], None

    def rec(typ, off, payload):
        raw = bytes([len(payload)]) + off.to_bytes(2, "big") + bytes([typ]) + payload
        return ":" + (raw + bytes([(-sum(raw)) & 0xFF])).hex().upper()
    for i in range(0, len(data), 16):
        a = start + i
        if a >> 16 != upper:
            upper = a >> 16
            lines.append(rec(0x04, 0, upper.to_bytes(2, "big")))
        lines.append(rec(0x00, a & 0xFFFF, data[i:i + 16]))
    lines.append(":00000001FF")
    return "\n".join(lines) + "\n"


def _md(addr: int, data: bytes) -> str:
    return "\n".join(f"    {addr + i:05x}: " + " ".join(f"{b:02x}" for b in data[i:i + 16]) + " |....|"
                     for i in range(0, len(data), 16))


@pytest.mark.parametrize("cmd", ["erase", "erase all", "prog fw.hex", "load fw.hex", "mw 0x1800 0x00",
                                 "unlock", "hexout 0x8000 0x8000 x.hex; erase", "md 0x8000 0x10 && erase",
                                 "fill 0x8000 0x10 0x00", "md 0x8000", "HEXOUT 0x8000 0x10 a.hex"])
def test_guard_rejects_write_commands(cmd):
    with pytest.raises(ValueError):
        sd.check_cmd(cmd)


def test_guard_accepts_reads_and_argv_never_updates_fet():
    assert sd.check_cmd("md 0xff80 0x8")
    assert sd.check_cmd("hexout 0xc0000 0x4000 C:/Temp/msp430_sbw_x/rom_lib_a.hex")
    argv = sd.mspdebug_argv("tilib", ["md 0xff80 0x8"])
    assert argv[:3] == ["mspdebug", "-n", "tilib"] and "--allow-fw-update" not in argv
    with pytest.raises(ValueError):
        sd.mspdebug_argv("tilib --allow-fw-update", [])


def test_lock_decode():
    assert sd.decode_lock(bytes.fromhex("ffffffff")) == "open"
    assert sd.decode_lock(bytes.fromhex("00000000")) == "open"
    assert sd.decode_lock(bytes.fromhex("55555555")) == "locked"
    assert sd.decode_lock(bytes.fromhex("aaaa0400")) == "password"


def test_regions_inside_fr2675_map():
    assert sd.REGIONS["main"] == (0x8000, 0x8000)
    assert sd.REGIONS["main"][0] + sd.REGIONS["main"][1] == 0x10000   # vectors end at FFFFh
    assert sd.REGIONS["main"][0] <= sd.SIG_ADDR < 0x10000
    spans = sorted(sd.REGIONS.values())
    assert all(a + n <= b for (a, n), (b, _) in itertools.pairwise(spans))  # no overlap


def test_parse_md_and_ihex_round_trip():
    data = bytes(range(256)) * 2
    assert sd.parse_md(_md(0xFF00, data[:128]), 0xFF00, 128) == data[:128]
    assert sd.parse_ihex(_ihex(0xBFFF0, data), 0xBFFF0, len(data)) == data   # crosses 64 KB
    with pytest.raises(ValueError):
        sd.parse_ihex(_ihex(0x8000, data[:16]), 0x8000, 32)                 # gap
    bad = _ihex(0x8000, data[:16]).replace(":10", ":11", 1)
    with pytest.raises(ValueError):
        sd.parse_ihex(bad, 0x8000, 16)


def test_blank_kind():
    assert sd.blank_kind(b"\xff" * 8) == "all FF"
    assert sd.blank_kind(b"\xff\x3f" * 4) == "vacant (3FFFh)"
    assert sd.blank_kind(b"\x31\x40\x00\x38") == ""


class _FakeFet:
    """Plays mspdebug: serves md and hexout from a memory image, records every argv."""

    def __init__(self, image: dict, flip_second_pass: bool = False):
        self.image, self.calls, self.flip = image, [], flip_second_pass

    def __call__(self, argv):
        assert argv[:3] == ["mspdebug", "-n", "tilib"]
        self.calls.append(argv)
        out = []
        for cmd in argv[3:]:
            parts = cmd.split()
            addr, n = int(parts[1], 16), int(parts[2], 16)
            data = bytes(self.image.get(addr + i, 0xFF) for i in range(n))
            if parts[0] == "md":
                out.append(_md(addr, data))
            else:
                if self.flip and parts[3].endswith("_b.hex"):
                    data = bytes([data[0] ^ 1]) + data[1:]
                with open(parts[3], "w", encoding="ascii") as f:
                    f.write(_ihex(addr, data))
        return "\n".join(out)


def test_dump_open_device(tmp_path):
    img = {0xFFFE: 0x00, 0xFFFF: 0x80, 0x8000: 0x31, 0x1800: 0x12}
    fet = _FakeFet(img)
    m = sd.dump("tilib", ["main", "info"], str(tmp_path), runner=fet)
    assert m["lock"] == "open" and m["reset_vector"] == "0x8000"
    assert len(fet.calls) == 3                       # signature + two read passes
    for call in fet.calls:
        assert all(re.match(r"^(md|hexout) ", c) for c in call[3:])
    assert m["regions"]["main"]["match"] and m["regions"]["info"]["blank"] == ""
    assert (tmp_path / "main_08000.bin").read_bytes()[0] == 0x31
    assert json.loads((tmp_path / "manifest.json").read_text())["lock"] == "open"


def test_dump_stops_when_locked(tmp_path):
    img = {0xFF80 + i: 0x55 for i in range(4)}
    fet = _FakeFet(img)
    m = sd.dump("tilib", ["main"], str(tmp_path), runner=fet)
    assert m["lock"] == "locked" and "stopped" in m
    assert len(fet.calls) == 1 and not any(tmp_path.iterdir())


def test_dump_mismatch_writes_no_bin(tmp_path):
    fet = _FakeFet({}, flip_second_pass=True)
    m = sd.dump("tilib", ["info"], str(tmp_path), runner=fet)
    assert not m["regions"]["info"]["match"] and "file" not in m["regions"]["info"]
    assert not (tmp_path / "info_01800.bin").exists()
