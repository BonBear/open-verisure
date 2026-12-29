#!/usr/bin/env python3
"""
test_camera_e2e.py - End-to-end check of the MD CAM through the gateway (RF downlink, pictures,
alarm), driven over MQTT and observed on the gateway's USB serial log.

Needs: the camera powered and flashed, the gateway on USB (found by its USB ID, or --port) and on MQTT.
The camera ID is --device, or by default the DEVICE_ID in MD_CAM/firmware/config.h.
The broker address, credentials and base topic are read from 868Receiver/src/secrets.h and are
never printed. Lines on the gateway log that could show a key (32 hex digits) are masked.

    python MD_CAM/test_camera_e2e.py                 # poll, pictures, delta (alarm in external mode)
    python MD_CAM/test_camera_e2e.py --arm           # also the alarm step in gateway mode
    python MD_CAM/test_camera_e2e.py --gateway-restart   # also: base picture after a restart

Checks:
  1. the camera polls (the gateway answers with a downlink)
  2. picture/set D1 -> a full 320x240 JPEG with no missing chunks (or
     completed by the gateway's resend: "complete after resend")
  3. picture/set D3 right after -> a delta (queued during D1's delivery; the poll after the
     picture carries D1's ACK, so the gateway holds D3 back, but the camera polls again ~2 s
     after a poll whose ACK was answered without a command, so D3 reaches it while the
     Blackfin still holds the reference, within BF_KEEP_ON_S)
  4. a poll follows right after a picture (the camera polls after every picture)
  5. alarm on reaches the camera (armed 1), alarm off too (armed 0). In external alarm mode this
     uses alarm/set over MQTT. In gateway mode it needs --arm and arms the gateway's own alarm
     ("alarm home" on the serial CLI): an open camera cover then triggers a real alarm, with
     paired sirens. Skipped when the alarm is already armed; always disarmed again afterwards.
  6. the full picture came in 56-byte packets (type 0x82: 40 bytes each, so ~len/40 chunks)
  7. picture/set D4 -> a grayscale flash picture on MQTT, and a D3 after it is still a delta
     against the colour picture (the gateway keeps it as the base)
  8. picture/set D5 / D6 -> a picture (colour delta / 640x480 with light, grayscale flash
     picture in the dark; both are accepted, the log says which)
  9. (--gateway-restart) queues HOLD (cmd 0xE8) after a D3 so the Blackfin keeps its SDRAM
     reference alive (BF_HOLD_S, 10 min) across "reboot"; a D3 after the restart then lacks a
     gateway base, making the gateway ask for 0xD1 and receive a full picture
Exit code 0 when every check passed.
"""
import argparse
import os
import re
import sys
import threading
import time

import serial
import paho.mqtt.client as mqtt
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from port_selector import GATEWAY_USB, find_usb_port, get_available_ports
import cc1110_tools
import derive_key

HERE = os.path.dirname(os.path.abspath(__file__))
SECRETS = os.path.join(HERE, "..", "868Receiver", "src", "secrets.h")
CONFIG_H = os.path.join(HERE, "firmware", "config.h")
S3_USB = (0x303A, 0x1001)   # ESP32-S3 USB-Serial/JTAG
HEX32 = re.compile(r"\b[0-9A-Fa-f]{32}\b")
DELIVER_WAIT_S = 150    # a disarmed camera polls every 120 s (BF_POLL_DISARMED_S), plus margin
RESEND_WAIT_S = 75      # the gateway's resend rounds end after RS_TOTAL_MS (60 s), plus the last round


def jpeg_components(j: bytes) -> int:
    """Number of colour components in the SOF0 frame header (1 = grayscale), 0 if not found."""
    i = 2
    while i + 9 < len(j):
        if j[i] != 0xFF:
            return 0
        marker, seglen = j[i + 1], (j[i + 2] << 8) | j[i + 3]
        if marker == 0xC0:
            return j[i + 9]
        i += 2 + seglen
    return 0


def secret(name: str, default: str = "") -> str:
    try:
        text = open(SECRETS, encoding="utf-8").read()
    except OSError:
        return default
    m = re.search(r'(?m)^[ \t]*#define\s+%s\s+"([^"]*)"' % name, text)
    return m.group(1) if m else default


class GatewayLog:
    """Reads the gateway's serial port in the background; wait() finds new lines by regex."""

    def __init__(self, port: str):
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = 115200
        self.ser.timeout = 0.3
        # On the ESP32-S3 the DTR/RTS lines can reset the chip when the port opens. The ESP32-S2
        # needs DTR: its USB CDC sends nothing without it.
        if any(p.device == port and (p.vid, p.pid) == S3_USB for p in get_available_ports()):
            self.ser.dtr = False
            self.ser.rts = False
        self.ser.open()
        self.lines = []
        self.lock = threading.Lock()
        self.stop = False
        threading.Thread(target=self._run, daemon=True).start()

    def _run(self):
        while not self.stop:
            try:
                raw = self.ser.readline()
            except serial.SerialException:
                time.sleep(1)       # the port goes away while the gateway reboots
                try:
                    self.ser.close()
                    self.ser.open()
                except serial.SerialException:
                    pass
                continue
            if raw:
                line = HEX32.sub("<hidden>", raw.decode("utf-8", "replace").rstrip())
                with self.lock:
                    self.lines.append((time.time(), line))

    def mark(self) -> int:
        with self.lock:
            return len(self.lines)

    def wait(self, pattern: str, timeout: float, since: int):
        """First line at index >= since that matches; returns (time, line, index) or None."""
        rx = re.compile(pattern)
        t0 = time.time()
        while time.time() - t0 < timeout:
            with self.lock:
                for i in range(since, len(self.lines)):
                    if rx.search(self.lines[i][1]):
                        return self.lines[i][0], self.lines[i][1], i
            time.sleep(0.2)
        return None

    def send(self, cmd: str):
        self.ser.write((cmd + "\n").encode())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("--port", default=None,
                    help="gateway USB serial port (default: found by USB ID, e.g. COM9 or /dev/ttyACM0)")
    ap.add_argument("--device", default=None,
                    help="camera device ID (default: DEVICE_ID in MD_CAM/firmware/config.h)")
    ap.add_argument("--gateway-restart", action="store_true", help="also test the base picture after a restart")
    ap.add_argument("--arm", action="store_true",
                    help="gateway alarm mode: arm the gateway's alarm (home) for the alarm step; "
                         "an open camera cover sets off paired sirens")
    args = ap.parse_args()
    args.port = args.port or os.environ.get("RECEIVER_PORT") or find_usb_port(GATEWAY_USB)
    if not args.port:
        print("[-] Gateway not found on USB; pass --port")
        return 2
    try:
        args.device = derive_key.clean_device_id(args.device) if args.device \
            else cc1110_tools.config_device_id(CONFIG_H)
    except ValueError as e:
        print(f"[-] {e}")
        return 2
    if not args.device:
        print("[-] No camera ID: pass --device (no MD_CAM/firmware/config.h)")
        return 2

    base = secret("DEFAULT_MQTT_TOPIC", "verisure")
    dev = args.device
    results = []

    def check(name: str, ok: bool, detail: str):
        results.append(ok)
        print(f"[{'PASS' if ok else 'FAIL'}] {name}: {detail}", flush=True)
        return ok

    log = GatewayLog(args.port)
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="md-cam-e2e")
    if secret("DEFAULT_MQTT_USER"):
        client.username_pw_set(secret("DEFAULT_MQTT_USER"), secret("DEFAULT_MQTT_PASS"))
    images = []                      # (time, payload) of pictures published by the gateway

    def on_message(cl, userdata, msg):
        if not msg.retain:
            images.append((time.time(), msg.payload))

    client.on_message = on_message
    client.connect(secret("DEFAULT_MQTT_HOST", "192.168.0.22"), 1883, 10)
    client.subscribe(f"{base}/{dev}/image")
    client.loop_start()

    def publish(topic: str, payload: str):
        client.publish(f"{base}/{topic}", payload).wait_for_publish(5)

    picture_rx = r"\[ImageReceiver\] (JPEG|Delta) from " + dev
    poll_rx = r"\[Downlink\] -> " + dev

    # 1. polls
    m = log.mark()
    # disarmed and idle the camera polls only every BF_POLL_DISARMED_S (~120 s)
    r = log.wait(poll_rx, 130, m)
    check("poll", r is not None, r[1].split("] ", 1)[1] if r else "no downlink in 130 s")

    # 2-8. picture chain. The Blackfin stays on only BF_KEEP_ON_S (15 s) after a picture. Each
    # command is published as soon as the previous one has been delivered, so it can reach the
    # camera while the reference for deltas is still in the Blackfin's SDRAM. A command goes out
    # first on a poll without the ACK bit, and the poll after a picture carries the previous
    # command's ACK, so that poll gets no command; the camera then polls again ~2 s later
    # (an ACK answered without a command), and the queued command reaches it within BF_KEEP_ON_S.
    chain = ["D1", "D3", "D4", "D3", "D5", "D6"]
    m = log.mark()
    publish(f"{dev}/picture/set", chain[0])
    pics = []
    resend_note = ""                 # how the D1 picture was completed, if by resend
    for i, cmd in enumerate(chain):
        d = log.wait(poll_rx + r".*cmd 0x" + cmd, DELIVER_WAIT_S, m)
        if not d:
            pics.append((cmd, None, 0))
            check(f"{cmd} delivered", False, f"command not delivered in {DELIVER_WAIT_S} s")
            break
        n_img = len(images)
        if i + 1 < len(chain):
            publish(f"{dev}/picture/set", chain[i + 1])
        r = log.wait(picture_rx, 120, d[2] + 1)
        m = r[2] + 1 if r else log.mark()
        if i == 0 and r and not (" 0/" in r[1] and "width 320" in r[1] and "(end lost)" not in r[1]):
            # chunks were lost in the first pass: the gateway may complete the picture by resend.
            # The line must come before the next command's delivery, else it belongs to a later
            # picture. The checks then run on the re-published picture that follows it.
            rs = log.wait(r"\[ImageReceiver\] Picture from " + dev + r" complete after resend: .*?, (\d+) round",
                          RESEND_WAIT_S, r[2] + 1)
            nd = log.wait(poll_rx + r".*cmd 0x" + chain[1], 0.5, r[2] + 1)
            if rs and not (nd and nd[2] < rs[2]):
                rj = log.wait(r"\[ImageReceiver\] JPEG from " + dev + r".* 0/\d+ chunks missing", 5, rs[2] + 1)
                if rj:
                    mr = re.search(r"(\d+)/(\d+) chunks", r[1])
                    rounds = re.search(r"(\d+) round", rs[1]).group(1)
                    first_pass = f"{mr.group(1)}/{mr.group(2)} missing" if mr else "incomplete"
                    resend_note = f", first pass {first_pass}, complete after resend: {rounds} round(s)"
                    r = rj
        time.sleep(1.0)
        new = [p for t, p in images[n_img:]]
        # the MQTT image of the logged picture (same length), else the first one published after
        # this command (the next one may already follow, and a resent picture comes twice)
        mb = re.search(r"(\d+) bytes", r[1]) if r else None
        mine = [p for p in new if mb and len(p) == int(mb.group(1))]
        pick = mine[-1] if mine else (new[0] if new else None)
        pics.append((cmd, r, jpeg_components(pick) if pick else 0))

    def detail(r):
        return r[1].split("] ", 1)[1] if r else "no picture in 120 s"

    def is_delta(r):
        return bool(r and "Delta" in r[1] and "ignored" not in r[1] and "could not" not in r[1])

    def full_colour(r):
        return bool(r and "JPEG" in r[1] and "width 320" in r[1] and "id -1" not in r[1])

    # Each D3 may come as a full colour picture: the camera sends one when more than half
    # the picture changed (the exposure still moves right after a cold start or after the
    # flash frame). At least one of them must be a real delta.
    d3 = [r for cmd, r, c in pics[1:4:2]]

    for k, (cmd, r, comps) in enumerate(pics):
        if k == 0:
            ok = bool(r and "JPEG" in r[1] and "width 320" in r[1] and " 0/" in r[1]
                      and "(end lost)" not in r[1])
            check("D1 full picture", ok, detail(r) + resend_note)
            mm = re.search(r"(\d+) bytes.* (\d+)/(\d+) chunks", r[1]) if r else None
            if mm:
                nbytes, chunks = int(mm.group(1)), int(mm.group(3))
                check("56-byte picture packets", chunks == (nbytes + 39) // 40,
                      f"{chunks} chunks for {nbytes} bytes (8-byte packets would be {(nbytes + 7) // 8})")
            if r:
                # the camera polls right after every picture
                p = log.wait(poll_rx, 15, r[2] + 1)
                check("poll after picture", p is not None and p[0] - r[0] < 10,
                      f"{p[0] - r[0]:.1f} s after the picture" if p else "no poll within 15 s")
        elif k == 1:
            check("D3 delta (or full colour)", is_delta(r) or full_colour(r), detail(r))
        elif k == 2:
            check("D4 flash picture", bool(r and "JPEG" in r[1] and comps == 1),
                  detail(r) + (f", {comps} component(s) on MQTT" if r else ""))
        elif k == 3:
            check("D3 after D4 (delta or full colour)", is_delta(r) or full_colour(r), detail(r))
            check("a delta among the D3s", any(is_delta(x) for x in d3),
                  ", ".join("delta" if is_delta(x) else "full" for x in d3))
        else:
            kind = "colour delta" if is_delta(r) else (
                "grayscale flash picture (dark)" if comps == 1 else "colour picture")
            check(f"{cmd} alarm picture", bool(r and "ignored" not in r[1] and "could not" not in r[1]),
                  (kind + ": " + detail(r)) if r else detail(r))

    # 5. alarm on / off through the downlink
    m = log.mark()
    log.send("alarm")
    st = log.wait(r"\[CLI\] Alarm: \w+ \| mode: \w+ .*downlink: \w+", 5, m)
    gateway_mode = bool(st and "mode: gateway" in st[1])
    if not st:
        check("alarm", False, "no answer to the CLI command 'alarm'")
    elif "Alarm: disarmed" not in st[1] or "downlink: DISARMED" not in st[1]:
        check("alarm", False, "the alarm is already armed; not touched")
    elif gateway_mode and not args.arm:
        print("[SKIP] alarm: gateway mode, add --arm to test it (arms the gateway's own alarm)")
    else:
        def set_alarm(on: bool):
            if gateway_mode:
                log.send("alarm home" if on else "alarm disarm")   # the CLI needs no user code
            else:
                publish("alarm/set", "ON" if on else "OFF")

        def alarm_step(on: bool):
            m = log.mark()
            t0 = time.time()
            set_alarm(on)
            r = log.wait(poll_rx + f": armed {int(on)}", 240, m)
            check(f"alarm {'ON' if on else 'OFF'}", r is not None,
                  f"delivered after {r[0] - t0:.0f} s" if r else "not delivered in 240 s")

        try:
            alarm_step(True)
        finally:
            alarm_step(False)       # also after Ctrl+C: never leave the alarm armed

    # 6. base picture after a gateway restart (HOLD keeps the Blackfin reference alive)
    if args.gateway_restart:
        m = log.mark()
        publish(f"{dev}/picture/set", "D3")      # make sure the camera has a fresh reference
        d = log.wait(poll_rx + r".*cmd 0xD3", DELIVER_WAIT_S, m)
        r = log.wait(picture_rx, 120, d[2] + 1) if d else None
        h = None
        c = None
        if r:
            publish(f"{dev}/picture/set", "HOLD")    # keep Blackfin on (BF_HOLD_S = 10 min) across reboot
            h = log.wait(poll_rx + r".*cmd 0xE8", 110, r[2] + 1)
        if h:
            log.send("reboot")
            time.sleep(3)
            c = log.wait(r"\[MQTT\] Connected to broker", 40, log.mark())
        if c:
            m = log.mark()
            publish(f"{dev}/picture/set", "D3")
            q = log.wait(r"No base for this delta: full picture 0xD1 for " + dev + " queued", 120, m)
            j = log.wait(r"\[ImageReceiver\] JPEG from " + dev, 180, q[2] + 1) if q else None
            check("base after gateway restart", j is not None,
                  ("0xD1 queued, full picture " + j[1].split("] ", 1)[1]) if j else
                  ("0xD1 queued but no full picture" if q else
                   "no base request (was the delta a full picture?)"))
        elif not d:
            check("base after gateway restart", False, f"pre-reboot D3 not delivered in {DELIVER_WAIT_S} s")
        elif not r:
            check("base after gateway restart", False, "pre-reboot D3 picture not received in 120 s")
        elif not h:
            check("base after gateway restart", False, "HOLD 0xE8 not delivered in 110 s before reboot")
        else:
            check("base after gateway restart", False, "gateway did not reconnect to MQTT after reboot")

    log.stop = True
    client.loop_stop()
    passed = sum(results)
    print(f"\n{passed}/{len(results)} checks passed")
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
