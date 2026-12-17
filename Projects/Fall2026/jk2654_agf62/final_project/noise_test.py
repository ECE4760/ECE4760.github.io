#!/usr/bin/env python3
"""
Noise sweep for the Pico 2 acoustic modem (one-Pico cable loopback).

For every noise level and mode it sends the same test messages over the serial port,
reads the receiver's result line for each one and counts packets OK. Results go to
CSV files and a summary table (packets OK / packets sent per level and mode).

Usage:
    python noise_test.py COM5                         full sweep: levels 0-7, all 5 modes, 4 messages per cell
    python noise_test.py COM5 --reps 6                24 messages per cell (same as the simulation table)
    python noise_test.py COM5 --levels 4-7 --modes 2,3 --reps 3    rerun selected cells
Needs: pip install pyserial. Close any other terminal program on the port first.
"""
import argparse
import csv
import re
import sys
import time

import serial

MESSAGES = [   # 64 characters each = 2 packets
    "The quick brown fox jumps over the lazy dog while 9 cats watch!!",
    "Acoustic modem test message number two: 0123456789 ABCDEFGHIJKLM",
    "Pack my box with five dozen liquor jugs; sphinx of black quartz.",
    "ECE 4760 final project loopback test 4 of 4 - packets & checksum",
]
MODES = {1: "OOK", 2: "ASK", 3: "BFSK", 4: "MFSK", 5: "BPSK"}
PROMPT = "TX> "
TX_RE = re.compile(r"TX \[(\w+), noise (\d+)\]: (\d+) bytes, (\d+) packets, (\d+) total bits, (\d+) symbols, ([\d.]+) s")
RX_RE = re.compile(r'RX \[(\w+)\]: ".*" \((\d+)/(\d+) packets OK')
MSG_TIMEOUT = 120   # s to wait for the prompt after a message (64 chars at 25 sym/s takes ~23 s)
LATE_WAIT = 1.0     # s to keep listening after the prompt if no RX line was seen yet


class Board:
    """Serial link to the Pico: sends lines, collects output up to the next 'TX> ' prompt, logs everything."""

    def __init__(self, port, log):
        self.ser = serial.serial_for_url(port, 115200, timeout=0.05)
        self.buf = ""
        self.log = log

    def read(self):
        data = self.ser.read(self.ser.in_waiting or 1).decode("ascii", "replace").replace("\r", "")
        if data:
            self.log.write(data)
            self.log.flush()
            self.buf += data

    def wait_prompt(self, timeout):
        """Returns the text received before the next prompt, or None on timeout."""
        end = time.time() + timeout
        while time.time() < end:
            i = self.buf.find(PROMPT)
            if i >= 0:
                text, self.buf = self.buf[:i], self.buf[i + len(PROMPT):]
                return text
            self.read()
        return None

    def listen(self, seconds):
        """Returns whatever arrives within the given time (no prompt expected)."""
        end = time.time() + seconds
        while time.time() < end:
            self.read()
        text, self.buf = self.buf, ""
        return text

    def send(self, line):
        time.sleep(0.02)                    # let the firmware enter serial_read after printing the prompt
        for i in range(0, len(line), 16):   # small chunks keep the Pico's 32-byte UART FIFO from overflowing
            self.ser.write(line[i:i + 16].encode("ascii"))
            time.sleep(0.005)
        self.ser.write(b"\r")

    def sync(self):
        """Gets a fresh prompt: an empty line makes the firmware print 'TX> ' again (input is ignored while sending)."""
        self.buf = ""
        for _ in range(12):
            self.send("")
            if self.wait_prompt(3) is not None:
                self.listen(0.3)
                return
        sys.exit("No 'TX> ' prompt: check the port name, wiring to GP0/GP1 and that the firmware is running.")

    def command(self, line, expect):
        self.send(line)
        text = self.wait_prompt(5)
        if text is None or expect not in text:
            sys.exit(f"Command {line!r} got no {expect!r} reply (old firmware?). Received: {text!r}")


def score(text, mode):
    """Packets OK, packets sent, outcome and measured symbol rate for one message."""
    tx = TX_RE.search(text)
    sent = int(tx.group(4)) if tx else 2
    rate = int(tx.group(6)) / float(tx.group(7)) if tx and float(tx.group(7)) > 0 else None
    rx = [m for m in RX_RE.finditer(text) if m.group(1) == mode]
    if rx:
        ok = min(int(rx[0].group(2)), sent)
        outcome = f"{rx[0].group(2)}/{rx[0].group(3)} OK"
    else:
        ok = 0
        outcome = "unknown preamble" if "unknown preamble" in text else "bad header" if "bad header" in text else "not detected"
    return ok, sent, outcome, rate


def parse_list(s, lo, hi):
    out = []
    for part in s.split(","):
        a, _, b = part.partition("-")
        out += range(int(a), int(b or a) + 1)
    if any(v < lo or v > hi for v in out):
        sys.exit(f"Values must be {lo}-{hi}: {s}")
    return out


def main():
    ap = argparse.ArgumentParser(description="Noise sweep for the Pico 2 acoustic modem (cable loopback).")
    ap.add_argument("port", help="serial port of the USB-serial adapter, e.g. COM5 (Windows) or /dev/ttyUSB0")
    ap.add_argument("--levels", default="0-7", help="noise levels, e.g. 0-7 or 4,5,7 (default 0-7)")
    ap.add_argument("--modes", default="1-5", help="modes 1=OOK 2=ASK 3=BFSK 4=MFSK 5=BPSK, e.g. 1-5 or 2,3 (default all)")
    ap.add_argument("--reps", type=int, default=1, help="times each of the 4 messages is sent per cell (default 1)")
    ap.add_argument("--out", default="noise_" + time.strftime("%Y%m%d_%H%M"), help="output file prefix")
    a = ap.parse_args()
    levels, modes = parse_list(a.levels, 0, 7), parse_list(a.modes, 1, 5)

    n = len(levels) * len(modes) * a.reps * len(MESSAGES)
    print(f"{n} messages: levels {levels}, modes {[MODES[m] for m in modes]}, {a.reps} rep(s) x {len(MESSAGES)} messages per cell")
    print("At 50 sym/s: ~11.5 s per OOK/ASK/BFSK/BPSK message, ~4 s per MFSK message. Ctrl+C stops (results so far are kept).\n")

    totals, rates = {}, set()
    with open(a.out + "_serial.log", "w") as log, open(a.out + "_messages.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["noise_level", "mode", "rep", "message", "packets_ok", "packets_sent", "outcome", "symbol_rate"])
        board = Board(a.port, log)
        board.sync()
        try:
            for lvl in levels:
                board.command(f"noise:{lvl}", "Noise:")
                for m in modes:
                    name = MODES[m]
                    board.command(f"{m}:{name}", f"Mode: {name}")
                    for rep in range(a.reps):
                        for i, msg in enumerate(MESSAGES):
                            board.send(msg)
                            text = board.wait_prompt(MSG_TIMEOUT)
                            if text is None:
                                sys.exit(f"No prompt within {MSG_TIMEOUT} s after a message: is the board still running?")
                            if not RX_RE.search(text):
                                text += board.listen(LATE_WAIT)
                            ok, sent, outcome, rate = score(text, name)
                            if rate:
                                rates.add(round(rate))
                            t = totals.setdefault((lvl, m), [0, 0])
                            t[0] += ok
                            t[1] += sent
                            w.writerow([lvl, name, rep + 1, i + 1, ok, sent, outcome, f"{rate:.1f}" if rate else ""])
                            f.flush()
                            print(f"level {lvl} {name:4} rep {rep + 1} msg {i + 1}: {outcome:16} cell so far {t[0]}/{t[1]}")
        except KeyboardInterrupt:
            print("\nStopped early; waiting for the board to finish the current message...")
            board.sync()
        board.command("noise:0", "Noise:")   # leave the board with noise off

    with open(a.out + "_summary.csv", "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["noise_level"] + [MODES[m] + " ok/sent" for m in modes] + [MODES[m] + " %" for m in modes])
        print(f"\nPackets OK (symbol rate measured: {sorted(rates) or '?'} sym/s)")
        print("level | " + " | ".join(f"{MODES[m]:>13}" for m in modes))
        for lvl in levels:
            cells = [totals.get((lvl, m), [0, 0]) for m in modes]
            w.writerow([lvl] + [f"{ok}/{s}" for ok, s in cells] + [f"{100 * ok / s:.1f}" if s else "" for ok, s in cells])
            print(f"{lvl:5} | " + " | ".join(f"{100 * ok / s:5.1f}% ({ok:2}/{s:2})" if s else f"{'-':>13}" for ok, s in cells))
    print(f"\nFiles: {a.out}_summary.csv, {a.out}_messages.csv, {a.out}_serial.log")


if __name__ == "__main__":
    main()
