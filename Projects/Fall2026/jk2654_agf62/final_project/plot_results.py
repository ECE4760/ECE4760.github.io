#!/usr/bin/env python3
"""
Plots for the two-Pico acoustic modem tests (ota_results.csv from ota_test.py).

    python plot_results.py                      reads ota_results.csv, writes plots/*.png
    python plot_results.py --sim sim_tones.csv  also plots measured vs simulated tone levels at 100 sym/s
    python plot_results.py --noise noise_20261129_1304_messages.csv   noise sweep (noise_test.py) plots;
                                                the matching *_serial.log adds the received tone per level

A condition is one setup at one symbol rate; calibration runs (label ending "_cal") count with the same setup.
Needs: pip install matplotlib
"""
import argparse
import csv
import math
import os
import re
import statistics
from collections import defaultdict

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

MODES = ["OOK", "ASK", "BFSK", "MFSK", "BPSK"]
MODE_LABEL = {"MFSK": "8-FSK"}
COLORS = ["#257de0", "#f47230", "#00b894", "#f2a600", "#ee7fac", "#008a17", "#6a4ce2", "#ec4647"]   # fixed order
TEXT, TEXT2, GRID = "#191919", "#666666", "#e6e6e6"
START_AMP = 200   # receiver start-detection threshold (ADC LSB)
plt.rcParams.update({"font.size": 10, "axes.edgecolor": GRID, "axes.labelcolor": TEXT2, "xtick.color": TEXT2,
                     "ytick.color": TEXT2, "axes.titlesize": 12, "axes.titleweight": "bold", "axes.titlecolor": TEXT,
                     "axes.spines.top": False, "axes.spines.right": False, "legend.frameon": False})


def load(path):
    out = []
    for r in csv.DictReader(open(path, newline="")):
        if not r.get("mode"):
            continue                                   # blank separator rows
        setup = r["label"].removesuffix("_cal")
        r["cond"] = (setup, int(r["rate"]))
        out.append(r)
    return out


def cond_name(c):
    setup, rate = c
    place = "Wired" if setup == "wired" else f"Air {setup.rstrip('m')} m"
    return f"{place}, {rate} sym/s"


def cond_order(conds):
    def key(c):
        setup, rate = c
        try:
            dist = float(setup.rstrip("m"))
        except ValueError:
            dist = -1                                  # wired first
        return (dist, rate)
    return sorted(conds, key=key)


def wilson(k, n, z=1.96):
    if n == 0:
        return 0, 0
    p = k / n
    d = 1 + z * z / n
    c = (p + z * z / (2 * n)) / d
    h = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n)) / d
    return max(0, c - h), min(1, c + h)


def frame_bits(chars, mode):
    """Bits and symbols of one message (preamble, N, packets of count + payload + CRC); 8-FSK carries 3 bits per symbol."""
    npk = (chars + 31) // 32
    bits = 16 + npk * 24 + chars * 8
    syms = 8 + math.ceil((bits - 8) / 3) if mode == "MFSK" else bits
    return bits, syms


def grouped_bars(ax, conds, values, labels, ylabel, errs=None):
    w = 0.8 / len(conds)
    for i, c in enumerate(conds):
        xs = [m + (i - (len(conds) - 1) / 2) * w for m in range(len(MODES))]
        ys = [values[c].get(m, float("nan")) for m in MODES]
        ax.bar(xs, ys, w - 0.03, color=COLORS[i], label=cond_name(c), zorder=2)
        if errs:
            lo = [y - errs[c][m][0] for y, m in zip(ys, MODES)]
            hi = [errs[c][m][1] - y for y, m in zip(ys, MODES)]
            ax.errorbar(xs, ys, yerr=[lo, hi], fmt="none", ecolor=TEXT2, elinewidth=1, capsize=2, zorder=3)
        for x, y, m in zip(xs, ys, MODES):
            if not math.isnan(y):
                ax.annotate(labels[c][m], (x, (errs[c][m][1] if errs else y)), xytext=(0, 3), textcoords="offset points",
                            ha="center", va="bottom", fontsize=8, color=TEXT)
    ax.set_xticks(range(len(MODES)), [MODE_LABEL.get(m, m) for m in MODES])
    ax.set_ylabel(ylabel)
    ax.yaxis.grid(True, color=GRID, zorder=0)
    ax.set_axisbelow(True)


def fig_success(rows, conds, out):
    ok, sent = defaultdict(lambda: defaultdict(int)), defaultdict(lambda: defaultdict(int))
    for r in rows:
        ok[r["cond"]][r["mode"]] += int(r["packets_ok"])
        sent[r["cond"]][r["mode"]] += int(r["packets_sent"])
    vals = {c: {m: 100 * ok[c][m] / sent[c][m] for m in sent[c]} for c in conds}
    errs = {c: {m: tuple(100 * v for v in wilson(ok[c][m], sent[c][m])) for m in sent[c]} for c in conds}
    labs = {c: {m: f"{ok[c][m]}/{sent[c][m]}" for m in sent[c]} for c in conds}
    fig, ax = plt.subplots(figsize=(9, 4.6))
    grouped_bars(ax, conds, vals, labs, "Packets passing CRC (%)", errs)
    ax.set_ylim(0, 112)
    ax.set_title("Packet success rate by modulation", loc="left", pad=22)
    ax.text(0, 1.02, "Labels: packets OK / sent. Whiskers: 95% Wilson interval.", transform=ax.transAxes, color=TEXT2, fontsize=9, va="bottom")
    ax.legend(loc="lower center", bbox_to_anchor=(0.5, -0.25), ncol=len(conds))
    fig.tight_layout()
    fig.savefig(out, dpi=200)
    plt.close(fig)


def fig_tone(rows, conds, out):
    fig, ax = plt.subplots(figsize=(9, 4.6))
    for i, c in enumerate(conds):
        rs = [r for r in rows if r["cond"] == c]
        good = [r for r in rs if r["tone"] and r["packets_ok"] == r["packets_sent"]]
        bad = [r for r in rs if r["tone"] and r["packets_ok"] != r["packets_sent"]]
        lost = sum(1 for r in rs if not r["tone"])
        for k, (grp, mk) in enumerate([(good, "o"), (bad, "x")]):
            xs = [i + 0.28 * math.sin(j * 2.399) for j in range(len(grp))]   # deterministic jitter
            ys = [int(r["tone"]) for r in grp]
            ax.scatter(xs, ys, s=22, marker=mk, color=COLORS[i], linewidths=1.5 if mk == "x" else 0.6,
                       edgecolors="white" if mk == "o" else None, zorder=3, alpha=0.9)
        tones = sorted(int(r["tone"]) for r in rs if r["tone"])
        med = tones[len(tones) // 2] if tones else 0
        note = f"median {med}" + (f"\n{lost} not decoded" if lost else "")
        ax.annotate(note, (i, max(tones) if tones else START_AMP), xytext=(0, 8), textcoords="offset points",
                    ha="center", va="bottom", fontsize=8.5, color=TEXT)
    ax.axhline(START_AMP, color=TEXT2, lw=1, ls="--", zorder=1)
    ax.text(len(conds) - 0.5, START_AMP, f"start-detection threshold ({START_AMP})", ha="right", va="bottom", fontsize=8.5, color=TEXT2)
    ax.set_xticks(range(len(conds)), [cond_name(c) for c in conds])
    ax.set_xlim(-0.6, len(conds) - 0.4)
    ax.set_ylim(0, max(int(r["tone"]) for r in rows if r["tone"]) * 1.15)
    ax.set_ylabel("Received start-tone level (ADC LSB)")
    ax.yaxis.grid(True, color=GRID, zorder=0)
    ax.set_axisbelow(True)
    ax.set_title("Received signal level per message", loc="left")
    ax.scatter([], [], marker="o", color=TEXT2, label="all packets OK")
    ax.scatter([], [], marker="x", color=TEXT2, label="one or more packets failed")
    ax.legend(loc="upper right", fontsize=8.5)
    fig.tight_layout()
    fig.savefig(out, dpi=200)
    plt.close(fig)


def fig_goodput(rows, conds, out):
    bits_ok, airtime = defaultdict(lambda: defaultdict(float)), defaultdict(lambda: defaultdict(float))
    for r in rows:
        c, m, chars = r["cond"], r["mode"], int(r["chars"])
        bits_ok[c][m] += 8 * chars * int(r["packets_ok"]) / int(r["packets_sent"])
        airtime[c][m] += frame_bits(chars, m)[1] / c[1]
    vals = {c: {m: bits_ok[c][m] / airtime[c][m] for m in airtime[c]} for c in conds}
    labs = {c: {m: f"{vals[c][m]:.0f}" for m in airtime[c]} for c in conds}
    fig, ax = plt.subplots(figsize=(9, 4.6))
    grouped_bars(ax, conds, vals, labs, "Delivered text (bits/s)")
    ax.set_ylim(0, max(v for c in conds for v in vals[c].values()) * 1.15)
    ax.set_title("Effective throughput: correctly delivered text per second of transmission", loc="left")
    ax.legend(loc="upper left", fontsize=9)
    fig.tight_layout()
    fig.savefig(out, dpi=200)
    plt.close(fig)


def fig_sim(rows, sim_path, out):
    meas = [r for r in rows if r["cond"][1] == 100 and r["tone"]]
    sim = list(csv.DictReader(open(sim_path)))
    bins = list(range(200, 525, 25))
    fig, (a, b) = plt.subplots(1, 2, figsize=(10, 4.2), sharey=False)
    ok = [int(r["tone"]) for r in meas if r["packets_ok"] == r["packets_sent"]]
    bad = [int(r["tone"]) for r in meas if r["packets_ok"] != r["packets_sent"]]
    a.hist([ok, bad], bins=bins, stacked=True, color=[COLORS[2], COLORS[1]], edgecolor="white", linewidth=1,
           label=["all packets OK", "packets failed"], zorder=2)
    lost = sum(1 for r in rows if r["cond"][1] == 100 and not r["tone"])
    a.set_title("Measured: air, 100 sym/s", loc="left")
    a.text(0.03, 0.78, f"+{lost} messages not decoded (no level)", transform=a.transAxes, ha="left", va="top", fontsize=8.5, color=TEXT2)
    a.set_xlabel("Received start-tone level (ADC LSB)")
    a.set_ylabel("Messages")
    a.legend(fontsize=8.5, loc="upper left")
    ts = [[int(r["tone"]) for r in sim if int(r["rate"]) == rate] for rate in (50, 100)]
    b.hist(ts, bins=bins, color=[COLORS[0], COLORS[2]], edgecolor="white", linewidth=1, zorder=2,
           weights=[[100 / len(t)] * len(t) for t in ts], label=[f"{r} sym/s ({len(t)} messages)" for r, t in zip((50, 100), ts)])
    b.set_title("Simulated: receiver code, random start timing", loc="left")
    b.set_xlabel("Received start-tone level (ADC LSB)")
    b.set_ylabel("Messages (%)")
    b.legend(fontsize=8.5, loc="upper left")
    for ax in (a, b):
        ax.yaxis.grid(True, color=GRID, zorder=0)
        ax.set_axisbelow(True)
    fig.text(0.01, 0.01, "Simulated panel: firmware RX code run on a host with a fixed signal level and the message start "
             "swept across the 5 ms block grid (sim_tones.csv). It is a model, not a measurement.", fontsize=8, color=TEXT2)
    fig.tight_layout(rect=(0, 0.05, 1, 1))
    fig.savefig(out, dpi=200)
    plt.close(fig)


NOISE_DB = [None, 20, 10, 6, 3, 0, -3, -6]   # SNR per noise level (firmware noise_snr_db; level 0 = off)
SIM_NOISE_50 = {"OOK": [100, 100, 100, 100, 100, 100, 94, 4], "ASK": [100, 100, 100, 100, 98, 29, 0, 0],   # README
                "BFSK": [100, 100, 100, 100, 100, 100, 88, 17], "MFSK": [100, 100, 100, 100, 100, 100, 100, 38],
                "BPSK": [100, 100, 100, 100, 100, 100, 100, 17]}   # simulation, 50 sym/s, 24 messages per point


def noise_ticks():
    return ["off" if d is None else f"{d}" for d in NOISE_DB]


def fig_noise_success(rows, out):
    fig, axs = plt.subplots(1, len(MODES), figsize=(12, 3.8), sharey=True)
    for ax, m in zip(axs, MODES):
        ok, sent = defaultdict(int), defaultdict(int)
        for r in rows:
            if r["mode"] == m:
                ok[int(r["noise_level"])] += int(r["packets_ok"])
                sent[int(r["noise_level"])] += int(r["packets_sent"])
        lv = sorted(sent)
        y = [100 * ok[l] / sent[l] for l in lv]
        ci = [wilson(ok[l], sent[l]) for l in lv]
        ax.fill_between(lv, [100 * c[0] for c in ci], [100 * c[1] for c in ci], color=COLORS[0], alpha=0.12, lw=0, zorder=1)
        ax.plot(range(8), SIM_NOISE_50[m], color=TEXT2, lw=1.2, ls="--", zorder=2, label="simulation")
        ax.plot(lv, y, color=COLORS[0], lw=2, marker="o", ms=5, markeredgecolor="white", zorder=3, label="measured")
        ax.set_title(MODE_LABEL.get(m, m), loc="left")
        ax.set_xticks(range(8), noise_ticks(), fontsize=8)
        ax.set_xlabel("SNR per sample (dB)")
        ax.set_ylim(-4, 108)
        ax.yaxis.grid(True, color=GRID, zorder=0)
        ax.set_axisbelow(True)
    axs[0].set_ylabel("Packets passing CRC (%)")
    axs[0].legend(loc="lower left", fontsize=8.5)
    fig.suptitle("Packet success vs injected noise (cable loopback, 50 sym/s)", x=0.01, ha="left", fontweight="bold", color=TEXT)
    fig.text(0.01, 0.01, "Measured: 8 packets per point, shaded band = 95% Wilson interval. Simulation: firmware model, "
             "24 messages per point (README).", fontsize=8, color=TEXT2)
    fig.tight_layout(rect=(0, 0.04, 1, 0.97))
    fig.savefig(out, dpi=200)
    plt.close(fig)


def fig_noise_failures(rows, log_path, out):
    fig, (a, b) = plt.subplots(1, 2, figsize=(12, 4.4), gridspec_kw={"width_ratios": [1.6, 1]})
    cats = [("all packets OK", COLORS[0]), ("some packets failed CRC", COLORS[1]), ("lost at start sync", "#7a7a7a")]
    levels, xs, ticks = [4, 5, 6, 7], [], []
    for i, l in enumerate(levels):
        for j, m in enumerate(MODES):
            rs = [r for r in rows if int(r["noise_level"]) == l and r["mode"] == m]
            full = sum(r["packets_ok"] == r["packets_sent"] for r in rs)
            lost = sum(r["outcome"] in ("unknown preamble", "bad header", "not detected") for r in rs)
            part = len(rs) - full - lost
            x = i * 6 + j
            bottom = 0
            for (name, col), v in zip(cats, (full, part, lost)):
                a.bar(x, v, 0.8, bottom=bottom, color=col, edgecolor="white", linewidth=1, zorder=2,
                      label=name if (i, j) == (0, 0) else None)
                bottom += v
            xs.append(x)
            ticks.append(MODE_LABEL.get(m, m))
        a.text(i * 6 + 2, -0.2, f"Level {l} ({NOISE_DB[l]} dB)", ha="center", va="top", fontsize=9, color=TEXT,
               transform=matplotlib.transforms.blended_transform_factory(a.transData, a.transAxes))
    a.set_xticks(xs, ticks, rotation=90, fontsize=8)
    a.set_ylabel("Messages (4 per bar)")
    a.set_ylim(0, 4.9)
    a.set_title("What happened to each message", loc="left")
    a.legend(loc="upper center", ncol=3, fontsize=8.5, bbox_to_anchor=(0.5, 1.0))
    a.yaxis.grid(True, color=GRID, zorder=0)
    a.set_axisbelow(True)
    if log_path and os.path.exists(log_path):
        log = open(log_path).read().replace("\r", "")
        segs = re.split(r"\nNoise: (?:level (\d)[^\n]*|off)\n", log)
        tones = defaultdict(list)
        for k in range(1, len(segs), 2):
            tones[int(segs[k] or 0)] += [int(t) for t in re.findall(r"tone (\d+)", segs[k + 1])]
        lv = sorted(tones)
        med = [statistics.median(tones[l]) for l in lv]
        b.errorbar(lv, med, yerr=[[m - min(tones[l]) for m, l in zip(med, lv)], [max(tones[l]) - m for m, l in zip(med, lv)]],
                   fmt="o-", color=COLORS[0], ecolor=TEXT2, elinewidth=1, capsize=3, ms=5, lw=2, zorder=3)
        for l, m in zip(lv, med):
            b.annotate(f"{m:.0f}", (l, m), xytext=(6, 4), textcoords="offset points", fontsize=8, color=TEXT)
        b.axhline(START_AMP, color=TEXT2, lw=1, ls="--", zorder=1)
        b.text(-0.3, START_AMP, f"start threshold ({START_AMP})", ha="left", va="bottom", fontsize=8.5, color=TEXT2)
        b.set_xticks(range(8), noise_ticks(), fontsize=8)
        b.set_xlim(-0.4, 7.4)
        b.set_ylim(0, 1450)
        b.set_xlabel("SNR per sample (dB)")
        b.set_ylabel("Received start-tone level (ADC LSB)")
        b.set_title("Signal level left after making room for noise", loc="left")
        b.yaxis.grid(True, color=GRID, zorder=0)
        b.set_axisbelow(True)
    else:
        b.set_visible(False)
    fig.tight_layout()
    fig.subplots_adjust(bottom=0.25)
    fig.savefig(out, dpi=200)
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser(description="Plots from ota_results.csv")
    ap.add_argument("--csv", default="ota_results.csv")
    ap.add_argument("--sim", help="simulated tone levels (sim_tones.csv) for the 100 sym/s comparison")
    ap.add_argument("--noise", help="noise_test.py messages CSV (cable loopback noise sweep)")
    ap.add_argument("--out", default="plots")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    if a.noise:
        nrows = list(csv.DictReader(open(a.noise, newline="")))
        fig_noise_success(nrows, os.path.join(a.out, "5_noise_success.png"))
        fig_noise_failures(nrows, a.noise.replace("_messages.csv", "_serial.log"), os.path.join(a.out, "6_noise_failures.png"))
        print(f"Noise sweep plots in {a.out}/")
    if not os.path.exists(a.csv):
        return
    rows = load(a.csv)
    conds = cond_order({r["cond"] for r in rows})
    fig_success(rows, conds, os.path.join(a.out, "1_packet_success.png"))
    fig_tone(rows, conds, os.path.join(a.out, "2_signal_level.png"))
    fig_goodput(rows, conds, os.path.join(a.out, "3_throughput.png"))
    if a.sim and any(c[1] == 100 for c in conds):
        fig_sim(rows, a.sim, os.path.join(a.out, "4_timing_100sps.png"))
    print(f"Conditions: {[cond_name(c) for c in conds]}; plots in {a.out}/")


if __name__ == "__main__":
    main()
