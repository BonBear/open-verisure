#!/usr/bin/env python3
"""Find the EFR32 <-> DECT/ULE module host lines on the GW-SVK (no operator needed).

Runs the probes/pin_diff.c images (one cold boot per internal pull) and compares, for every GPIO
without a known function, the level with the module held in reset (PC6 LOW, 6 s), after the
release (8 s) and at the end of the run, plus the edges logged after the release.

    make PROBE=pin_diff BUILD=build_pin_diff_pd EXTRA_CFLAGS=-DPIN_DIFF_PULL=1
    make PROBE=pin_diff BUILD=build_pin_diff_pu EXTRA_CFLAGS=-DPIN_DIFF_PULL=2
    make                                                                     # production
    python tools/pin_diff.py

Per stage a pin reads (pull-down, pull-up): 0/1 = floating, 1/1 = driven HIGH, 0/0 = driven LOW.
A pin whose class changes when PC6 is released is wired to the module or the MSP430. For pins
with edges, the shortest level time hints at a UART bit time (e.g. 8.68 us = 115200 Bd).
The production image is flashed back and the Otii output switched off at the end (also on errors).
"""
import argparse
import json
import os
import sys
import time

import svk_bench as sb

PORTS = "ABCDEF"
N_PORTS = 6
LOG_CAP = 1024
STAGES = ["reset (6 s)", "released (8 s)", "end"]
BAUDS = [9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600]


def pin_name(k: int) -> str:
    return f"P{PORTS[k // 16]}{k % 16}"


def read_run(build: str, pwr, run_s: float) -> dict:
    syms = sb.load_syms(os.path.join(build, "svk.elf"))
    sb.flash(os.path.join(build, "svk.hex"))
    pwr.cycle()
    t0 = time.time()
    with sb.swd_session() as s:
        t = s.target
        t.resume()
        while time.time() - t0 < run_s:
            time.sleep(1.0)
        t.halt()
        r = {
            "build": build,
            "status": t.read32(syms["g_status"]),
            "pull": t.read32(syms["g_pull"]),
            "hz": t.read32(syms["g_hz"]),
            "mask": sb.read_u16_array(t, syms["g_mask"], N_PORTS),
            "snap": [sb.read_u16_array(t, syms["g_snap"] + 2 * N_PORTS * i, N_PORTS) for i in range(3)],
            "log_cnt": t.read32(syms["g_log_cnt"]),
            "edges": [t.read32(syms["g_edges"] + 4 * k) for k in range(16 * N_PORTS)],
            "minw": [t.read32(syms["g_minw"] + 4 * k) for k in range(16 * N_PORTS)],
        }
        n = min(r["log_cnt"], LOG_CAP)
        ts = bytes(t.read_memory_block8(syms["g_log_t"], 4 * n)) if n else b""
        vals = sb.read_u16_array(t, syms["g_log_val"], N_PORTS * n) if n else []
        r["log"] = [(int.from_bytes(ts[4 * i:4 * i + 4], "little"), vals[N_PORTS * i:N_PORTS * (i + 1)])
                    for i in range(n)]
        t.resume()
    return r


def bit(v: list, k: int) -> int:
    return (v[k // 16] >> (k % 16)) & 1


def classify(pd: int, pu: int) -> str:
    return {(0, 1): "float", (1, 1): "HIGH", (0, 0): "LOW", (1, 0): "odd"}[(pd, pu)]


def report(runs: dict) -> list:
    pd, pu = runs.get(1), runs.get(2)
    base = pd or pu
    pins = [k for k in range(16 * N_PORTS) if (base["mask"][k // 16] >> (k % 16)) & 1]
    lines = [f"pins under test ({len(pins)}): " + " ".join(pin_name(k) for k in pins)]
    lines.append(f"{'pin':6}" + "".join(f"{s:>18}" for s in STAGES) + "   edges pd/pu  min level time")
    hz = base["hz"] or 38_000_000
    flagged = []
    for k in pins:
        cls = []
        for i in range(3):
            if pd and pu:
                cls.append(classify(bit(pd["snap"][i], k), bit(pu["snap"][i], k)))
            else:
                cls.append(f"{'pd' if pd else 'pu'}={bit(base['snap'][i], k)}")
        e = [r["edges"][k] if r else "-" for r in (pd, pu)]
        ws = [r["minw"][k] for r in (pd, pu) if r and r["minw"][k]]
        wtxt = ""
        if ws:
            w_us = min(ws) * 1e6 / hz
            guess = min(BAUDS, key=lambda b: abs(1e6 / b - w_us))
            wtxt = f"{w_us:9.2f} us (~{guess} Bd?)"
        changed = len(set(cls)) > 1 or any(isinstance(x, int) and x for x in e)
        mark = " <==" if changed else ""
        if changed:
            flagged.append(pin_name(k))
        lines.append(f"{pin_name(k):6}" + "".join(f"{c:>18}" for c in cls) + f"   {e[0]!s:>5}/{e[1]!s:<5} {wtxt}{mark}")
    lines.append("flagged: " + (" ".join(flagged) if flagged else "none"))
    for pull, r in runs.items():
        if not r or not r["log"]:
            continue
        lines.append(f"\nfirst changes after the PC6 release ({'pull-down' if pull == 1 else 'pull-up'}, "
                     f"{r['log_cnt']} logged):")
        prev = r["log"][0][1]
        for t_cyc, v in r["log"][1:60]:
            diff = [pin_name(k) + f"={bit(v, k)}" for k in pins if bit(v, k) != bit(prev, k)]
            lines.append(f"  {t_cyc * 1e3 / hz + 6000:10.3f} ms  " + " ".join(diff))
            prev = v
    return lines


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--builds", nargs="+", default=["build_pin_diff_pd", "build_pin_diff_pu"])
    ap.add_argument("--prod-hex", default="build/svk.hex", help="production image restored at the end")
    ap.add_argument("--run", type=float, default=34.0, help="seconds per cold boot (probe runs 30 s)")
    ap.add_argument("--no-otii", action="store_true", help="bench PSU: power-cycle by hand when asked")
    ap.add_argument("--out", default="pin_diff.json")
    args = ap.parse_args()

    for b in args.builds:
        for f in ("svk.hex", "svk.elf"):
            if not os.path.exists(os.path.join(b, f)):
                sys.exit(f"missing {b}/{f}: build it first (see --help)")
    if not os.path.exists(args.prod_hex):
        sys.exit(f"missing {args.prod_hex}: run make first")
    probe_flashed = False
    pwr = sb.ManualPower() if args.no_otii else sb.OtiiArc()
    runs = {}
    try:
        pwr.power(True)
        time.sleep(0.6)
        for b in args.builds:
            probe_flashed = True   # set first: a failed flash may have erased sectors
            r = read_run(b, pwr, args.run)
            if r["status"] != 3:
                print(f"[!] {b}: g_status={r['status']} (expected 3 = done); results may be partial")
            runs[r["pull"]] = r
            print(f"[+] {b}: pull={r['pull']} log={r['log_cnt']} hz={r['hz']}", flush=True)
        with open(args.out, "w") as f:
            json.dump(list(runs.values()), f, indent=1)
        print("\n".join(report(runs)))
        print(f"\n[+] Saved {args.out}")
    finally:
        try:
            if probe_flashed:
                sb.restore_production(args.prod_hex)
        finally:
            pwr.close()   # runs even if the restore is interrupted
    return 0


if __name__ == "__main__":
    sys.exit(main())
