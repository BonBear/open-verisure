#!/usr/bin/env python3
"""Unattended MSP430FR2675 opcode scan on a GW-SVK (no key presses needed).

Flashes the scan build of probes/msp430_probe.c, cold-boots the board, reads the opcode table
and the stock 0x18 raw-count sweep over SWD, samples the counts for --seconds, saves JSON, then
reflashes the production image and switches the supply OFF.

Build first (from SirenVoiceKeypad/firmware):
  make PROBE=msp430_probe BUILD=build_msp430_scan EXTRA_CFLAGS=-DMSP430_SCAN_OPCODES
  make                                   # production build/svk.hex to restore afterwards

Usage: python tools/msp430_scan.py [--seconds 30] [--out scan.json] [--no-otii]
"""
import argparse
import json
import os
import sys
import time

import svk_bench as sb

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)


def read_results(t, syms: dict) -> dict:
    res = {k: t.read32(syms[k]) for k in ("g_stage", "g_done", "g_abort_op")}
    res["g_init_ok"] = t.read8(syms["g_init_ok"])
    ops = []
    if "g_op_status" in syms:
        st = t.read_memory_block8(syms["g_op_status"], 32)
        hl = t.read_memory_block8(syms["g_op_health"], 32)
        for op in range(32):
            raw = bytes(t.read_memory_block8(syms["g_op_resp"] + op * 64, 64))
            n = sb.frame_len(raw) if st[op] == 3 else 0
            ops.append({"op": op, "status": st[op], "alive_after": hl[op],
                        "reply": raw[:n].hex(" ") if n else "", "raw": raw.hex(" ")})
    res["ops"] = ops
    return res


def read_counts(t, syms: dict) -> dict:
    ok = t.read_memory_block8(syms["g_r18_ok"], 24 * 8)
    data = bytes(t.read_memory_block8(syms["g_r18"], 24 * 8 * 6))
    mn = sb.read_u16_array(t, syms["g_r18_min"], 24 * 8)
    mx = sb.read_u16_array(t, syms["g_r18_max"], 24 * 8)
    grid = [{"x": i // 8, "y": i % 8, "ok": ok[i], "payload": data[i * 6:i * 6 + 6].hex(" "),
             "min": mn[i], "max": mx[i]} for i in range(24 * 8)]
    n_evt = t.read32(syms["g_evt_cnt"])
    ev = sb.read_u16_array(t, syms["g_evt_log"], 32)
    ms = t.read_memory_block32(syms["g_evt_ms"], 32)
    return {"loops": t.read32(syms["g_loops"]), "fails": t.read32(syms["g_r18_fail"]),
            "events": [{"evt": f"0x{ev[i]:04X}", "ms": ms[i]} for i in range(min(n_evt, 32))],
            "r11": bytes(t.read_memory_block8(syms["g_r11"], 30)).hex(" "),
            "r11_changes": t.read32(syms["g_r11_changes"]), "grid": grid}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", default=os.path.join(FW, "build_msp430_scan"))
    ap.add_argument("--prod-hex", default=os.path.join(FW, "build", "svk.hex"))
    ap.add_argument("--seconds", type=float, default=30.0, help="raw-count sampling time")
    ap.add_argument("--out", default="msp430_scan.json")
    ap.add_argument("--no-otii", action="store_true", help="power the board by hand")
    args = ap.parse_args()

    elf = os.path.join(args.build, "svk.elf")
    syms = sb.load_syms(elf)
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
        pwr.cycle()   # cold boot so the MSP430 runs its CapTIvate start-up from reset
        with sb.swd_session() as s:
            t = s.target
            t.resume()   # pyOCD halts the core on connect
            t0 = time.time()
            while time.time() - t0 < 40 and t.read32(syms["g_done"]) != 1:
                time.sleep(0.5)
            t.halt()
            result = read_results(t, syms)
            t.resume()
            time.sleep(args.seconds)
            t.halt()
            result["counts"] = read_counts(t, syms)
            t.resume()
        with open(args.out, "w") as f:
            json.dump(result, f, indent=1)
        print(f"init_ok={result['g_init_ok']} abort_op=0x{result['g_abort_op']:X}")
        for o in result["ops"]:
            print(f"  op 0x{o['op']:02X} status={o['status']} alive={o['alive_after']} {o['reply']}")
        c = result["counts"]
        print(f"raw sweeps={c['loops']} fails={c['fails']} events={c['events']} r11_changes={c['r11_changes']}")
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
