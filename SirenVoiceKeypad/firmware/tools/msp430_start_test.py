#!/usr/bin/env python3
"""Try the CapTIvate start candidates on GW-SVK without an operator (worksheet section 3, item 2).

Each build is the msp430_probe image with -DMSP430_START_TEST=<n> (none = baseline). The board is
cold-booted, left running for --run seconds, and the raw-data sweep is read over SWD. Sensing counts
as started when the 16-bit raw counts are non-zero; byte 5 of the "18 03" reply payload (base + x)
then moves from 0xE9 to near the stock 0x34 (0x35 on 2026-12-04). "02" events are logged too.
Result 2026-12-04: only builds 8 and 9 start sensing (3 s without "02" polls after the init, then
"15 01" and "17 02 00 00" before each "18" sweep).

    make PROBE=msp430_probe                                                  # baseline
    make PROBE=msp430_probe BUILD=build_start1 EXTRA_CFLAGS=-DMSP430_START_TEST=1   # ... =9
    make                                                                     # production
    python tools/msp430_start_test.py --builds build_msp430_probe build_start1 ... build_start9

The production image is flashed back and the Otii output switched off at the end (also on errors).
"""
import argparse
import json
import os
import sys
import time

import svk_bench as sb

N_X, N_Y, N_EVT = 24, 8, 32
UNSET_BASE = 0xE9   # base seen while the element table is not set up


def run_build(build: str, pwr, run_s: float) -> dict:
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
        r18 = bytes(t.read_memory_block8(syms["g_r18"], N_X * N_Y * 6))
        ok = bytes(t.read_memory_block8(syms["g_r18_ok"], N_X * N_Y))
        mx = sb.read_u16_array(t, syms["g_r18_max"], N_X * N_Y)
        r11 = bytes(t.read_memory_block8(syms["g_r11"], 30))
        evt_cnt = t.read32(syms["g_evt_cnt"])
        evts = sb.read_u16_array(t, syms["g_evt_log"], N_EVT)
        evt_ms = [t.read32(syms["g_evt_ms"] + 4 * i) for i in range(N_EVT)]
        res = {"build": build, "init_ok": t.read8(syms["g_init_ok"]), "loops": t.read32(syms["g_loops"]),
               "r18_fail": t.read32(syms["g_r18_fail"]), "events": evt_cnt}
        t.resume()
    cell = lambda x, y: r18[(x * N_Y + y) * 6:(x * N_Y + y) * 6 + 6]
    bases = sorted({(cell(x, y)[4] - x) & 0xFF for x in range(N_X) for y in range(N_Y) if ok[x * N_Y + y]})
    nonzero = sum(1 for v in mx if v not in (0, 0xFFFF))
    res.update({
        "bases": [f"{b:02X}" for b in bases],
        "nonzero_max_counts": nonzero,
        "sample_x0_y7": cell(0, 7).hex(" "), "sample_x13_y7": cell(0x13, 7).hex(" "),
        "event_log": [f"{e:04X}@{m}ms" for e, m in zip(evts[:min(evt_cnt, N_EVT)], evt_ms)],
        "r11_nonzero": any(r11),
        "started": nonzero > 0 and UNSET_BASE not in bases,
    })
    return res


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--builds", nargs="+", required=True, help="probe build dirs to run in turn")
    ap.add_argument("--prod-hex", default="build/svk.hex", help="production image restored at the end")
    ap.add_argument("--run", type=float, default=15.0, help="seconds per cold boot")
    ap.add_argument("--no-otii", action="store_true", help="bench PSU: power-cycle by hand when asked")
    ap.add_argument("--out", default="msp430_start_test.json")
    args = ap.parse_args()

    for b in args.builds:
        for f in ("svk.hex", "svk.elf"):
            if not os.path.exists(os.path.join(b, f)):
                sys.exit(f"missing {b}/{f}: build it first (see --help)")
    if not os.path.exists(args.prod_hex):
        sys.exit(f"missing {args.prod_hex}: run make first")
    probe_flashed = False
    pwr = sb.ManualPower() if args.no_otii else sb.OtiiArc()
    results = []
    try:
        pwr.power(True)
        time.sleep(0.6)
        for b in args.builds:
            probe_flashed = True   # set first: a failed flash may have erased sectors
            r = run_build(b, pwr, args.run)
            results.append(r)
            print(f"== {b}: started={r['started']} init_ok={r['init_ok']} bases={r['bases']} "
                  f"nonzero={r['nonzero_max_counts']} events={r['events']} {r['event_log'][:6]} "
                  f"r11={r['r11_nonzero']} loops={r['loops']} fail={r['r18_fail']} "
                  f"x0={r['sample_x0_y7']}", flush=True)
            with open(args.out, "w") as f:
                json.dump(results, f, indent=1)
        print(f"[+] Saved {args.out}")
    finally:
        try:
            if probe_flashed:
                sb.restore_production(args.prod_hex)
        finally:
            pwr.close()   # runs even if the restore is interrupted
    return 0


if __name__ == "__main__":
    sys.exit(main())
