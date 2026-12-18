"""Capture and analyze binary USB telemetry from pico_phone."""
import argparse
import csv
import json
import time
import wave
from datetime import datetime
from pathlib import Path
from struct import Struct

import numpy as np

STATUS = Struct("<8Ii90I")
FRAME = Struct("<9If4I")
FIELDS = (
    "us ap connected gain_shift prefill capacity rssi_id dbm poll_us mic dac "
    "rx lost sent send_errors missed drops invalid resync rx_over ring_over "
    "underruns silent inserted repeat late jumps timeouts rediscoveries "
    "skipped jobs overdue arrival_over count"
).split()
AUDIO = (
    "capture aec_us enabled valid reset train hold trip gain "
    "fallback resets promotions ring"
).split()
MASK = 2**32 - 1
SIZES = {b"PST1": 400, b"PAF1": 828}


def records(buf):
    while len(buf) >= 4:
        magic = bytes(buf[:4])
        if magic not in SIZES:
            del buf[0]
            continue
        size = SIZES[magic]
        if len(buf) < size:
            break
        if buf[size - 4:size] != b"END!":
            del buf[0]
            continue
        yield bytes(buf[:size])
        del buf[:size]


def stats(values):
    if not len(values):
        return None
    x = np.asarray(values, dtype=float)
    return dict(
        mean=float(x.mean()),
        min=float(x.min()),
        max=float(x.max()),
        p50=float(np.median(x)),
        p95=float(np.percentile(x, 95)),
        p99=float(np.percentile(x, 99)),
        sd=float(x.std()),
        n=len(x),
    )


def analyze(folder, test):
    buf = bytearray()
    rows, frames, arrivals = [], [], []
    last_us = None
    elapsed = 0

    with (folder / "raw.bin").open("rb") as raw, (folder / "audio.tmp").open("wb") as pcm:
        while chunk := raw.read(65536):
            buf.extend(chunk)
            for data in records(buf):
                if data.startswith(b"PST1"):
                    values = STATUS.unpack_from(data)
                    row = dict(zip(FIELDS, values[1:35]))
                    if last_us is not None:
                        elapsed += (row["us"] - last_us) & MASK
                        if row["mic"] < rows[-1]["mic"]:
                            raise ValueError("Board restarted. Repeat the run.")
                        arrivals.extend(
                            elapsed - ((row["us"] - t) & MASK)
                            for t in values[35:35 + row["count"]]
                        )
                    last_us = row["us"]
                    rows.append(dict(seconds=elapsed / 1e6, **row))
                elif rows:
                    frames.append(FRAME.unpack_from(data)[1:])
                    pcm.write(data[56:-4])

    if len(rows) < 2:
        raise ValueError("No usable benchmark heartbeats. Check firmware and port.")

    first, last = rows[0], rows[-1]
    seconds = last["seconds"]
    delta = {k: (last[k] - first[k]) & MASK for k in FIELDS[9:-1]}
    polls = [b for a, b in zip(rows, rows[1:]) if a["rssi_id"] != b["rssi_id"]]
    gaps = np.diff(arrivals)
    total = delta["rx"] + delta["lost"]

    result = dict(
        seconds=seconds,
        role="AP" if first["ap"] else "STA",
        counters=delta,
        prefill=first["prefill"],
        capacity=first["capacity"],
        gain_shift=first["gain_shift"],
        gap_pct=100 * delta["lost"] / total if total else None,
        rx_pcm_kbps=delta["rx"] * 2.048 / seconds,
        tx_pcm_kbps=delta["sent"] * 2.048 / seconds,
        mic_hz=delta["mic"] * 128 / seconds,
        dac_hz=delta["dac"] * 128 / seconds,
        silent_buffer_ms=8 * delta["silent"],
        rssi_dbm=stats([r["dbm"] for r in polls if -127 <= r["dbm"] < 0]),
        rssi_poll_us=stats([r["poll_us"] for r in polls]),
        interarrival_ms=stats(gaps / 1000),
        heartbeat_ms=stats(np.diff([r["seconds"] for r in rows]) * 1000),
        frames_logged=len(frames),
        warnings=[],
    )

    def save(name, header, data):
        with (folder / name).open("w", newline="") as f:
            writer = csv.writer(f)
            writer.writerow(header)
            writer.writerows(data)

    save("telemetry.csv", list(first), [r.values() for r in rows])
    save("arrivals.csv", ["device_relative_us", "interval_us"], zip(arrivals, ["", *gaps]))

    warn = result["warnings"].append
    if delta["arrival_over"]:
        warn("Arrival timestamps dropped. Interval statistics include gaps.")
    if delta["skipped"] or delta["jobs"] != len(frames):
        warn("Incomplete frame telemetry. Timing percentiles and audio use observed frames.")
    if not all(r["connected"] for r in rows) or delta["timeouts"] or delta["jumps"]:
        warn("Peer interruption or sequence discontinuity. Gap percentage excludes some outages.")
    if not delta["rx"]:
        warn("No accepted audio received.")

    if frames:
        meta = np.array(frames)
        samples = np.memmap(folder / "audio.tmp", mode="r", dtype="<i2").reshape(-1, 3, 128)
        power = np.mean(np.square(samples, dtype=float), axis=2)
        peaks = np.max(np.abs(samples.astype(np.int32)), axis=2)
        indices = (meta[:, 0] - meta[0, 0]).astype(int)
        holes = int(indices[-1] + 1 - len(frames))

        result.update(
            missing_audio_slots=holes,
            aec_us=stats(meta[:, 1]),
            ring=stats(meta[:, 12]),
            training_pct=100 * meta[:, 5].mean(),
            hold_pct=100 * meta[:, 6].mean(),
            trips=int(meta[:, 7].sum()),
            target_gain=stats(meta[:, 8]),
        )
        for k in ("fallback", "resets", "promotions"):
            result[k] = int(meta[-1, AUDIO.index(k)] - meta[0, AUDIO.index(k)])
        if holes:
            warn("Missing capture slots are zero-filled in WAVs and excluded from energy statistics.")

        save(
            "frames.csv",
            ["audio_s", *AUDIO, "far_rms", "near_rms", "out_rms", "far_peak", "near_peak", "out_peak"],
            np.column_stack((indices * 0.008, meta, np.sqrt(power), peaks)),
        )

        for i, name in enumerate(("far", "near", "out")):
            result[name] = dict(
                rms=float(np.sqrt(power[:, i].mean())),
                peak=int(peaks[:, i].max()),
                near_rail_pct=100 * float(np.mean(np.abs(samples[:, i].astype(np.int32)) >= 32700)),
            )
            if test not in ("distance", "stability"):
                track = np.zeros((indices[-1] + 1, 128), dtype="<i2")
                track[indices] = samples[:, i]
                with wave.open(str(folder / (name + ".wav")), "wb") as w:
                    w.setparams((1, 2, 16000, 0, "NONE", "NONE"))
                    w.writeframes(track.tobytes())

        for state in (0, 1):
            use = (meta[:, 2] == state) & (meta[:, 3] == 1) & (power[:, 0] > 2500)
            if use.any():
                p = power[use].mean(axis=0)
                result["active_on" if state else "active_off"] = dict(
                    frames=int(use.sum()),
                    near_rms=float(np.sqrt(p[1])),
                    out_rms=float(np.sqrt(p[2])),
                    reduction_db=float(10 * np.log10((p[1] + 1) / (p[2] + 1))),
                )

        if test == "latency" and not holes and len(frames) > 125:
            x = samples[:, 2].flatten().astype(float)
            y = samples[:, 0].flatten().astype(float)
            x -= x.mean()
            y -= y.mean()
            size = 1 << (2 * len(x) - 1).bit_length()
            corr = np.fft.irfft(np.fft.rfft(y, size) * np.fft.rfft(x, size).conj(), size)
            lag = 640 + np.argmax(np.abs(corr[640:8001]))
            result["roundtrip_candidate_ms"] = float(lag / 16)
            result["abs_corr"] = float(
                abs(corr[lag]) / (np.linalg.norm(x[:-lag]) * np.linalg.norm(y[lag:]) + 1e-12)
            )

        del samples

    (folder / "audio.tmp").unlink()
    (folder / "summary.json").write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))


def main():
    import serial

    parser = argparse.ArgumentParser()
    parser.add_argument("port")
    parser.add_argument(
        "--test",
        choices="distance stability aec speech silence doubletalk latency".split(),
        required=True,
    )
    parser.add_argument("--duration", type=float, default=60)
    parser.add_argument("--distance", type=float)
    parser.add_argument("--notes", default="")
    args = parser.parse_args()
    if args.duration < 1:
        parser.error("Use at least one second.")

    folder = Path("results") / (datetime.now().strftime("%Y%m%d_%H%M%S_%f_") + args.test)
    folder.mkdir(parents=True)
    config = dict(vars(args), start_local=datetime.now().astimezone().isoformat())
    buf = bytearray()
    start = None

    with serial.Serial(args.port, 115200, timeout=0.08) as ser, (folder / "raw.bin").open("wb") as raw:
        ser.reset_input_buffer()
        deadline = time.monotonic() + 15
        try:
            while True:
                if time.monotonic() > deadline:
                    raise TimeoutError("No benchmark heartbeat for 15 seconds. Check port, firmware or link.")
                buf.extend(ser.read(4096))
                for data in records(buf):
                    if data.startswith(b"PST1"):
                        v = STATUS.unpack_from(data)
                        if start is None:
                            start = v[1]
                            print("Recording", folder)
                        deadline = time.monotonic() + 15
                        t = ((v[1] - start) & MASK) / 1e6
                        print(
                            f"{t:6.1f}s  peer={v[3]}  RSSI={v[8] or 'n/a'}  rx={v[12]} lost={v[13]}",
                            end="\r",
                            flush=True,
                        )
                        raw.write(data)
                        if t >= args.duration:
                            config["complete"] = True
                            break
                    elif start is not None:
                        raw.write(data)
                else:
                    continue
                break
        except (KeyboardInterrupt, TimeoutError, serial.SerialException) as exc:
            config.update(complete=False, error=repr(exc))
            print("Interrupted", repr(exc))
        finally:
            (folder / "config.json").write_text(json.dumps(config, indent=2))

    print("\n", folder)
    analyze(folder, args.test)


if __name__ == "__main__":
    main()