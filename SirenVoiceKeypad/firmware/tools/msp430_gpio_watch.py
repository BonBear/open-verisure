#!/usr/bin/env python3
"""Look for an MSP430 -> EFR32 attention/IRQ line on the free GW-SVK pins (no operator needed).

Runs the msp430_probe image built with -DMSP430_GPIO_WATCH=<1|2|3>. The probe logs every edge on
PB11 PB12 PB14 PC6 PC7 PC8 PD14 PF2 PF3 in firmware (much faster than SWD polling), with stage
markers for the stock init, backlight-on and one PC6 MSP430 reset ~20 s into the loop. Each build is
flashed in turn, the board is cold-booted, and the edge log is read after --run seconds. Comparing
the pull-none / pull-down / pull-up builds tells driven lines from floating ones (a driven line
reads the same whatever the internal pull).

    make PROBE=msp430_probe BUILD=build_gpio_watch1 EXTRA_CFLAGS=-DMSP430_GPIO_WATCH=1   # also =2, =3
    make                                                                                # production
    python tools/msp430_gpio_watch.py --builds build_gpio_watch1 build_gpio_watch2 build_gpio_watch3

The production image is flashed back and the Otii output switched off at the end (also on errors).
"""
import argparse
import json
import os
import sys
import time

import svk_bench as sb

PINS = ["PB11", "PB12", "PB14", "PC6", "PC7", "PC8", "PD14", "PF2", "PF3"]
STAGES = {1: "stock init start", 2: "stock init done", 3: "backlight on", 4: "PC6 reset pulse",
          5: "2nd stock init start", 6: "2nd stock init done"}
N_WLOG = 256
WMARK = 0x8000


def fmt(v: int) -> str:
    return " ".join(f"{p}={(v >> i) & 1}" for i, p in enumerate(PINS))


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
        cnt = t.read32(syms["g_wlog_cnt"])
        pins = sb.read_u16_array(t, syms["g_wlog_pins"], N_WLOG)
        ms = [t.read32(syms["g_wlog_ms"] + 4 * i) for i in range(N_WLOG)]
        edges = sb.read_u16_array(t, syms["g_wedges"], len(PINS))
        evt_cnt = t.read32(syms["g_evt_cnt"])
        init_ok = t.read8(syms["g_init_ok"])
        t.resume()
    first = max(0, cnt - N_WLOG)
    log = [(ms[i % N_WLOG], pins[i % N_WLOG]) for i in range(first, cnt)]
    timeline, prev = [], None
    for t_ms, v in log:
        if v & WMARK:
            timeline.append(f"{t_ms:7d} ms  --- {STAGES.get(v & 0xFF, v & 0xFF)}")
            continue
        changed = "initial" if prev is None else ", ".join(
            f"{p} {(prev >> i) & 1}->{(v >> i) & 1}" for i, p in enumerate(PINS) if ((prev ^ v) >> i) & 1)
        timeline.append(f"{t_ms:7d} ms  {changed}")
        prev = v
    return {"build": build, "init_ok": init_ok, "events": evt_cnt, "log_entries": cnt,
            "lost": first, "edges": dict(zip(PINS, edges)), "final": fmt(prev or 0), "timeline": timeline}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--builds", nargs="+", default=["build_gpio_watch1"], help="probe build dirs to run in turn")
    ap.add_argument("--prod-hex", default="build/svk.hex", help="production image restored at the end")
    ap.add_argument("--run", type=float, default=45.0, help="seconds per cold boot (>= 25 covers the PC6 reset)")
    ap.add_argument("--no-otii", action="store_true", help="bench PSU: power-cycle by hand when asked")
    ap.add_argument("--out", default="msp430_gpio_watch.json")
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
            print(f"\n== {b}: init_ok={r['init_ok']} events={r['events']} entries={r['log_entries']} "
                  f"(lost {r['lost']})\n   edges: {r['edges']}\n   final: {r['final']}")
            for line in r["timeline"][:80]:
                print("   " + line)
        with open(args.out, "w") as f:
            json.dump(results, f, indent=1)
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
