"""Range model for the Pico acoustic modem: level-vs-distance extrapolation and noise/reverb limits."""
import csv, math, os
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

OUT = os.path.dirname(os.path.abspath(__file__))
db = lambda x: 20 * math.log10(x)
undb = lambda x: 10 ** (x / 20)

# Measured anchor and firmware constants
R0, A0, A0_S2 = 0.05, 313.0, 446.0
START_AMP, CLIP = 200.0, 2047.0
N, FS = 125, 25e3
PG = 10 * math.log10(N / 2)  # Goertzel processing gain vs per-sample SNR over 0-12.5 kHz

SCEN = {"a": ("(a) current: half volume, current mic gain", 1.0),
        "b": ("(b) full volume (+10 dB)", undb(10)),
        "c": ("(c) full volume + 5x mic gain", undb(10) * 5)}

def r_at(level0, thr):  # 1/r spreading from the 0.05 m anchor
    return R0 * level0 / thr

print("== 1. Signal-level-limited range ==")
for k, (name, g) in SCEN.items():
    a = A0 * g
    print(f"{name}: {a:.0f} LSB @0.05 m, clip below {r_at(a, CLIP)*100:.1f} cm, "
          f"r(200 LSB) = {r_at(a, START_AMP):.3f} m (x0.5..x2: {r_at(a, START_AMP)/2:.3f}-{2*r_at(a, START_AMP):.3f})")
print(f"session-2 anchor 446 LSB: r(200) = {r_at(A0_S2, START_AMP):.3f} m")
print(f"(b) if half-knob is -20 dB (A-taper): {A0*10:.0f} LSB @5cm, clip < {r_at(A0*10, CLIP)*100:.1f} cm, "
      f"r(200) = {r_at(A0*10, START_AMP):.2f} m")

# Mic chain: Goertzel amplitude (peak LSB) -> SPL, gain 25..125x, -44 dBV/Pa
V_LSB = 3.3 / 4096
S_MIC = undb(-44)
def lsb_to_spl(lsb, gain):
    vrms = lsb * V_LSB / math.sqrt(2)
    return db(vrms / gain / S_MIC / 20e-6)
print("\n== Mic-chain implied SPL at 0.05 m, current settings ==")
for gain in (25, 56, 125):
    print(f"gain {gain}x: 313 LSB = {lsb_to_spl(313, gain):.1f} dB SPL; 1 LSB = {lsb_to_spl(1, gain):.1f} dB SPL")

# Speaker-sensitivity route (assumed 80-85 dB SPL @1 W/1 m, 2.3 W rated)
print("\n== Speaker SPL @1 m ==")
for s in (80, 82, 85):
    full = s + 10 * math.log10(2.3)
    print(f"sens {s}: full {full:.1f}, 10% {full-10:.1f}, 1% {full-20:.1f} dB SPL @1m; "
          f"at 0.05 m (10%): {full-10+26:.1f}")
anchor_1m = [lsb_to_spl(313, g) - db(1 / R0) for g in (125, 56, 25)]
print("anchor route, current settings @1 m:", [f"{x:.1f}" for x in anchor_1m])

# Noise: NC curves (2 kHz octave band) -> 200 Hz band
oct_bw = 2000 * (2 ** 0.5 - 2 ** -0.5)
band_corr = 10 * math.log10(oct_bw / 200)
print(f"\n== Ambient noise: octave BW {oct_bw:.0f} Hz, octave->200 Hz band = -{band_corr:.1f} dB ==")
NC2K = {"NC-30": 29, "NC-35": 34, "NC-40": 39}
for k, v in NC2K.items():
    print(f"{k}: 2 kHz octave {v} dB -> 200 Hz band {v-band_corr:.1f} dB SPL")
mic_self = 34 - 10 * math.log10(15000 / 200)
print(f"mic self-noise (94-60=34 dBA, ~15 kHz A-wtd BW) in 200 Hz band: {mic_self:.1f} dB SPL")

# ADC noise in Goertzel amplitude units (assumed sigma ~2 LSB rms, ENOB ~9)
sig_adc = 2.0
adc_g = 2 * sig_adc / math.sqrt(N)
print(f"ADC noise (sigma {sig_adc} LSB) in Goertzel amplitude: {adc_g:.2f} LSB")
for gm in (1, 5):
    ac = undb(34 - band_corr - lsb_to_spl(1, 56)) * gm
    tot = math.hypot(adc_g, ac)
    thr = tot * undb(24 + 6)
    print(f"mic gain x{gm}: acoustic {ac:.2f} LSB, total floor {tot:.2f} LSB, floor+27 dB = {thr:.1f} LSB")

START_D = 20.0
print(f"\n(d) START_AMP={START_D:.0f}: current r = {r_at(A0, START_D):.2f} m, full vol r = {r_at(A0*undb(10), START_D):.2f} m, "
      f"full+5x r = {r_at(A0*undb(10)*5, START_D):.1f} m")

# Free-field noise-limited range, anchored on measured LSB:
# noise floor (Goertzel LSB) = ADC noise (+) ambient band noise mapped through the unknown mic gain
REQ = {"OOK": 0 + PG, "ASK": 6 + PG, "BFSK": -3 + PG, "8-FSK": -3 + PG, "BPSK": -3 + PG}
ALPHA = 0.01  # dB/m air absorption near 2-3.6 kHz (assumed, ISO 9613-1 order of magnitude)
def floor_lsb(gain, amb, gmic=1):
    return math.hypot(adc_g, undb(amb - lsb_to_spl(1, gain)) * gmic)
def r_free(a0, floor, req):
    lo, hi = 0.01, 1e4
    for _ in range(100):
        m = math.sqrt(lo * hi)
        (lo, hi) = (m, hi) if db(a0 * R0 / m) - ALPHA * m - db(floor) >= req else (lo, m)
    return lo
# low: gain 125x, NC-40, anchor -6 dB; nom: 56x, NC-35; high: 25x, NC-30, anchor +6 dB
BANDS = [(125, 30.5, 0.5), (56, 25.5, 1.0), (25, 20.5, 2.0)]
print(f"\n== Free-field noise-limited range (required in-bin SNR = per-sample + {PG:.1f} dB) ==")
for k, (name, g) in SCEN.items():
    gmic = 5 if k == "c" else 1
    fl = [floor_lsb(gn, amb, gmic) for gn, amb, _ in BANDS]
    print(f"{name}: noise floor {fl[0]:.2f}/{fl[1]:.2f}/{fl[2]:.2f} LSB")
    for mode, req in REQ.items():
        rs = [r_free(A0 * g * f, fl_i, req) for (gn, amb, f), fl_i in zip(BANDS, fl)]
        print(f"   {mode:6s} req {req:4.1f} dB: " + " / ".join(f"{x:6.1f}" for x in rs) + " m")
print("cross-check, anchor-implied SPL @1 m current:", [f"{lsb_to_spl(313, g) - db(1/R0):.1f}" for g in (125, 56, 25)])

# Room: critical distance and DRR-limited range per mode
def rc(Q, V, T):
    return 0.057 * math.sqrt(Q * V / T)
rcs = [rc(2, 200, 0.8), rc(2.5, 200, 0.7), rc(3, 200, 0.6)]
rc_lsb = A0 * undb(10) * 5 * R0 / rc(2.5, 200, 0.7)
print(f"(c) reverberant steady-state level = {rc_lsb:.0f} LSB, after one 20 ms symbol buildup {rc_lsb*undb(10*math.log10(1-math.exp(-13.8*0.02/0.7))):.0f} LSB")
print(f"\n== Critical distance: low {rcs[0]:.2f}, nom {rcs[1]:.2f}, high {rcs[2]:.2f} m ==")
print(f"reverb decay per 20 ms symbol at RT60 0.7 s: {60*0.02/0.7:.1f} dB; "
      f"buildup after 20 ms: {10*math.log10(1-math.exp(-13.8*0.02/0.7)):.1f} dB re steady state")
# Interference power in decision bin as fraction of reverberant power R
OCC = {"OOK": 0.5, "ASK": 0.5, "BPSK": 1.0, "BFSK": 0.5, "8-FSK": 1 / 8}
DRR_LIM = {}
for mode, req in REQ.items():
    drr = req + 10 * math.log10(OCC[mode])
    k = undb(-drr)
    DRR_LIM[mode] = (0.5 * k * rcs[0], k * rcs[1], k * rcs[2])
    print(f"{mode:6s} DRR >= {drr:4.1f} dB -> r <= {k:.2f} r_c = {k*rcs[1]:.2f} m "
          f"(band {0.5*k*rcs[0]:.2f}-{k*rcs[2]:.2f})")

# Summary table: min(start-threshold limit, DRR limit)
print("\n== Summary (nominal, low-high) ==")
start = {"a": A0, "b": A0 * undb(10), "c": A0 * undb(10) * 5}
rows = [("(a)", start["a"], START_AMP), ("(b)", start["b"], START_AMP),
        ("(c)", start["c"], START_AMP), ("(d) cur", start["a"], START_D), ("(d) full", start["b"], START_D)]
for label, a, thr in rows:
    rs = r_at(a, thr)
    s_band = (max(R0, rs / 2), rs, 2 * rs)
    cells = []
    for mode in REQ:
        d = DRR_LIM[mode]
        cells.append(f"{mode} {min(s_band[1], d[1]):.2f} ({min(s_band[0], d[0]):.2f}-{min(s_band[2], d[2]):.2f})")
    print(label, " | ".join(cells))

# CSV + plot
r = np.geomspace(0.03, 10, 40)
with open(os.path.join(OUT, "level_vs_distance.csv"), "w", newline="") as f:
    w = csv.writer(f)
    w.writerow(["distance_m", "scenario", "tone_lsb", "adc_clipped"])
    for k, (name, g) in SCEN.items():
        for ri in r:
            t = A0 * g * R0 / ri
            w.writerow([f"{ri:.4f}", name, f"{t:.1f}", int(t >= CLIP)])
    w.writerow([R0, "measured 50 sym/s (median, 282-343)", A0, 0])
    w.writerow([R0, "measured 100 sym/s (median)", A0_S2, 0])

plt.rcParams.update({"font.size": 10, "axes.edgecolor": "#666666", "axes.labelcolor": "#191919",
                     "xtick.color": "#666666", "ytick.color": "#666666"})
fig, ax = plt.subplots(figsize=(8, 5.2), dpi=150)
ax.axvspan(rcs[0], 10, color="#efefef", lw=0)
ax.text(rcs[0] * 1.08, 1100, f"beyond critical distance\n(~{rcs[0]:.1f}-{rcs[2]:.1f} m):\nroom echo dominates,\nlevel stops falling",
        fontsize=8, color="#666666", va="top")
colors = ["#257de0", "#f47230", "#00b894"]
labels = ["(a) current settings", "(b) full volume", "(c) full volume + 5x mic gain"]
for (k, (name, g)), c, lab in zip(SCEN.items(), colors, labels):
    t = A0 * g * R0 / r
    ax.plot(r, t, color=c, lw=2, label=lab)
    ax.fill_between(r, t / 2, t * 2, color=c, alpha=0.08, lw=0)
    ax.plot(r, np.hypot(t, A0 * g * R0 / rcs[1]), color=c, lw=1, ls=(0, (4, 3)))
    rs = r_at(A0 * g, START_AMP)
    ax.plot([rs], [START_AMP], "o", ms=8, color=c, mec="white", mew=2, zorder=5)
    ax.annotate(f"{rs:.2f} m" if rs < 1 else f"{rs:.1f} m", (rs, START_AMP), xytext=(4, -14),
                textcoords="offset points", fontsize=8, color="#191919")
ax.plot([], [], color="#666666", lw=1, ls=(0, (4, 3)), label=f"same, in a room (steady-state reverb, r_c = {rcs[1]:.1f} m)")
ax.axhline(START_AMP, color="#191919", lw=1, ls="--")
ax.text(9.5, START_AMP * 1.08, "START_AMP = 200 LSB (start detection)", ha="right", fontsize=8, color="#191919")
ax.axhline(CLIP, color="#666666", lw=1, ls=":")
ax.text(9.5, CLIP * 1.08, "ADC clipping ~2047 LSB", ha="right", fontsize=8, color="#666666")
ax.plot([R0], [A0], "D", ms=8, color="#191919", mec="white", mew=1.5, zorder=6, label="measured, 50 sym/s (313 LSB)")
ax.errorbar([R0], [A0], yerr=[[A0 - 282], [343 - A0]], color="#191919", lw=1, capsize=3, zorder=6)
ax.plot([R0], [A0_S2], "s", ms=7, color="#666666", mec="white", mew=1.5, zorder=6, label="measured, 100 sym/s session (446 LSB)")
ax.set_xscale("log"); ax.set_yscale("log")
ax.set_xlim(0.03, 10); ax.set_ylim(5, 2e4)
ax.set_xlabel("speaker-to-mic distance (m)")
ax.set_ylabel("predicted 2 kHz Goertzel amplitude (ADC LSB)")
ax.set_title("At current settings the start threshold is crossed at ~8 cm;\n"
             "full volume reaches ~25 cm, full volume + 5x mic gain ~1.2 m (1/r, shaded ±6 dB)",
             fontsize=10.5, loc="left", color="#191919")
ax.grid(True, which="major", color="#e5e5e5", lw=0.6)
for s in ("top", "right"):
    ax.spines[s].set_visible(False)
ax.legend(loc="lower left", fontsize=8, frameon=False)
fig.tight_layout()
fig.savefig(os.path.join(OUT, "range_extrapolation.png"))
print("\nwrote CSV and PNG")
