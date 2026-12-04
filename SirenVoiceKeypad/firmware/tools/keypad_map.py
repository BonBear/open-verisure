#!/usr/bin/env python3
"""Interactive GW-SVK keypad and tamper mapper (operator at the bench, about 2 minutes).

Flashes the keypad-map build of probes/msp430_probe.c, cold-boots the board, measures a 5 s
baseline, then asks you to touch each of the 19 front pads and to press the tamper switch.
For every step it records, over SWD:
  - MSP430 events from "02 02 FF FF" (clear-on-read register),
  - bytes that change in the "11 01" reply,
  - the (x, y) entries of the stock "18 02 x y" raw-count sweep that move most vs baseline,
  - EFR32 input pins that toggle (tamper candidates; only pins the probe leaves unused).
Results go to JSON; production firmware is restored and the supply switched OFF at the end.

Build first (from SirenVoiceKeypad/firmware):
    make -B PROBE=msp430_probe EXTRA_CFLAGS=-DMSP430_START_TEST=8 && make
(start test 8 is the only init found so far that starts sensing, 2026-12-04).
Usage: python tools/keypad_map.py [--hold 3] [--out keypad_map.json] [--no-otii]
"""
import argparse
import json
import os
import sys
import time

import svk_bench as sb
from pyocd.core.exceptions import TransferError

HERE = os.path.dirname(os.path.abspath(__file__))
FW = os.path.dirname(HERE)

# The 19 capacitive pads on the front PCB (svk_board_front.jpg), top to bottom.
PADS = ["shield 1", "shield 2", "shield 3", "shield 4", "lock (left)", "lock (right)",
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "<", "0", "triangle", "mic"]

GPIO_BASE = 0x4000A000
PORT_STRIDE = 0x30
# Pins not used by the probe, watched as plain inputs for the tamper switch: (port, pin, name)
WATCH_PINS = [(1, 11, "PB11"), (1, 12, "PB12"), (1, 14, "PB14"), (2, 7, "PC7"), (2, 8, "PC8"),
              (3, 14, "PD14"), (5, 2, "PF2"), (5, 3, "PF3")]


def set_inputs(t) -> None:
    """MODE = 1 (input, no pull) for every watched pin."""
    for port, pin, _ in WATCH_PINS:
        addr = GPIO_BASE + port * PORT_STRIDE + (0x04 if pin < 8 else 0x08)
        shift = (pin % 8) * 4
        t.write32(addr, (t.read32(addr) & ~(0xF << shift)) | (0x1 << shift))


def read_pins(t) -> dict:
    din = {}
    for port, _, _ in WATCH_PINS:
        din.setdefault(port, t.read32(GPIO_BASE + port * PORT_STRIDE + 0x1C))
    return {name: (din[port] >> pin) & 1 for port, pin, name in WATCH_PINS}


def read_counts(t, syms) -> list:
    data = bytes(t.read_memory_block8(syms["g_r18"], 24 * 8 * 6))
    return [int.from_bytes(data[i * 6 + 2:i * 6 + 4], "little") for i in range(24 * 8)]


class Sampler:
    def __init__(self, t, syms):
        self.t, self.syms = t, syms
        self.evt_seen = t.read32(syms["g_evt_cnt"])

    def window(self, seconds: float, baseline=None) -> dict:
        t, syms = self.t, self.syms
        r11_first = bytes(t.read_memory_block8(syms["g_r11"], 30))
        pins_first = read_pins(t)
        r11_changed, pins_changed, peak, woke = set(), set(), {}, set()
        t0 = time.time()
        while time.time() - t0 < seconds:
            r11 = bytes(t.read_memory_block8(syms["g_r11"], 30))
            r11_changed |= {i for i in range(30) if r11[i] != r11_first[i]}
            pins = read_pins(t)
            pins_changed |= {k for k in pins if pins[k] != pins_first[k]}
            if baseline:
                for i, c in enumerate(read_counts(t, syms)):
                    if c and not baseline[i]:
                        woke.add(i)   # sensing was asleep at rest and woke on the touch
                    elif c:
                        d = c - baseline[i]
                        if abs(d) > abs(peak.get(i, 0)):
                            peak[i] = d
            time.sleep(0.25)
        n = t.read32(syms["g_evt_cnt"])
        ev = sb.read_u16_array(t, syms["g_evt_log"], 32)
        events = [f"0x{ev[i % 32]:04X}" for i in range(self.evt_seen, n)][-32:]
        self.evt_seen = n
        top = sorted(peak.items(), key=lambda kv: -abs(kv[1]))[:3]
        return {"events": events, "r11_bytes": sorted(r11_changed), "pins": sorted(pins_changed),
                "top_counts": [{"x": i // 8, "y": i % 8, "delta": d} for i, d in top],
                "woke": [{"x": i // 8, "y": i % 8} for i in sorted(woke)]}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", default=os.path.join(FW, "build_msp430_probe"))
    ap.add_argument("--prod-hex", default=os.path.join(FW, "build", "svk.hex"))
    ap.add_argument("--hold", type=float, default=3.0, help="seconds to hold each pad")
    ap.add_argument("--out", default="keypad_map.json")
    ap.add_argument("--no-otii", action="store_true", help="power the board by hand")
    args = ap.parse_args()

    syms = sb.load_syms(os.path.join(args.build, "svk.elf"))
    for f in (os.path.join(args.build, "svk.hex"), args.prod_hex):
        if not os.path.exists(f):
            sys.exit(f"missing {f}: build it first (see --help)")
    probe_flashed = False
    pwr = sb.ManualPower() if args.no_otii else sb.OtiiArc()
    results = {"pads": {}, "tamper": {}}
    try:
        pwr.power(True)
        time.sleep(0.6)
        probe_flashed = True   # set first: a failed flash may have erased sectors
        sb.flash(os.path.join(args.build, "svk.hex"))
        pwr.cycle()
        with sb.swd_session() as s:
            t = s.target
            t.resume()
            t0 = time.time()
            while time.time() - t0 < 30 and t.read32(syms["g_done"]) != 1:
                time.sleep(0.5)
            results["init_ok"] = t.read8(syms["g_init_ok"])
            set_inputs(t)
            print(f"MSP430 init_ok={results['init_ok']}. Hands off the keypad: 5 s baseline...")
            time.sleep(5.0)
            baseline = read_counts(t, syms)
            results["baseline_nonzero"] = sum(1 for c in baseline if c)
            print(f"  {results['baseline_nonzero']}/192 raw counts non-zero at rest")
            smp = Sampler(t, syms)
            smp.window(0.5)
            for pad in PADS:
                for _attempt in range(3):
                    input(f"\nTouch and HOLD pad '{pad}', then press Enter (sampling {args.hold:.0f} s)... ")
                    try:
                        r = smp.window(args.hold, baseline)
                        break
                    except TransferError as exc:   # a hand near the SWD wires can drop a transfer
                        print(f"  SWD transfer failed ({exc}); release the pad, retrying...")
                        time.sleep(1.0)
                else:
                    raise RuntimeError(f"SWD lost on pad '{pad}' three times (board reset or loose wire?)")
                results["pads"][pad] = r
                print(f"  {pad}: events={r['events']} r11={r['r11_bytes']} counts={r['top_counts']} woke={len(r['woke'])}")
                with open(args.out, "w") as f:   # keep partial results if a later pad fails
                    json.dump(results, f, indent=1)
                try:
                    smp.window(1.0)   # release
                except TransferError:
                    time.sleep(1.0)
            for step in ("PRESS and hold the tamper switch", "RELEASE the tamper switch"):
                input(f"\n{step}, then press Enter... ")
                r = smp.window(args.hold)
                results["tamper"][step.split()[0].lower()] = r
                print(f"  pins={r['pins']} events={r['events']}")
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
