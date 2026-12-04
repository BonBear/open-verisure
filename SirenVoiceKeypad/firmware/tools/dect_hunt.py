#!/usr/bin/env python3
"""Analyse a probes/dect_hunt.c run: Otii current recording + SWD dump of the g_ variables.

Record the Otii Arc main current at 4 kHz from before power-on for the whole run (about 29 min,
the probe ends with g_status = 3), then dump every g_ symbol over SWD into a JSON file
{name: hex bytes}. This tool aligns the firmware case log with the recording (power-on = first
sample above 1 mA; the firmware clock starts within a few ms of it) and reports per case:

  wake   delay from the PC6 release to the module wake (current step >= STEP mA); normal 9.25 s
  pre / awake   mean current 5.0-8.8 s and 9.8-10.3 s after the release
  after  mean current in the watch window after the +10.5 s action (HOLD drop, PULSE, XMAP)

A case is flagged when the module did not wake, woke at an unusual time, or its current fell by
>= STEP mA after the action. The cross-coupling map lists, per driven pin, the other pins that
followed it (reset and awake).

    python tools/dect_hunt.py --samples <otii samples.dat> --dump build_dect_hunt_gdump.json
"""
import argparse
import json
import math
import struct
import sys

PINS = ["PB12", "PB14", "PC7", "PC8", "PD9", "PD12", "PD13",
        "PD14", "PF6", "PF2", "PF3", "PB11", "PD10", "PD11"]
N_FLOAT = 7
TYPES = {1: "HOLD", 2: "PULSE", 3: "STRAP", 4: "XMAP"}
SR = 4000
STEP = 12.0          # mA; the awake module draws about 26 mA
WAKE_S = 9.25
T_PULSE_MS = 300


def u32s(b: bytes) -> list:
    return [int.from_bytes(b[i:i + 4], "little") for i in range(0, len(b), 4)]


def u16s(b: bytes) -> list:
    return [int.from_bytes(b[i:i + 2], "little") for i in range(0, len(b), 2)]


def load(samples_path: str, dump_path: str):
    with open(samples_path, "rb") as f:
        raw = f.read()
    n = len(raw) // 4
    ma = [v * 1000.0 for v in struct.unpack(f"<{n}f", raw[:n * 4])]
    with open(dump_path) as f:
        d = {k: bytes.fromhex(v) for k, v in json.load(f).items()}
    return ma, d


def mean(ma, t0, a_ms, b_ms):
    i, j = t0 + int(a_ms * SR / 1000), t0 + int(b_ms * SR / 1000)
    w = ma[max(i, 0):max(j, 0)]
    return sum(w) / len(w) if w else float("nan")


def wake_delay(ma, t0, rel_ms, base, limit_ms):
    win = int(0.05 * SR)
    i = t0 + int((rel_ms + 1000) * SR / 1000)
    end = t0 + int(limit_ms * SR / 1000)
    while i + win <= min(end, len(ma)):
        if sum(ma[i:i + win]) / win >= base + STEP:
            return (i - t0) / SR * 1000 - rel_ms
        i += win
    return None


def combo_txt(c: int) -> str:
    return " ".join(f"{PINS[i]}={(c >> i) & 1}" for i in range(N_FLOAT))


def mask_txt(m: int) -> str:
    return " ".join(PINS[i] for i in range(len(PINS)) if (m >> i) & 1) or "-"


def report(ma, d) -> list:
    t0 = next(i for i, v in enumerate(ma) if v > 1.0)
    n = u32s(d["g_n_cases"])[0]
    typ, arg = list(d["g_c_type"]), list(d["g_c_arg"])
    rel, act, end = u32s(d["g_c_rel"]), u32s(d["g_c_act"]), u32s(d["g_c_end"])
    out = [(f"status={u32s(d['g_status'])[0]} cases={n} recording={len(ma) / SR:.0f} s "
            f"power-on at {t0 / SR:.3f} s")]
    # The firmware clock (RTCC on the LFRCO) runs ~0.5 % off the Otii clock, so the firmware
    # timestamps drift by seconds over a 30-minute run. Track the drift: every normal wake
    # (9.25 s after the release) re-anchors the offset used for the next case.
    off = 0.0
    rows = []
    for c in range(n):
        r = rel[c] + off
        if (end[c] + off) * SR / 1000 + t0 > len(ma):
            rows.append(None)
            continue
        pre = mean(ma, t0, r + 3000, r + 7500)
        wd = wake_delay(ma, t0, r, pre, r + 13000 - 1000)
        if wd is not None and abs(wd / 1000 - WAKE_S) < 1.5:
            off += wd - WAKE_S * 1000
            r = rel[c] + off
        rows.append((r, pre, wd, off))
    idle = sorted(rw[1] for c, rw in enumerate(rows) if rw and (typ[c] in (3, 4)))
    base = idle[len(idle) // 2] if idle else 0.0
    pf6c = [rw[1] for c, rw in enumerate(rows) if rw and typ[c] == 1 and arg[c] == 8]
    pf6_load = (pf6c[0] - base) if pf6c else 0.0
    out.append(f"idle base {base:.2f} mA, PF6 rail load {pf6_load:.2f} mA, final clock offset "
               f"{rows[-1][3] / 1000 if rows and rows[-1] else 0:.2f} s")
    out.append(f"{'#':>3} {'type':5} {'arg':28} {'wake s':>7} {'pre':>6} {'awake':>6} {'after':>6}  flag")
    flagged = []
    for c in range(n):
        if rows[c] is None:
            out.append(f"{c:3} beyond the recording")
            continue
        r, pre, wd, _ = rows[c]
        a_off = act[c] - rel[c]
        awake = mean(ma, t0, r + 9800, r + 10300)
        after = float("nan")
        if typ[c] != 3:
            a0 = r + a_off + (T_PULSE_MS if typ[c] == 2 else 0) + 1000
            after = mean(ma, t0, a0, r + (end[c] - rel[c]) - 100)
        flags = []
        if wd is None:
            flags.append("NO WAKE")
        elif abs(wd / 1000 - WAKE_S) > 0.3:
            flags.append(f"WAKE AT {wd / 1000:.2f} s")
        pf6 = typ[c] in (1, 2) and bool(arg[c] & 0x80)
        if wd is not None and not math.isnan(after):
            module_after = after - (base + (pf6_load if pf6 else 0.0)) if typ[c] == 1 else after - pre
            if module_after < STEP:
                flags.append("MODULE CURRENT GONE AFTER ACTION")
        if typ[c] == 3:
            a = combo_txt(arg[c])
        elif typ[c] in (1, 2):
            a = PINS[arg[c] & 0x7F] + (" +PF6 on" if pf6 else "")
        else:
            a = ""
        ws = f"{wd / 1000:7.2f}" if wd is not None else "      -"
        out.append(f"{c:3} {TYPES.get(typ[c], typ[c]):5} {a:28} {ws} {pre:6.2f} {awake:6.2f} "
                   f"{after:6.2f}  {' / '.join(flags)}")
        if flags:
            flagged.append((c, TYPES.get(typ[c]), a, flags))
    out.append("\nflagged cases: " + (str(len(flagged)) if flagged else "none"))
    for f in flagged:
        out.append(f"  {f}")

    xh, xl, xs = u16s(d["g_x_hi"]), u16s(d["g_x_lo"]), u16s(d["g_x_self"])
    bpd, bpu = u16s(d["g_x_base_pd"]), u16s(d["g_x_base_pu"])
    np_ = len(PINS)
    for s, name in ((0, "module + MSP430 in reset"), (1, "module awake")):
        out.append(f"\ncross-coupling map ({name}):")
        out.append(f"  no driver: read 1 with pull-down: {mask_txt(bpd[s])}; read 0 with pull-up: {mask_txt(bpu[s])}")
        for i in range(np_):
            hi, lo, self_ = xh[s * np_ + i], xl[s * np_ + i], xs[s * np_ + i]
            hi_new, lo_new = hi & ~bpd[s], lo & ~bpu[s]
            selfs = (("" if self_ & 1 else " [stays LOW when driven HIGH]")
                     + ("" if self_ & 2 else " [stays HIGH when driven LOW]"))
            if hi_new or lo_new or selfs:
                out.append(f"  {PINS[i]:5} HIGH -> {mask_txt(hi_new)} HIGH; LOW -> {mask_txt(lo_new)} LOW{selfs}")
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", required=True, help="Otii samples.dat (float32 A, 4 kHz)")
    ap.add_argument("--dump", required=True, help="JSON {g_name: hex} dumped over SWD")
    args = ap.parse_args()
    ma, d = load(args.samples, args.dump)
    print("\n".join(report(ma, d)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
