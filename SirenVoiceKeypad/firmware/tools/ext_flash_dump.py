#!/usr/bin/env python3
"""Read-only dump of the GW-SVK GD25Q128EWIG SPI flash (partition table + partitions) over SWD.

Flashes probes/ext_flash_dump.c (READ/JEDEC/wake commands only, no write or erase), reads the
partition table at 0x000000 and the selected partitions in 16 KB blocks, reads every partition
a second time and compares SHA-256, restores the production image and switches the Otii OFF.

The dumps contain the vendor's firmware and audio: they are written outside the repository by
default and must never be committed.

Build first (from SirenVoiceKeypad/firmware):  make PROBE=ext_flash_dump && make
Usage: python tools/ext_flash_dump.py [--parts BEFR BNRF BDEC] [--all] [--out-dir DIR] [--no-otii]
"""
import argparse
import hashlib
import json
import os
import sys
import time

import svk_bench as sb

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)
FLASH_SIZE = 16 * 1024 * 1024
BLOCK = 16384

# Partition map decoded on 2F48 ZCN4 (offset, size); used when the table cannot be parsed.
KNOWN_PARTS = {
    "GATO": (0x001000, 0x1000), "FOTA": (0x002000, 0x1C0000), "BEFR": (0x1C2000, 0x80000),
    "BNRF": (0x242000, 0x40000), "BDEC": (0x282000, 0x100000), "FSP0": (0x382000, 0xC5E000),
    "REC0": (0xFE0000, 0x20000),
}


class Reader:
    def __init__(self, t, syms):
        self.t, self.syms = t, syms

    def read(self, addr: int, length: int) -> bytes:
        t, s = self.t, self.syms
        data = bytearray()
        while length > 0:
            n = min(BLOCK, length)
            seq = (t.read32(s["g_req_seq"]) + 1) & 0xFFFFFFFF
            t.write32(s["g_req_addr"], addr)
            t.write32(s["g_req_len"], n)
            t.write32(s["g_req_seq"], seq)
            t0 = time.time()
            while t.read32(s["g_ack_seq"]) != seq:
                if time.time() - t0 > 5:
                    raise TimeoutError(f"no ack for 0x{addr:06X}")
            if t.read32(s["g_ack_len"]) != n:
                raise RuntimeError(f"probe served {t.read32(s['g_ack_len'])} B instead of {n} B")
            data += bytes(t.read_memory_block8(s["g_buf"], n))
            addr += n
            length -= n
        return bytes(data)


def parse_table(raw: bytes) -> dict:
    """16-byte big-endian records: 4-char name, offset, size, (reserved)."""
    parts = {}
    for i in range(0, len(raw) - 15, 16):
        rec = raw[i:i + 16]
        name = rec[:4]
        if not all(0x20 < c < 0x7F for c in name):
            break
        off = int.from_bytes(rec[4:8], "big")
        size = int.from_bytes(rec[8:12], "big")
        if off < FLASH_SIZE and 0 < size <= FLASH_SIZE - off:
            parts[name.decode()] = (off, size)
    return parts


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", default=os.path.join(FW, "build_ext_flash_dump"))
    ap.add_argument("--prod-hex", default=os.path.join(FW, "build", "svk.hex"))
    ap.add_argument("--parts", nargs="*", default=["GATO", "BEFR", "BNRF", "BDEC"])
    ap.add_argument("--all", action="store_true", help="dump the whole 16 MB instead")
    ap.add_argument("--out-dir", default=os.path.join(os.path.expanduser("~"), "svk_flash_dump"))
    ap.add_argument("--no-otii", action="store_true", help="power the board by hand")
    args = ap.parse_args()

    repo = os.path.realpath(os.path.join(FW, "..", ".."))
    out = os.path.realpath(args.out_dir)
    if os.path.commonpath([repo, out]) == repo and not out.startswith(os.path.join(repo, "scratch")):
        sys.exit(f"refusing --out-dir inside the repository ({out}): dumps hold vendor firmware/audio")
    syms = sb.load_syms(os.path.join(args.build, "svk.elf"))
    os.makedirs(args.out_dir, exist_ok=True)
    report = {"parts": {}}
    for f in (os.path.join(args.build, "svk.hex"), args.prod_hex):
        if not os.path.exists(f):
            sys.exit(f"missing {f}: build it first (see --help)")
    probe_flashed = False
    pwr = sb.ManualPower() if args.no_otii else sb.OtiiArc()
    try:
        pwr.power(True)
        time.sleep(0.6)
        probe_flashed = True   # set first: a failed flash may have erased sectors
        sb.flash(os.path.join(args.build, "svk.hex"))
        with sb.swd_session() as s:
            t = s.target
            t.resume()
            t0 = time.time()
            while t.read32(syms["g_status"]) == 0 and time.time() - t0 < 10:
                time.sleep(0.2)
            status = t.read32(syms["g_status"])
            report["jedec"] = f"0x{t.read32(syms['g_jedec']):06X}"
            print(f"probe status=0x{status:X} JEDEC={report['jedec']}")
            if status != 1 or report["jedec"] != "0xC84018":
                raise RuntimeError("probe not ready or unexpected JEDEC ID")
            rd = Reader(t, syms)
            table = rd.read(0, 0x1000)
            with open(os.path.join(args.out_dir, "table_000000.bin"), "wb") as f:
                f.write(table)
            parts = parse_table(table) or KNOWN_PARTS
            report["table"] = {k: [f"0x{o:06X}", f"0x{n:X}"] for k, (o, n) in parts.items()}
            print("partition table:", report["table"])
            todo = {"ALL": (0, FLASH_SIZE)} if args.all else {p: parts[p] for p in args.parts if p in parts}
            for name, (off, size) in todo.items():
                t1 = time.time()
                a = rd.read(off, size)
                rate = size / max(time.time() - t1, 1e-3) / 1024
                b = rd.read(off, size)
                ha, hb = hashlib.sha256(a).hexdigest(), hashlib.sha256(b).hexdigest()
                path = os.path.join(args.out_dir, f"{name}_{off:06X}.bin")
                with open(path, "wb") as f:
                    f.write(a)
                blank = sum(1 for x in a if x == 0xFF) / len(a)
                report["parts"][name] = {"offset": f"0x{off:06X}", "size": size, "sha256": ha,
                                         "stable": ha == hb, "erased_ratio": round(blank, 3),
                                         "head": a[:32].hex(" ")}
                print(f"  {name}: {size} B at 0x{off:06X} ({rate:.0f} KB/s) stable={ha == hb} "
                      f"erased={blank:.1%} sha256={ha[:16]}... head={a[:16].hex(' ')}")
        with open(os.path.join(args.out_dir, "report.json"), "w") as f:
            json.dump(report, f, indent=1)
        print(f"[+] Dumps and report.json in {args.out_dir}")
    finally:
        try:
            if probe_flashed:
                sb.restore_production(args.prod_hex)
        finally:
            pwr.close()   # runs even if the restore is interrupted
    return 0


if __name__ == "__main__":
    sys.exit(main())
