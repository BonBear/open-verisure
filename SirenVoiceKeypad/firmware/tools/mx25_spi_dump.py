#!/usr/bin/env python3
"""Read-only dump of the GW-SVK DECT/ULE module's MX25 1.8 V SPI flash (worksheet 6.3.1).

Reader: FT232H (pyftdi) through a fixed-direction 3.3 V -> 1.8 V translator (SN74LVC1T45, VCCB
from MX25 pin 8): AD0 SCLK, AD1 SI (MOSI), AD2 SO (MISO), AD3 CS#. The board runs the
probes/dect_hold.c image, which holds PC6 LOW so the DECT/ULE SoC stays in reset.

Read-only by construction: every SPI transfer goes through Mx25.cmd(), which refuses any opcode
outside READ_OPCODES (AB 9F 90 05 15 5A 03). No write-enable, write, erase or status-write opcode
exists in this tool.

Steps: AB (wake), 9F/90 IDs, 05/15 status/config (abort if WIP), SFDP header; with --full also
read the whole array twice at --freq and once at --freq2, compare SHA-256, check for blank and
mirrored images, and write the image + manifest.json. The image is vendor firmware: written
outside the repository by default (inside it only the git-ignored scratch/), never commit it.

    python tools/mx25_spi_dump.py --vcc-checked                 # IDs, status, SFDP only
    python tools/mx25_spi_dump.py --vcc-checked --full          # full read-only dump
Needs: pip install pyftdi (and the FT232H on WinUSB/libusb, e.g. via Zadig).
"""
import argparse
import hashlib
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.realpath(os.path.join(HERE, "..", "..", ".."))

READ_OPCODES = {0xAB: "RES/wake", 0x9F: "RDID", 0x90: "REMS", 0x05: "RDSR", 0x15: "RDCR",
                0x5A: "RDSFDP", 0x03: "READ"}
MACRONIX = 0xC2
CHUNK = 4096


class Mx25:
    """Read-only command layer over a pyftdi-like SPI port (exchange(out, readlen) -> bytes)."""

    def __init__(self, port):
        self.port = port

    def cmd(self, op: int, tail: bytes = b"", readlen: int = 0) -> bytes:
        if op not in READ_OPCODES:
            raise ValueError(f"refusing SPI opcode 0x{op:02X}: not a read-only command")
        return bytes(self.port.exchange(bytes([op]) + tail, readlen))

    def wake(self) -> int:
        return self.cmd(0xAB, b"\x00\x00\x00", 1)[0]          # electronic ID after 3 dummies

    def jedec(self) -> bytes:
        return self.cmd(0x9F, readlen=3)

    def rems(self) -> bytes:
        return self.cmd(0x90, b"\x00\x00\x00", 2)

    def status(self) -> int:
        return self.cmd(0x05, readlen=1)[0]

    def config(self) -> bytes:
        return self.cmd(0x15, readlen=2)

    def sfdp(self, addr: int = 0, n: int = 16) -> bytes:
        return self.cmd(0x5A, addr.to_bytes(3, "big") + b"\x00", n)   # 1 dummy byte

    def read(self, addr: int, n: int) -> bytes:
        out = bytearray()
        while n > 0:
            k = min(CHUNK, n)
            out += self.cmd(0x03, addr.to_bytes(3, "big"), k)
            addr += k
            n -= k
        return bytes(out)


def size_from_jedec(jid: bytes) -> int:
    """Capacity byte -> bytes. 0x10..0x1A = 2**code (MX25R1635F: C2 28 15); Macronix 1.8 V U
    series use 0x30..0x3A = 2**(code - 0x20) (MX25U1635F: C2 25 35 = 2 MiB)."""
    code = jid[2]
    if 0x30 <= code <= 0x3A:
        code -= 0x20
    if not 0x10 <= code <= 0x1A:
        raise ValueError(f"unexpected capacity code 0x{jid[2]:02X} in JEDEC ID {jid.hex(' ')}")
    return 1 << code


def image_notes(img: bytes) -> list:
    notes = []
    if all(b == 0xFF for b in img):
        notes.append("all FF")
    elif all(b == 0x00 for b in img):
        notes.append("all 00")
    half = len(img) // 2
    if half and img[:half] == img[half:]:
        notes.append("second half mirrors the first (address bit stuck or wrong size)")
    return notes


def probe_ids(fl: Mx25) -> dict:
    """Wake, IDs, status, SFDP. Raises RuntimeError on any abort condition of the worksheet."""
    res = fl.wake()
    jid = fl.jedec()
    info = {"res_id": f"{res:02X}", "jedec": jid.hex(" "), "rems": fl.rems().hex(" ")}
    if jid in (b"\xff\xff\xff", b"\x00\x00\x00"):
        raise RuntimeError(f"JEDEC ID {jid.hex(' ')}: no answer (check wiring, VCCB, HOLD#/WP#)")
    if jid[0] != MACRONIX:
        raise RuntimeError(f"JEDEC ID {jid.hex(' ')} does not start with C2: abort")
    sr = fl.status()
    info["status"] = f"{sr:02X}"
    info["config"] = fl.config().hex(" ")
    info["qe"] = bool(sr & 0x40)
    if sr & 0x01:
        raise RuntimeError(f"status 0x{sr:02X}: WIP set, something is writing: abort")
    hdr = fl.sfdp(0, 16)
    info["sfdp"] = hdr.hex(" ")
    info["sfdp_ok"] = hdr[:4] == b"SFDP"
    info["size"] = size_from_jedec(jid)
    return info


def full_dump(fl: Mx25, port, size: int, freq: float, freq2: float, log=print) -> dict:
    reads = []
    for f in (freq, freq, freq2):
        port.set_frequency(f)
        log(f"[i] reading {size} B at {f / 1e6:g} MHz")
        img = fl.read(0, size)
        reads.append((f, img, hashlib.sha256(img).hexdigest()))
    port.set_frequency(freq)
    hashes = [h for _, _, h in reads]
    return {"hashes": [{"freq_mhz": f / 1e6, "sha256": h} for f, _, h in reads],
            "match": len(set(hashes)) == 1, "notes": image_notes(reads[0][1]), "image": reads[0][1]}


def open_port(url: str, freq: float):
    # optional dependency, imported only on the bench
    from pyftdi.spi import SpiController
    ctrl = SpiController()
    ctrl.configure(url)
    return ctrl, ctrl.get_port(cs=0, freq=freq, mode=0)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--url", default="ftdi://ftdi:232h/1", help="pyftdi URL of the FT232H")
    ap.add_argument("--freq", type=float, default=1e6, help="SPI clock for the IDs and reads 1+2")
    ap.add_argument("--freq2", type=float, default=4e6, help="SPI clock for the third read")
    ap.add_argument("--full", action="store_true", help="read the whole array (else IDs only)")
    ap.add_argument("--vcc-checked", action="store_true",
                    help="confirm: MX25 pin 8 reads 1.75-1.90 V, translator VCCB on pin 8, high-Z test passed")
    ap.add_argument("--out-dir", default=os.path.join(os.path.expanduser("~"), "svk_mx25_dump"))
    args = ap.parse_args()

    if not args.vcc_checked:
        sys.exit("refusing to start: do worksheet 6.3.1 steps 1-4 first, then pass --vcc-checked")
    if args.freq > 4e6 or args.freq2 > 4e6:
        sys.exit("refusing SPI clocks above 4 MHz through the translator and clip leads")
    out = os.path.realpath(args.out_dir)
    scratch = os.path.join(REPO, "scratch")
    if os.path.commonpath([REPO, out]) == REPO and os.path.commonpath([scratch, out]) != scratch:
        sys.exit(f"refusing --out-dir inside the repository ({out}): the image is vendor firmware")

    ctrl, port = open_port(args.url, args.freq)
    try:
        fl = Mx25(port)
        try:
            info = probe_ids(fl)
        except RuntimeError as e:
            print(f"[!] {e}")
            return 2
        print(f"[i] RES {info['res_id']}  JEDEC {info['jedec']}  REMS {info['rems']}  SR {info['status']} "
              f"CR {info['config']}  SFDP {'ok' if info['sfdp_ok'] else 'missing'}  size {info['size']} B")
        if not args.full:
            return 0
        d = full_dump(fl, port, info["size"], args.freq, args.freq2)
    finally:
        ctrl.terminate()
    os.makedirs(out, exist_ok=True)
    manifest = dict(info, hashes=d["hashes"], match=d["match"], notes=d["notes"])
    if d["match"] and not d["notes"]:
        name = f"mx25_{info['jedec'].replace(' ', '')}.bin"
        with open(os.path.join(out, name), "wb") as f:
            f.write(d["image"])
        manifest["file"] = name
    with open(os.path.join(out, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=1)
    for h in d["hashes"]:
        print(f"  {h['freq_mhz']:g} MHz  {h['sha256']}")
    print(f"[{'+' if 'file' in manifest else '!'}] match={d['match']} notes={d['notes'] or 'none'} -> {out}")
    return 0 if "file" in manifest else 1


if __name__ == "__main__":
    sys.exit(main())
