#!/usr/bin/env python3
"""
Two-Pico test for the acoustic modem (same firmware on both boards).

The TX board (speaker) gets the mode commands and messages on one serial port; the RX board (mic)
prints what it decoded on another. For every message this script records packets OK, whether the
text arrived exactly, the bit error rate before the CRC (from the printed bits) and the received
tone level. Each run appends to one results CSV; --summary prints tables from it.

Usage:
    python ota_test.py --tx COM5 --rx COM6 --exp E2 --label 1.0m              one setup, all modes, 3 reps
    python ota_test.py --tx COM5 --rx COM6 --exp E6 --label 1.0m --long       one 254-char message per rep
    python ota_test.py --summary                                              tables of everything recorded
Needs: pip install pyserial. Close any other terminal program on both ports first.
"""
import argparse
import csv
import os
import re
import sys
import time
from collections import defaultdict

MESSAGES = [   # 64 characters each = 2 packets
    "The quick brown fox jumps over the lazy dog while 9 cats watch!!",
    "Acoustic modem test message number two: 0123456789 ABCDEFGHIJKLM",
    "Pack my box with five dozen liquor jugs; sphinx of black quartz.",
    "ECE 4760 final project loopback test 4 of 4 - packets & checksum",
]
LONG = ("Long message test: " + "The quick brown fox jumps over the lazy dog 0123456789. " * 5)[:254]   # 8 packets
MODES = {1: "OOK", 2: "ASK", 3: "BFSK", 4: "MFSK", 5: "BPSK"}
PREAMBLE = {"OOK": 0xA3, "ASK": 0xA5, "BFSK": 0xA6, "MFSK": 0xA9, "BPSK": 0xAA}   # same as preamble[] in the firmware
PROMPT = "TX> "
TX_RE = re.compile(r"TX \[(\w+), noise (\d+)\]: (\d+) bytes, (\d+) packets, (\d+) total bits, (\d+) symbols, ([\d.]+) s")
RX_RE = re.compile(r'RX \[(\w+)\]: "(.*)" \((\d+)/(\d+) packets OK, tone (\d+)')
HDR_RE = re.compile(r"RX bits: ([01]{8}) \[(\w+)\] ([01]{8}) \(")
PKT_RE = re.compile(r"^((?:[01]{8} )+)(OK|CRC FAIL)$")
MSG_TIMEOUT = 200   # s to wait for the TX prompt after a message (254 chars at 25 sym/s takes ~90 s)
LATE_WAIT = 1.5     # s to keep listening to the RX board after the TX board finishes
RESULTS = "ota_results.csv"
FIELDS = ["time", "exp", "label", "note", "rate", "mode", "rep", "message", "chars", "packets_ok", "packets_sent",
          "exact", "outcome", "tone", "bit_errors", "bits_compared"]


def crc16(crc, b):
    crc ^= b << 8
    for _ in range(8):
        crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def frame(msg, mode):
    """Expected bits as the firmware sends them: preamble + N, then per packet count | payload | CRC."""
    data = msg.encode("ascii")
    npk = (len(data) + 31) // 32
    head = f"{PREAMBLE[mode]:08b}{npk:08b}"
    pkts = []
    for p in range(npk):
        chunk = data[32 * p:32 * p + 32]
        crc = crc16(0xFFFF, npk) if p == 0 else 0xFFFF
        crc = crc16(crc, len(chunk))
        for b in chunk:
            crc = crc16(crc, b)
        pkts.append(f"{len(chunk):08b}" + "".join(f"{b:08b}" for b in chunk) + f"{crc:016b}")
    return head, pkts


def score(rx_text, msg, mode):
    """Packets OK, packets sent, exact text, outcome, tone, bit errors and bits compared for one message."""
    head, pkts = frame(msg, mode)
    lines = rx_text.splitlines()
    start = next((i for i, l in enumerate(lines) if (h := HDR_RE.search(l)) and h.group(2) == mode), None)   # header line
    final, errs, bits = None, 0, 0
    if start is not None:
        final = next((m for m in map(RX_RE.search, lines[start:]) if m and m.group(1) == mode), None)    # result line
        h = HDR_RE.search(lines[start])
        got = h.group(1) + h.group(3)
        errs += sum(a != b for a, b in zip(got, head))
        bits += len(head)
        p = 0
        for l in lines[start + 1:]:
            if RX_RE.search(l) or p == len(pkts):
                break
            m = PKT_RE.match(l.strip())
            if m:
                got = m.group(1).replace(" ", "")
                errs += sum(a != b for a, b in zip(got, pkts[p]))   # a corrupted final count shortens the packet:
                bits += min(len(got), len(pkts[p]))                 # only bits actually received are compared
                p += 1
    if final:
        ok, tone, exact = min(int(final.group(3)), len(pkts)), int(final.group(5)), final.group(2) == msg
        outcome = f"{final.group(3)}/{final.group(4)} OK"
    else:
        ok, tone, exact = 0, "", False
        outcome = ("no result line" if start is not None else "unknown preamble" if "unknown preamble" in rx_text
                   else "bad header" if "bad header" in rx_text else "not detected")
    return ok, len(pkts), exact, outcome, tone, errs, bits


class Board:
    """Serial link to one Pico: sends lines, collects output, logs everything to its own file."""

    def __init__(self, port, log_name, name):
        import serial
        self.ser = serial.serial_for_url(port, 115200, timeout=0)
        self.buf, self.log, self.name = "", open(log_name, "a"), name

    def read(self):
        data = self.ser.read(4096).decode("ascii", "replace").replace("\r", "")   # timeout 0: whatever has arrived
        if data:
            self.log.write(data)
            self.log.flush()
            self.buf += data

    def take(self):
        text, self.buf = self.buf, ""
        return text

    def send(self, line):
        time.sleep(0.02)                    # let the firmware enter serial_read after printing the prompt
        for i in range(0, len(line), 16):   # small chunks keep the Pico's 32-byte UART FIFO from overflowing
            self.ser.write(line[i:i + 16].encode("ascii"))
            time.sleep(0.005)
        self.ser.write(b"\r")


def pump(boards, seconds=0.01):
    end = time.time() + seconds
    while True:
        for b in boards:
            b.read()
        if time.time() >= end:
            return
        time.sleep(0.002)


def wait_prompt(b, others, timeout):
    """Text from board b up to its next prompt (others keep being read), or None on timeout."""
    end = time.time() + timeout
    while time.time() < end:
        i = b.buf.find(PROMPT)
        if i >= 0:
            text, b.buf = b.buf[:i], b.buf[i + len(PROMPT):]
            return text
        pump([b] + others)
    return None


def sync(b, others):
    b.buf = ""
    for _ in range(12):
        b.send("")
        if wait_prompt(b, others, 3) is not None:
            pump([b] + others, 0.3)
            b.take()
            return
    sys.exit(f"No 'TX> ' prompt from the {b.name} board: check its port, wiring to GP0/GP1 and that the firmware runs.")


def command(b, others, line, expect):
    b.send(line)
    text = wait_prompt(b, others, 5)
    if text is None or expect not in text:
        sys.exit(f"{b.name} board: command {line!r} got no {expect!r} reply. Received: {text!r}")


def summary(path):
    if not os.path.exists(path):
        sys.exit(f"No {path} yet: run a test first.")
    cells = defaultdict(lambda: [0, 0, 0, 0, 0, 0, [], 0])   # pk ok, pk sent, exact, msgs, bit errs, bits, tones, lost
    for r in csv.DictReader(open(path)):
        c = cells[(r["exp"], r["rate"], r["label"], r["mode"])]
        c[0] += int(r["packets_ok"]); c[1] += int(r["packets_sent"]); c[2] += r["exact"] == "1"; c[3] += 1
        c[4] += int(r["bit_errors"]); c[5] += int(r["bits_compared"]); c[7] += r["bits_compared"] == "0"
        if r["tone"]:
            c[6].append(int(r["tone"]))
    for exp in sorted({k[0] for k in cells}):
        print(f"\n== {exp}: packets OK % | BER before CRC | messages lost | median tone (ADC LSB)")
        dist = lambda label: float(m.group()) if (m := re.match(r"\d+(\.\d+)?", label)) else float("inf")
        rows = sorted({(k[1], k[2]) for k in cells if k[0] == exp}, key=lambda x: (int(x[0] or 0), dist(x[1]), x[1]))
        modes = [m for m in MODES.values() if any(k[0] == exp and k[3] == m for k in cells)]
        print(f"{'rate':>4} {'label':>10} | " + " | ".join(f"{m:^27}" for m in modes))
        for rate, label in rows:
            out = []
            for m in modes:
                c = cells.get((exp, rate, label, m))
                if not c:
                    out.append(f"{'-':^27}")
                    continue
                ber = f"{c[4] / c[5]:.1e}" if c[5] else "  n/a  "
                tone = sorted(c[6])[len(c[6]) // 2] if c[6] else "-"
                out.append(f"{100 * c[0] / c[1]:5.1f}% {ber:>7} {c[7]:2}/{c[3]:<2} {tone:>5}")
            print(f"{rate:>4} {label:>10} | " + " | ".join(out))


def main():
    ap = argparse.ArgumentParser(description="Two-Pico acoustic modem test (same firmware on both boards).")
    ap.add_argument("--tx", help="serial port of the TX (speaker) board, e.g. COM5")
    ap.add_argument("--rx", help="serial port of the RX (mic) board, e.g. COM6")
    ap.add_argument("--exp", help="experiment id, e.g. E2")
    ap.add_argument("--label", help="setup label, e.g. 1.0m or wired")
    ap.add_argument("--note", default="", help="free text saved with each row, e.g. 'fan on, 55 dBA'")
    ap.add_argument("--modes", default="1-5", help="modes 1=OOK 2=ASK 3=BFSK 4=MFSK 5=BPSK, e.g. 1-5 or 2,4 (default all)")
    ap.add_argument("--reps", type=int, default=3, help="repeats of the message set per mode (default 3)")
    ap.add_argument("--long", action="store_true", help="send one 254-char message (8 packets) per rep instead of the 4 x 64-char set")
    ap.add_argument("--out", default=RESULTS, help=f"results CSV (appended; default {RESULTS})")
    ap.add_argument("--summary", action="store_true", help="print tables from the results CSV and exit")
    a = ap.parse_args()
    if a.summary:
        return summary(a.out)
    if not (a.tx and a.rx and a.exp and a.label):
        ap.error("--tx, --rx, --exp and --label are required (or use --summary)")
    modes = []
    for part in a.modes.split(","):
        lo, _, hi = part.partition("-")
        modes += range(int(lo), int(hi or lo) + 1)
    msgs = [LONG] if a.long else MESSAGES
    print(f"{a.exp} {a.label}: modes {[MODES[m] for m in modes]}, {a.reps} rep(s) x {len(msgs)} message(s). Ctrl+C stops (rows so far are kept).")

    new = not os.path.exists(a.out)
    log = f"{a.exp}_{a.label}".replace(" ", "_")
    with open(a.out, "a", newline="") as f:
        w = csv.DictWriter(f, FIELDS)
        if new:
            w.writeheader()
        tx, rx = Board(a.tx, log + "_TX.log", "TX"), Board(a.rx, log + "_RX.log", "RX")
        sync(tx, [rx])
        sync(rx, [tx])
        command(rx, [tx], "noise:0", "Noise:")   # no injected noise on either board
        command(tx, [rx], "noise:0", "Noise:")
        rate = None
        try:
            for m in modes:
                name = MODES[m]
                command(tx, [rx], f"{m}:{name}", f"Mode: {name}")
                good = sent = 0
                for rep in range(a.reps):
                    for i, msg in enumerate(msgs):
                        pump([rx])
                        rx.take()                                  # drop RX output from before this message
                        tx.send(msg)
                        text = wait_prompt(tx, [rx], MSG_TIMEOUT)
                        if text is None:
                            sys.exit(f"No prompt from the TX board within {MSG_TIMEOUT} s: is it still running?")
                        t = TX_RE.search(text)
                        if t and float(t.group(7)) > 0:
                            rate = round(int(t.group(6)) / float(t.group(7)))
                        pump([tx, rx], LATE_WAIT)
                        ok, n, exact, outcome, tone, errs, bits = score(rx.take(), msg, name)
                        good += ok
                        sent += n
                        w.writerow(dict(time=time.strftime("%Y-%m-%d %H:%M:%S"), exp=a.exp, label=a.label, note=a.note,
                                        rate=rate or "", mode=name, rep=rep + 1, message=i + 1, chars=len(msg),
                                        packets_ok=ok, packets_sent=n, exact=int(exact), outcome=outcome, tone=tone,
                                        bit_errors=errs, bits_compared=bits))
                        f.flush()
                        print(f"{name:4} rep {rep + 1} msg {i + 1}: {outcome:16} tone {tone!s:>5}  bit errors {errs}/{bits}"
                              f"   mode so far {good}/{sent} packets")
        except KeyboardInterrupt:
            print("\nStopped early; waiting for the TX board to finish the current message...")
            sync(tx, [rx])
    print(f"\nSymbol rate measured from the TX board: {rate} sym/s. Rows appended to {a.out}.")
    summary(a.out)


if __name__ == "__main__":
    main()
