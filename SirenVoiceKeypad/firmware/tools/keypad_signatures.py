#!/usr/bin/env python3
"""Per-pad channel signatures from one or more keypad_map.py result files (GW-SVK, offline).

The MSP430 exposes 8 self-capacitance channels, not 19 keys (worksheet section 3). For every touch
event ("0008") the tool takes read "19" (8 signed 16-bit channel values) and, when present, the
18-table delta between the touch and the next release ("0010") averaged over the 24 entries of
each channel. A touch is matched to the pad step whose prompt it precedes (operators touch first,
then press Enter) or falls inside. It prints the mean signature per pad, a leave-one-out
nearest-centroid check (which pads can be told apart), and writes the signatures to JSON.

    python tools/keypad_signatures.py ../../scratch/svk_keymap12_v3.json ../../scratch/svk_keymap12_x3.json
"""
import argparse
import json
import math
import sys

N_CH, N_X = 8, 24
LEAD_MS = 4000   # a touch up to 4 s before Enter belongs to that step


def i16(field: dict, n: int) -> list:
    raw = bytes(int(field.get(str(i), "00"), 16) for i in range(n))
    vals = [raw[i] | raw[i + 1] << 8 for i in range(0, n, 2)]
    return [v - 65536 if v > 32767 else v for v in vals]


def r18_delta(touch: dict, release: dict) -> list:
    a, b = touch.get("r18"), release.get("r18") if release else None
    if not a or not b or 0xFFFF in a or 0xFFFF in b:
        return []
    return [sum(a[x * N_CH + ch] - b[x * N_CH + ch] for x in range(N_X)) / N_X for ch in range(N_CH)]


def touches(result: dict) -> list:
    pads = [s for s in result["steps"] if s["step"] not in ("rest", "none")]
    ev = result["events"]
    out = []
    for i, e in enumerate(ev):
        if e["ev"] != "0008":
            continue
        step = next((s for s in pads if s["t_on"] - LEAD_MS <= e["ms"] <= s["t_off"]), None)
        if step is None:
            continue
        rel = next((x for x in ev[i + 1:] if int(x["ev"], 16) & 0x10), None)
        out.append({"pad": step["step"], "c19": i16(e["snap"].get("19", {}), 16),
                    "d18": r18_delta(e, rel)})
    return out


def norm(v: list) -> list:
    n = math.sqrt(sum(x * x for x in v)) or 1.0
    return [x / n for x in v]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("results", nargs="+", help="keypad_map.py JSON files")
    ap.add_argument("--out", default="keypad_signatures.json")
    args = ap.parse_args()

    samples = []
    for path in args.results:
        with open(path) as f:
            samples += touches(json.load(f))
    if not samples:
        sys.exit("no touch events found")
    by_pad = {}
    for s in samples:
        by_pad.setdefault(s["pad"], []).append(s)
    sig = {}
    print(f"{'pad':13s} n  mean read-19 per channel (ch0..ch7)            mean 18 delta per channel")
    for pad, ss in by_pad.items():
        c19 = [sum(s["c19"][c] for s in ss) / len(ss) for c in range(N_CH)]
        d = [s["d18"] for s in ss if s["d18"]]
        d18 = [sum(v[c] for v in d) / len(d) for c in range(N_CH)] if d else []
        sig[pad] = {"n": len(ss), "c19": c19, "d18": d18}
        print(f"{pad:13s} {len(ss)}  " + " ".join(f"{v:5.0f}" for v in c19) + "   " +
              " ".join(f"{v:5.1f}" for v in d18))

    # Leave-one-out nearest centroid on the normalised read-19 vector.
    ok = total = 0
    confusions = {}
    for i, s in enumerate(samples):
        cents = {}
        for pad, ss in by_pad.items():
            rest = [x for j, x in enumerate(samples) if x["pad"] == pad and j != i]
            if rest:
                cents[pad] = norm([sum(x["c19"][c] for x in rest) / len(rest) for c in range(N_CH)])
        if s["pad"] not in cents:
            continue
        v = norm(s["c19"])
        best = max(cents, key=lambda p: sum(a * b for a, b in zip(v, cents[p])))
        total += 1
        ok += best == s["pad"]
        if best != s["pad"]:
            confusions.setdefault(s["pad"], []).append(best)
    print(f"\nleave-one-out nearest centroid (read 19): {ok}/{total} correct")
    for pad, wrong in confusions.items():
        print(f"  {pad:13s} -> {', '.join(wrong)}")
    with open(args.out, "w") as f:
        json.dump({"signatures": sig, "samples": samples}, f, indent=1)
    print(f"[+] Saved {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
