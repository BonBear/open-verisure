#!/usr/bin/env python3
"""Read-only Spy-Bi-Wire dump of the GW-SVK MSP430FR2675 (CapTIvate keypad) with mspdebug.

Reads the JTAG signatures first and stops if the device is locked. Then it reads every region
twice in two separate mspdebug sessions ("hexout" only), compares SHA-256 and writes one .bin per
region plus manifest.json. Worksheet: docs/re_worksheet.md section 7.

Read-only by construction: every mspdebug command is built here from REGIONS and checked against
an allowlist ("md" and "hexout" with numeric arguments) before mspdebug starts. Never add
erase/prog/load/mw/fill/unlock commands, never pass --allow-fw-update (the eZ-FET firmware update
is the operator's decision) and never answer an unlock or mass-erase prompt from any other tool.

The dumps are the vendor's firmware: they are written outside the repository by default (inside
it only the git-ignored scratch/ is accepted) and must never be committed.

Usage:
    python tools/msp430_sbw_dump.py --dry-run              # print the mspdebug commands only
    python tools/msp430_sbw_dump.py [--driver tilib] [--regions main info tlv] [--out-dir DIR]
Needs mspdebug on PATH (tilib driver: MSP Debug Stack MSP430.dll / libmsp430.so).
"""
import argparse
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.realpath(os.path.join(HERE, "..", "..", ".."))

# MSP430FR2675 memory organization (datasheet SLASEO5D, table 9-31): name -> (start, length).
REGIONS = {
    "bsl1": (0x01000, 0x0800),      # BSL1 ROM, 2 KB
    "info": (0x01800, 0x0200),      # information FRAM, 512 B
    "tlv": (0x01A00, 0x0100),       # device descriptors (TLV); 1A00h..1A31h listed, CRC to 1AF7h
    "main": (0x08000, 0x8000),      # main FRAM 32 KB incl. vectors and signatures FF80h..FFFFh
    "rom_lib": (0xC0000, 0x4000),   # CapTIvate + driver library ROM, 16 KB
    "bsl2": (0xFFC00, 0x0400),      # BSL2 ROM, 1 KB
}
DEFAULT_REGIONS = ["tlv", "info", "main", "rom_lib", "bsl1", "bsl2"]
SIG_ADDR = 0xFF80                   # JTAG signature 1 (FF80h) and 2 (FF82h)
ALLOWED_VERBS = ("md", "hexout")
_CMD_RE = re.compile(r"^(md|hexout) 0x[0-9a-f]{1,5} 0x[0-9a-f]{1,5}( [\w./:\\-]+)?$")


def check_cmd(cmd: str) -> str:
    """Raise unless cmd is a read-only md/hexout command built by this tool."""
    if not _CMD_RE.match(cmd) or cmd.split()[0] not in ALLOWED_VERBS:
        raise ValueError(f"refusing non-read-only mspdebug command: {cmd!r}")
    return cmd


def mspdebug_argv(driver: str, cmds: list) -> list:
    if not re.fullmatch(r"[a-z0-9-]+", driver):
        raise ValueError(f"bad driver name {driver!r}")
    # -n: skip ~/.mspdebug so no startup file can add commands
    return ["mspdebug", "-n", driver] + [check_cmd(c) for c in cmds]


def decode_lock(sig: bytes) -> str:
    """JTAG signatures (FR2xx/FR4xx family guide SLAU445; confirm on the bench).

    5555h/5555h = JTAG locked without password, AAAAh in signature 1 = password protected,
    anything else = open.
    """
    s1 = int.from_bytes(sig[0:2], "little")
    s2 = int.from_bytes(sig[2:4], "little")
    if s1 == 0x5555 and s2 == 0x5555:
        return "locked"
    if s1 == 0xAAAA:
        return "password"
    return "open"


def parse_md(text: str, addr: int, length: int) -> bytes:
    """Parse mspdebug 'md' lines such as '    0ff80: ff ff ff ff ... |....|'."""
    mem = {}
    for line in text.splitlines():
        m = re.match(r"^\s*([0-9a-fA-F]{4,5}):((?:\s[0-9a-fA-F]{2}){1,16})", line)
        if m:
            base = int(m.group(1), 16)
            for i, b in enumerate(m.group(2).split()):
                mem[base + i] = int(b, 16)
    missing = [a for a in range(addr, addr + length) if a not in mem]
    if missing:
        raise ValueError(f"md output lacks 0x{missing[0]:05X}")
    return bytes(mem[a] for a in range(addr, addr + length))


def parse_ihex(text: str, addr: int, length: int) -> bytes:
    """Intel HEX (types 00/01/02/04) -> bytes for [addr, addr+length); gaps are an error."""
    mem, upper = {}, 0
    for n, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise ValueError(f"line {n}: not Intel HEX")
        raw = bytes.fromhex(line[1:])
        if len(raw) < 5 or len(raw) != raw[0] + 5 or sum(raw) & 0xFF:
            raise ValueError(f"line {n}: bad length or checksum")
        cnt, off, typ, data = raw[0], int.from_bytes(raw[1:3], "big"), raw[3], raw[4:4 + raw[0]]
        if typ == 0x00:
            for i in range(cnt):
                mem[upper + off + i] = data[i]
        elif typ == 0x01:
            break
        elif typ == 0x02:
            upper = int.from_bytes(data, "big") << 4
        elif typ == 0x04:
            upper = int.from_bytes(data, "big") << 16
    missing = [a for a in range(addr, addr + length) if a not in mem]
    if missing:
        raise ValueError(f"hex file lacks 0x{missing[0]:05X}")
    return bytes(mem[a] for a in range(addr, addr + length))


def blank_kind(data: bytes) -> str:
    """'' if the region holds data; else what it looks like (erased FRAM, vacant memory)."""
    if all(b == 0xFF for b in data):
        return "all FF"
    if all(b == 0x00 for b in data):
        return "all 00"
    if data == b"\xff\x3f" * (len(data) // 2):
        return "vacant (3FFFh)"
    return ""


def run_mspdebug(argv: list) -> str:
    """Run mspdebug with stdin closed so it can never be answered interactively."""
    p = subprocess.run(argv, check=False, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=300)
    out = p.stdout + p.stderr
    if p.returncode != 0:
        raise RuntimeError(f"mspdebug exit {p.returncode}:\n{out.strip()[-1500:]}")
    return out


def read_pass(driver: str, regions: list, tmp: str, tag: str, runner=run_mspdebug) -> dict:
    """One mspdebug session: hexout every region into tmp, return {name: bytes}."""
    cmds, files = [], {}
    for name in regions:
        start, length = REGIONS[name]
        # forward slashes: mspdebug treats backslashes in arguments as escapes
        files[name] = os.path.join(tmp, f"{name}_{tag}.hex").replace("\\", "/")
        cmds.append(f"hexout 0x{start:x} 0x{length:x} {files[name]}")
    runner(mspdebug_argv(driver, cmds))
    out = {}
    for name in regions:
        start, length = REGIONS[name]
        with open(files[name], encoding="ascii") as f:
            out[name] = parse_ihex(f.read(), start, length)
    return out


def dump(driver: str, regions: list, out_dir: str, runner=run_mspdebug) -> dict:
    """Signature check, two read passes, compare, write bins + manifest. Returns the manifest."""
    sig_txt = runner(mspdebug_argv(driver, [f"md 0x{SIG_ADDR:x} 0x8"]))
    sig = parse_md(sig_txt, SIG_ADDR, 8)
    lock = decode_lock(sig)
    manifest = {"device": "MSP430FR2675", "driver": driver, "jtag_signatures": sig.hex(" "),
                "lock": lock, "regions": {}}
    if lock != "open":
        manifest["stopped"] = f"JTAG {lock}: no further access (user decides)"
        return manifest
    with tempfile.TemporaryDirectory(prefix="msp430_sbw_") as tmp:
        a = read_pass(driver, regions, tmp, "a", runner)
        b = read_pass(driver, regions, tmp, "b", runner)
    os.makedirs(out_dir, exist_ok=True)
    for name in regions:
        start, length = REGIONS[name]
        ha, hb = hashlib.sha256(a[name]).hexdigest(), hashlib.sha256(b[name]).hexdigest()
        entry = {"start": f"0x{start:05X}", "length": length, "sha256": ha, "match": ha == hb,
                 "blank": blank_kind(a[name])}
        if ha == hb:
            path = os.path.join(out_dir, f"{name}_{start:05X}.bin")
            with open(path, "wb") as f:
                f.write(a[name])
            entry["file"] = os.path.basename(path)
        manifest["regions"][name] = entry
    if "main" in a:
        manifest["reset_vector"] = f"0x{int.from_bytes(a['main'][-2:], 'little'):04X}"
    with open(os.path.join(out_dir, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=1)
    return manifest


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--driver", default="tilib", help="mspdebug driver (tilib for eZ-FET/MSP-FET)")
    ap.add_argument("--regions", nargs="+", default=DEFAULT_REGIONS, choices=sorted(REGIONS))
    ap.add_argument("--out-dir", default=os.path.join(os.path.expanduser("~"), "svk_msp430_dump"))
    ap.add_argument("--dry-run", action="store_true", help="print the mspdebug commands and exit")
    args = ap.parse_args()

    out = os.path.realpath(args.out_dir)
    if os.path.commonpath([REPO, out]) == REPO and \
            os.path.commonpath([os.path.join(REPO, "scratch"), out]) != os.path.join(REPO, "scratch"):
        sys.exit(f"refusing --out-dir inside the repository ({out}): dumps hold vendor firmware")
    if args.dry_run:
        print(shlex.join(mspdebug_argv(args.driver, [f"md 0x{SIG_ADDR:x} 0x8"])))
        for tag in ("a", "b"):
            cmds = [f"hexout 0x{REGIONS[r][0]:x} 0x{REGIONS[r][1]:x} TMP/{r}_{tag}.hex" for r in args.regions]
            print(shlex.join(mspdebug_argv(args.driver, cmds)))
        return 0
    if not shutil.which("mspdebug"):
        sys.exit("mspdebug not found on PATH")
    m = dump(args.driver, args.regions, out)
    print(f"[i] JTAG signatures {m['jtag_signatures']} -> {m['lock']}")
    if m.get("stopped"):
        print(f"[!] {m['stopped']}")
        return 2
    bad = [n for n, e in m["regions"].items() if not e["match"]]
    for n, e in m["regions"].items():
        print(f"  {n:8s} {e['start']} {e['length']:6d} B match={e['match']} {e['blank'] or 'data'} "
              f"{e['sha256'][:16]}")
    print(f"[+] reset vector {m.get('reset_vector')}, written to {out}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
