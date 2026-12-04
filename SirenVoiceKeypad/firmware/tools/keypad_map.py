#!/usr/bin/env python3
"""Interactive GW-SVK keypad and tamper mapper, v2 (operator at the bench, about 3 minutes).

Flashes the event-log build of probes/msp430_probe.c, cold-boots the board and lets it sense with
the start-test-8 init. The firmware logs every "02" event with its time (ms) and a snapshot of the
reads that are zero at rest (11 13 14 19 1C 1D). You touch each of the 19 front pads and press the
tamper switch when asked; the tool reads the firmware clock (g_now_ms) when you press Enter and when
the hold ends, and attributes each event to a step by time afterwards. So an early, late or extra
Enter does not shift events to the wrong pad. Typed-ahead keys are flushed before every prompt.
The raw-count sweep is not used for mapping (it drifts, 2026-12-04 run).

Build first (from SirenVoiceKeypad/firmware):
    make -B PROBE=msp430_probe BUILD=build_keymap2 EXTRA_CFLAGS="-DMSP430_START_TEST=8 -DMSP430_EVENT_LOG"
    make
Usage: python tools/keypad_map.py [--hold 3] [--out keypad_map.json] [--no-otii]
Results go to JSON; production firmware is restored and the supply switched OFF at the end.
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
N_ELOG, SNAP_LEN, N_R18 = 48, 162, 192   # must match probes/msp430_probe.c (MSP430_EVENT_LOG)
SNAP_FIELDS = [("11", 30), ("13", 30), ("14", 20), ("19", 16), ("1C", 24), ("1D", 16), ("15", 26)]
PRE_S, POST_S = 0.7, 1.2   # attribution margin around a step's hold window


def flush_keys() -> None:
    """Drop keys typed ahead (an extra Enter must not answer the next prompt)."""
    try:
        import msvcrt
        while msvcrt.kbhit():
            msvcrt.getwch()
    except ImportError:   # not Windows
        import termios
        termios.tcflush(sys.stdin, termios.TCIFLUSH)


def snap_fields(snap: bytes) -> dict:
    out, off = {}, 0
    for op, n in SNAP_FIELDS:
        part = snap[off:off + n]
        nz = {i: f"{b:02X}" for i, b in enumerate(part) if b}
        if nz:
            out[op] = nz
        off += n
    return out


class Board:
    def __init__(self, t, syms):
        self.t, self.syms = t, syms
        self.seen = 0

    def _retry(self, fn):
        for attempt in range(3):
            try:
                return fn()
            except TransferError:   # a hand near the SWD wires can drop a transfer
                if attempt == 2:
                    raise
                time.sleep(0.5)

    def now_ms(self) -> int:
        return self._retry(lambda: self.t.read32(self.syms["g_now_ms"]))

    def new_events(self) -> list:
        def read():
            t, s = self.t, self.syms
            cnt = t.read32(s["g_elog_cnt"])
            out = []
            for i in range(max(self.seen, cnt - N_ELOG), cnt):
                slot = i % N_ELOG
                out.append({
                    "ms": t.read32(s["g_elog_ms"] + 4 * slot),
                    "ev": f"{t.read16(s['g_elog_ev'] + 2 * slot):04X}",
                    "snap": snap_fields(bytes(t.read_memory_block8(s["g_elog_snap"] + SNAP_LEN * slot,
                                                                   SNAP_LEN))),
                    "r18": sb.read_u16_array(t, s["g_elog_r18"] + 2 * N_R18 * slot, N_R18),
                })
            lost = max(0, cnt - N_ELOG - self.seen)
            self.seen = cnt
            return out, lost
        events, lost = self._retry(read)
        if lost:
            print(f"  ({lost} events lost: ring overflow)")
        return events


def run_step(board, label: str, prompt: str, hold: float, auto: bool = False) -> dict:
    if auto:
        print(f"\n{prompt} (--auto: no prompt)")
    else:
        flush_keys()
        input(f"\n{prompt}, then press Enter... ")
    t_on = board.now_ms()
    print(f"  measuring {hold:.0f} s, keep holding...", flush=True)
    time.sleep(hold)
    t_off = board.now_ms()
    print("  release now.", flush=True)
    time.sleep(POST_S + 0.3)
    return {"step": label, "t_on": t_on, "t_off": t_off}


def attribute(steps: list, events: list) -> None:
    for st in steps:
        st["events"] = []
    for ev in events:
        owner = next((st for st in steps
                      if st["t_on"] - PRE_S * 1000 <= ev["ms"] <= st["t_off"] + POST_S * 1000), None)
        ev["step"] = owner["step"] if owner else None
        if owner:
            owner["events"].append(ev)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--build", default=os.path.join(FW, "build_keymap2"),
                    help="probe build (build_keymap11 = start test 11, stock-like wake handling)")
    ap.add_argument("--prod-hex", default=os.path.join(FW, "build", "svk.hex"))
    ap.add_argument("--hold", type=float, default=3.0, help="seconds to hold each pad")
    ap.add_argument("--rest", type=float, default=10.0, help="hands-off seconds before the first pad")
    ap.add_argument("--out", default="keypad_map.json")
    ap.add_argument("--no-otii", action="store_true", help="power the board by hand")
    ap.add_argument("--auto", action="store_true", help="no prompts (unattended check of the tool chain)")
    ap.add_argument("--pads", nargs="+", default=PADS,
                    help="steps to run in order; 'none' = hands-off step (default: all 19 pads)")
    ap.add_argument("--no-tamper", action="store_true", help="skip the tamper press/release steps")
    args = ap.parse_args()

    syms = sb.load_syms(os.path.join(args.build, "svk.elf"))
    if "g_elog_cnt" not in syms:
        sys.exit(f"{args.build} has no event log: build it with -DMSP430_EVENT_LOG (see --help)")
    for f in (os.path.join(args.build, "svk.hex"), args.prod_hex):
        if not os.path.exists(f):
            sys.exit(f"missing {f}: build it first (see --help)")
    probe_flashed = False
    pwr = sb.ManualPower() if args.no_otii else sb.OtiiArc()
    results = {"steps": [], "events": []}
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
            board = Board(t, syms)
            print(f"MSP430 init_ok={results['init_ok']}. Hands off the keypad for {args.rest:.0f} s...")
            rest_on = board.now_ms()
            time.sleep(args.rest)
            results["steps"].append({"step": "rest", "t_on": rest_on, "t_off": board.now_ms()})
            results["events"] += board.new_events()
            print(f"  {len(results['events'])} events at rest")
            todo = [(p, "Hands OFF the keypad" if p == "none" else f"Touch and HOLD pad '{p}'")
                    for p in args.pads]
            if not args.no_tamper:
                todo += [("tamper press", "PRESS and hold the tamper switch"),
                         ("tamper release", "RELEASE the tamper switch (hold it released)")]
            for label, prompt in todo:
                st = run_step(board, label, prompt, args.hold, args.auto)
                new = board.new_events()
                results["steps"].append(st)
                results["events"] += new
                print(f"  {label}: {' '.join(e['ev'] for e in new) or 'no event'}")
                with open(args.out, "w") as f:   # keep partial results if a later step fails
                    json.dump(results, f, indent=1)
        attribute(results["steps"], results["events"])
        with open(args.out, "w") as f:
            json.dump(results, f, indent=1)
        print("\nAttributed by time:")
        for st in results["steps"]:
            evs = ", ".join(f"{e['ev']}{sorted(e['snap'])}" for e in st["events"]) or "-"
            print(f"  {st['step']:15s} {evs}")
        loose = [e for e in results["events"] if e["step"] is None]
        if loose:
            print(f"  unattributed: {', '.join(e['ev'] + '@' + str(e['ms']) for e in loose)}")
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
