"""SirenVoiceKeypad mx25_spi_dump.py: read-only opcode guard, ID checks, full read compare (fake SPI)."""
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                "SirenVoiceKeypad", "firmware", "tools"))
import mx25_spi_dump as mx


class FakeMx25:
    """Minimal MX25U1635F model: answers only the read opcodes, records every opcode it sees."""

    def __init__(self, image: bytes, jedec=b"\xc2\x25\x35", sr=0x00, flaky=False):
        self.image, self.jedec, self.sr, self.flaky = image, jedec, sr, flaky
        self.ops, self.freq, self.reads = [], 1e6, 0

    def set_frequency(self, f):
        self.freq = f

    def exchange(self, out: bytes, readlen: int) -> bytes:
        op = out[0]
        self.ops.append(op)
        if op == 0xAB:
            return bytes([0x35])
        if op == 0x9F:
            return self.jedec
        if op == 0x90:
            return b"\xc2\x35"
        if op == 0x05:
            return bytes([self.sr])
        if op == 0x15:
            return b"\x00\x00"
        if op == 0x5A:
            return (b"SFDP\x06\x01\x01\xff" + b"\x00" * 8)[:readlen]
        if op == 0x03:
            a = int.from_bytes(out[1:4], "big")
            data = self.image[a:a + readlen]
            if self.flaky and self.freq > 1e6 and a == 0:
                data = bytes([data[0] ^ 0x80]) + data[1:]
            return data
        raise AssertionError(f"unexpected opcode 0x{op:02X}")


@pytest.mark.parametrize("op", [0x06, 0x02, 0x20, 0x52, 0xD8, 0x60, 0xC7, 0x01, 0xB1, 0x66, 0x99, 0xB9, 0x0B])
def test_guard_rejects_non_read_opcodes(op):
    fake = FakeMx25(b"")
    with pytest.raises(ValueError):
        mx.Mx25(fake).cmd(op)
    assert fake.ops == []


def test_probe_ids_ok():
    fake = FakeMx25(b"\x00" * 16)
    info = mx.probe_ids(mx.Mx25(fake))
    assert info["jedec"] == "c2 25 35" and info["size"] == 2 * 1024 * 1024 and info["sfdp_ok"]
    assert fake.ops[0] == 0xAB and set(fake.ops) <= set(mx.READ_OPCODES)


@pytest.mark.parametrize("jedec,sr", [(b"\xff\xff\xff", 0), (b"\x00\x00\x00", 0), (b"\xef\x40\x15", 0),
                                      (b"\xc2\x25\x35", 0x01)])
def test_probe_ids_aborts(jedec, sr):
    with pytest.raises(RuntimeError):
        mx.probe_ids(mx.Mx25(FakeMx25(b"", jedec=jedec, sr=sr)))


def test_full_dump_match_and_notes():
    img = bytes((i * 7 + (i >> 12)) & 0xFF for i in range(64 * 1024))
    fake = FakeMx25(img)
    d = mx.full_dump(mx.Mx25(fake), fake, len(img), 1e6, 4e6, log=lambda *_: None)
    assert d["match"] and d["notes"] == [] and d["image"] == img
    assert [h["freq_mhz"] for h in d["hashes"]] == [1, 1, 4] and fake.freq == 1e6
    assert set(fake.ops) == {0x03}


def test_full_dump_mismatch_at_high_clock():
    img = bytes(range(256)) * 64
    fake = FakeMx25(img, flaky=True)
    d = mx.full_dump(mx.Mx25(fake), fake, len(img), 1e6, 4e6, log=lambda *_: None)
    assert not d["match"]


def test_image_notes():
    assert mx.image_notes(b"\xff" * 64) == ["all FF", "second half mirrors the first (address bit stuck or wrong size)"]
    assert "second half" in mx.image_notes(b"\x12\x34" * 32)[0]
    assert mx.image_notes(bytes(range(64))) == []


def test_size_from_jedec():
    assert mx.size_from_jedec(b"\xc2\x28\x15") == 2 * 1024 * 1024    # MX25R1635F
    assert mx.size_from_jedec(b"\xc2\x25\x35") == 2 * 1024 * 1024    # MX25U1635F
    assert mx.size_from_jedec(b"\xc2\x25\x38") == 16 * 1024 * 1024   # MX25U12835F
    with pytest.raises(ValueError):
        mx.size_from_jedec(b"\xc2\x25\x05")
