#!/usr/bin/env python3
"""Unattended GW-SVK test: which command restarts the MSP430 active mode (the periodic "0020"
stream) after "05 02 00 00" stopped it (probe start test 14, worksheet section 3)?

    make PROBE=msp430_probe BUILD=build_rearm14 EXTRA_CFLAGS=-DMSP430_START_TEST=14
    make
    python tools/msp430_rearm_test.py

The probe runs every candidate in turn (05 off, 3 s count, candidate, 5 s count) and the tool reads
the result table over SWD. Production firmware is restored and the Otii switched OFF at the end.
"""
import argparse
import json
import os
import sys
import time

import svk_bench as sb

CANDS = ["none (control)", "05 02 01 00", "04 boot config + 05 on", "07 02 00 00 + 05 on",
         "1B 01 + 1A 01", "1B + 1A + 05 on", "17 02 00 00", "full stock init",
         "08 01", "0D 01", "10 01", "1E 01", "1F 01"]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", default="build_rearm14")
    ap.add_argument("--prod-hex", default="build/svk.hex")
    ap.add_argument("--timeout", type=float, default=240.0)
    ap.add_argument("--out", default="msp430_rearm_test.json")
    args = ap.parse_args()
    syms = sb.load_syms(os.path.join(args.build, "svk.elf"))
    n = len(CANDS)
    pwr = sb.OtiiArc()
    flashed = False
    try:
        pwr.power(True)
        time.sleep(0.6)
        flashed = True
        sb.flash(os.path.join(args.build, "svk.hex"))
        pwr.cycle()
        with sb.swd_session() as s:
            t = s.target
            t.resume()
            t0 = time.time()
            while time.time() - t0 < args.timeout and t.read32(syms["g_c_done"]) != 1:
                time.sleep(2.0)
            t.halt()
            res = {
                "done": t.read32(syms["g_c_done"]),
                "boot20": t.read32(syms["g_boot20"]),
                "off20": [t.read32(syms["g_c_off20"] + 4 * i) for i in range(n)],
                "on20": [t.read32(syms["g_c_on20"] + 4 * i) for i in range(n)],
                "evor": sb.read_u16_array(t, syms["g_c_evor"], n),
                "alive": list(t.read_memory_block8(syms["g_c_alive"], n)),
            }
            t.resume()
        print(f"done={res['done']} boot 0020 count (15 s) = {res['boot20']}")
        for i, name in enumerate(CANDS):
            print(f"  {i:2d} {name:24s} off={res['off20'][i]:2d} on={res['on20'][i]:2d} "
                  f"events=0x{res['evor'][i]:04X} alive={res['alive'][i]}")
        with open(args.out, "w") as f:
            json.dump(res, f, indent=1)
        print(f"[+] Saved {args.out}")
    finally:
        try:
            if flashed:
                sb.restore_production(args.prod_hex)
        finally:
            pwr.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
