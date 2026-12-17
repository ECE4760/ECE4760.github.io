#!/usr/bin/env python3
"""
DAC waveforms of each modulation for the bits 1 0 1, computed with the firmware's own TX math
(256-entry Q15 sine table, 32-bit DDS phase, amplitude ramp, BPSK half-cycle flip, 2048 + s).
Bits are shortened to BIT_SAMPLES (and the ramp step scaled to match) so the carrier shape is visible.

    python make_waveforms.py        writes plots/mode_waveforms.png and plots/wave_<mode>.png
"""
import math
import os

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

FS = 50000
BIT_SAMPLES = 100                    # firmware: 1000 at 50 sym/s; shortened 10x for display
AMP_STEP = 32 * 1000 // BIT_SAMPLES  # ramp keeps the same share of a bit (1.28 ms of 20 ms)
SIN = [int(32767.0 * math.sin(2 * math.pi * i / 256)) for i in range(256)]
INCR = lambda f: int(f * 4294967296.0 / FS)
BLUE, GRAY, TEXT, TEXT2, GRID, SHADE = "#257de0", "#9a9a9a", "#191919", "#666666", "#e6e6e6", "#f3f3f3"
plt.rcParams.update({"font.size": 10, "axes.edgecolor": GRID, "axes.labelcolor": TEXT2, "xtick.color": TEXT2,
                     "ytick.color": TEXT2, "axes.spines.top": False, "axes.spines.right": False})


def synth(symbols, setting):
    """symbols: list of (label, value); setting(value) -> (target amplitude, frequency, flip). Returns DAC codes."""
    phase, amp, out = 0, setting(symbols[0][1])[0], []
    for _, v in symbols:
        target, f, flip = setting(v)
        for _ in range(BIT_SAMPLES):
            d = target - amp
            amp += AMP_STEP if d > AMP_STEP else -AMP_STEP if d < -AMP_STEP else d
            phase = (phase + INCR(f)) & 0xFFFFFFFF
            out.append(2048 + ((SIN[((phase + flip) & 0xFFFFFFFF) >> 24] * amp) >> 15))
    return out


BITS = [("1", 1), ("0", 0), ("1", 1)]
MODES = [
    ("OOK", "amplitude: 1 = on, 0 = off", BITS, lambda b: (2047 if b else 0, 2000, 0)),
    ("ASK", "amplitude: 1 = full (2047), 0 = half (1023)", BITS, lambda b: (2047 if b else 1023, 2000, 0)),
    ("BFSK", "frequency: 1 = 1200 Hz, 0 = 2200 Hz", BITS, lambda b: (2047, 1200 if b else 2200, 0)),
    ("8-FSK", "frequency: 3 bits pick 1 of 8 tones, 2200 + 200 × value Hz",
     [("101 → 3200 Hz", 5), ("010 → 2600 Hz", 2), ("111 → 3600 Hz", 7)], lambda s: (2047, 2200 + 200 * s, 0)),
    ("BPSK", "phase: 1 = 0°, 0 = 180° (same 2 kHz tone)", BITS, lambda b: (2047, 2000, 0 if b else 0x80000000)),
]


def draw(ax, name, rule, syms, setting, xlabel="Time in symbol periods (1 bit each; 3 bits each for 8-FSK)"):
    codes = synth(syms, setting)
    n = len(codes)
    for k in range(len(syms)):
        if k % 2 == 1:
            ax.axvspan(k * BIT_SAMPLES, (k + 1) * BIT_SAMPLES, color=SHADE, lw=0, zorder=0)
        ax.text((k + 0.5) * BIT_SAMPLES, 4300, syms[k][0], ha="center", va="bottom", fontsize=10, color=TEXT, fontweight="bold")
    if name == "BPSK":   # unflipped carrier for reference
        ax.plot(range(n), synth(syms, lambda b: (2047, 2000, 0)), color=GRAY, lw=1, ls="--", zorder=1, label="0° reference")
        ax.legend(loc="lower right", fontsize=8.5, frameon=False, bbox_to_anchor=(1.0, 1.0), borderaxespad=0)
    ax.plot(range(n), codes, color=BLUE, lw=1.5, drawstyle="steps-post", zorder=2)
    ax.axhline(2048, color=GRID, lw=1, zorder=0)
    ax.set_xlim(0, n)
    ax.set_ylim(-150, 4900)
    ax.set_yticks([0, 2048, 4095])
    ax.set_xticks([k * BIT_SAMPLES for k in range(len(syms) + 1)], [""] * (len(syms) + 1))
    ax.set_ylabel("DAC code")
    ax.set_title(f"{name}", loc="left", fontsize=12, fontweight="bold", color=TEXT, pad=14)
    ax.text(0.0, 1.0, f"   {rule}", transform=ax.transAxes, ha="left", va="bottom", fontsize=9, color=TEXT2)
    if xlabel:
        ax.set_xlabel(xlabel)


def main():
    os.makedirs("plots", exist_ok=True)
    fig, axs = plt.subplots(len(MODES), 1, figsize=(10, 12), sharex=False)
    for ax, (name, rule, syms, setting) in zip(axs, MODES):
        draw(ax, name, rule, syms, setting, xlabel=None if ax is not axs[-1] else
             "Time in symbol periods (1 bit each; 3 bits each for 8-FSK)")
    fig.suptitle("The same bits, five ways: DAC output for 1 0 1", x=0.01, ha="left", fontsize=14, fontweight="bold", color=TEXT)
    fig.text(0.01, 0.005, "Computed with the firmware's transmit math (sine table, DDS phase step, amplitude ramp). Symbols shortened 10× "
             "for visibility:\na real symbol at 50 sym/s lasts 20 ms (40 cycles of 2 kHz). DAC code 2048 = 1.024 V, 0.5 mV per code.",
             fontsize=8, color=TEXT2)
    fig.tight_layout(rect=(0, 0.03, 1, 0.97), h_pad=2.2)
    fig.savefig("plots/mode_waveforms.png", dpi=200)
    plt.close(fig)
    for name, rule, syms, setting in MODES:
        fig, ax = plt.subplots(figsize=(10, 2.8))
        draw(ax, name, rule, syms, setting, "Time in symbol periods (3 bits each)" if name == "8-FSK" else "Time in bit periods")
        fig.tight_layout()
        fig.savefig(f"plots/wave_{name.replace('-', '').lower()}.png", dpi=200)
        plt.close(fig)
    print("plots/mode_waveforms.png and plots/wave_*.png")


if __name__ == "__main__":
    main()
