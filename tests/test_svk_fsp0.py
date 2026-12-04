"""SirenVoiceKeypad fsp0_extract.py: ffs_v001 directory, 4 KB sector chain, DOTA clips (synthetic)."""
import os
import struct
import sys
import wave

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                "SirenVoiceKeypad", "firmware", "tools"))
import fsp0_extract as fx


def _sector(payload: bytes, nxt: int) -> bytes:
    hdr = b"\xff" * 4 + b"\x00" + b"\xff" * 3 + struct.pack("<I", nxt) + b"\xff" * 4
    return hdr + payload.ljust(fx.SECTOR_PAYLOAD, b"\xff")


def _image(files):
    """files: [(name, blob)] -> image with each file in consecutive chained sectors."""
    img = bytearray(b"\xff" * 0x1000)
    img[:16] = b"ffs_v001" + b"\xff" * 8
    sec = 0x1000
    for i, (name, blob) in enumerate(files):
        img[16 + 16 * i:32 + 16 * i] = name.encode().ljust(8, b"\0") + struct.pack("<II", len(blob), sec)
        chunks = [blob[k:k + fx.SECTOR_PAYLOAD] for k in range(0, len(blob), fx.SECTOR_PAYLOAD)]
        for j, c in enumerate(chunks):
            nxt = sec + fx.SECTOR if j + 1 < len(chunks) else fx.LAST
            img += _sector(c, nxt)
            sec += fx.SECTOR
    return bytes(img)


def _dota(cid: int, pcm: bytes, rate: int = 24000) -> bytes:
    n = fx.DOTA_HDR + len(pcm)
    return b"DOTA" + struct.pack("<IBBBBHHI", n, 1, 1, cid, 0, 0x14, rate, 0) + pcm


def test_clip_spanning_sectors_skips_sector_headers(tmp_path):
    pcm = bytes(range(256)) * 40  # 10240 B: three sectors, no header bytes may leak in
    img = _image([("3", _dota(3, pcm)), ("ver", b"\x01\x01\x06\x00")])
    d = fx.directory(img)
    assert [e[0] for e in d] == ["3", "ver"]
    cid, rate, out = fx.parse_dota(fx.read_file(img, d[0][2], d[0][1]))
    assert (cid, rate, out) == (3, 24000, pcm)
    assert fx.read_file(img, d[1][2], d[1][1]) == b"\x01\x01\x06\x00"

    p = tmp_path / "dump.bin"
    p.write_bytes(img)
    assert fx.main([str(p), "--out-dir", str(tmp_path / "wav")]) == 0
    with wave.open(str(tmp_path / "wav" / "03.wav"), "rb") as w:
        assert (w.getframerate(), w.getsampwidth(), w.readframes(10 ** 6)) == (24000, 2, pcm)


def test_errors():
    with pytest.raises(ValueError):
        fx.directory(b"\xff" * 64)
    img = bytearray(_image([("1", _dota(1, b"\0" * 5000))]))
    struct.pack_into("<I", img, 0x1000 + 8, fx.LAST)  # chain cut after the first sector
    with pytest.raises(ValueError, match="chain ends"):
        fx.read_file(bytes(img), 0x1000, fx.DOTA_HDR + 5000)
    struct.pack_into("<I", img, 0x1000 + 8, 0x1000)  # loop back to itself
    with pytest.raises(ValueError, match="broken"):
        fx.read_file(bytes(img), 0x1000, fx.DOTA_HDR + 5000)
    with pytest.raises(ValueError, match="DOTA length"):
        fx.parse_dota(_dota(1, b"\0" * 8) + b"\0\0")
