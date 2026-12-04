#!/usr/bin/env python3
"""Extract the GW-SVK FSP0 (ffs_v001) voice/tone clips from a GD25Q128 dump as WAV files.

FSP0 layout (decoded on unit 2F48 ZCN4, see docs/re_worksheet.md section 6.2):
  * Partition header: b"ffs_v001" + 8 bytes, then 16-byte directory records
    <name:8, NUL-padded ASCII> <size:LE32> <offset:LE32> (offset relative to the partition),
    ended by a record that starts with 0x00 or 0xFF.
  * Files live in a chain of 4 KB sectors. Every sector starts with a 16-byte header
    FF FF FF FF <flag:1 = 00 in use> FF FF FF <next sector offset:LE32, FFFFFFFF = last> FF FF FF FF
    followed by 4080 payload bytes. `size` is the logical file size (payload only).
  * Clip payload: 'DOTA' <LE32 file size> 01 01 <id> 00 14 00 <rate:LE16> 00000000,
    then signed 16-bit little-endian mono PCM.

The input dump and the WAVs are vendor content: keep them outside the repository.

Usage: python tools/fsp0_extract.py FSP0_382000.bin [--out-dir DIR]
"""
import argparse
import os
import struct
import sys
import wave

SECTOR = 0x1000
SECTOR_HDR = 16
SECTOR_PAYLOAD = SECTOR - SECTOR_HDR
LAST = 0xFFFFFFFF
DOTA_HDR = 20


def directory(img: bytes):
    """Return [(name, size, offset)] from the ffs_v001 directory."""
    if img[:8] != b"ffs_v001":
        raise ValueError("not an ffs_v001 partition")
    out, o = [], 16
    while o + 16 <= len(img) and img[o] not in (0x00, 0xFF):
        name = img[o:o + 8].rstrip(b"\0").decode("ascii")
        size, off = struct.unpack("<II", img[o + 8:o + 16])
        out.append((name, size, off))
        o += 16
    return out


def read_file(img: bytes, offset: int, size: int) -> bytes:
    """Follow the sector chain from `offset` and return `size` payload bytes."""
    data, sec, seen = bytearray(), offset, set()
    while len(data) < size:
        if sec in seen or sec + SECTOR_HDR > len(img):
            raise ValueError(f"broken sector chain at 0x{sec:x}")
        seen.add(sec)
        hdr = img[sec:sec + SECTOR_HDR]
        if hdr[4] != 0x00:
            raise ValueError(f"sector 0x{sec:x} not marked in use")
        data += img[sec + SECTOR_HDR:sec + SECTOR]
        nxt = struct.unpack("<I", hdr[8:12])[0]
        if len(data) >= size:
            break
        if nxt == LAST:
            raise ValueError(f"chain ends after {len(data)} of {size} bytes")
        sec = nxt
    return bytes(data[:size])


def parse_dota(blob: bytes):
    """Return (clip_id, rate, pcm_bytes) of a DOTA clip."""
    if blob[:4] != b"DOTA":
        raise ValueError("no DOTA chunk")
    length, _v1, _v2, cid, _pad, _x, rate, _z = struct.unpack("<IBBBBHHI", blob[4:DOTA_HDR])
    if length != len(blob):
        raise ValueError(f"DOTA length {length} != file size {len(blob)}")
    pcm = blob[DOTA_HDR:]
    return cid, rate, pcm[:len(pcm) & ~1]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("dump", help="FSP0 partition dump (starts with ffs_v001)")
    ap.add_argument("--out-dir", default="svk_wav")
    a = ap.parse_args(argv)
    with open(a.dump, "rb") as f:
        img = f.read()
    os.makedirs(a.out_dir, exist_ok=True)
    for name, size, off in directory(img):
        blob = read_file(img, off, size)
        if not blob.startswith(b"DOTA"):
            print(f"{name:>4}: {size} B data {blob.hex()}")
            continue
        cid, rate, pcm = parse_dota(blob)
        path = os.path.join(a.out_dir, f"{int(name):02d}.wav" if name.isdigit() else f"{name}.wav")
        with wave.open(path, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(rate)
            w.writeframes(pcm)
        print(f"{name:>4}: id={cid:2d} {rate} Hz {len(pcm) / 2 / rate:5.2f} s -> {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
