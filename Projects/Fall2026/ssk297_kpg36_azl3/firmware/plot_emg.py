"""Plot and log the Pico's binary EMG, IMU and PPG stream."""

import argparse
from collections import deque
import csv
from datetime import datetime
import math
from pathlib import Path
from queue import Empty, SimpleQueue
import struct
import sys
from threading import Event, Thread
from time import monotonic

DEFAULT_BAUD = 460800
EMG_STATE_SHIFT = 26
EMG_HAS_STATE = 1 << 29
FRAME_HEADER = struct.Struct("<BQ")
PAYLOADS = {
    ord("E"): ("EMG", struct.Struct("<I")),
    ord("I"): ("IMU", struct.Struct("<6i")),
    ord("P"): ("PPG", struct.Struct("<2I")),
    ord("D"): ("dropped", struct.Struct("<I")),
    ord("S"): ("status", struct.Struct("<B")),
}
STATUS_MESSAGES = {
    1: "PPG driver buffer overflow. Samples were lost.",
    2: "MAX30102 initialization failed.",
    3: "Could not start the EMG sampling timer.",
}
CSV_HEADER = (
    "type", "time_us", "raw", "signal", "ppg_red", "ppg_ir",
    "accel_x", "accel_y", "accel_z", "gyro_x", "gyro_y", "gyro_z",
    "fatigue", "exercise", "state",
)


def decode_frame(encoded):
    """Decode one zero-delimited COBS frame without its delimiter."""
    frame = bytearray()
    offset = 0
    while offset < len(encoded):
        end = offset + encoded[offset]
        if end <= offset or end > len(encoded):
            return None
        frame.extend(encoded[offset + 1:end])
        if end < len(encoded) and encoded[offset] != 255:
            frame.append(0)
        offset = end

    if len(frame) < FRAME_HEADER.size:
        return None
    tag, timestamp_us = FRAME_HEADER.unpack_from(frame)
    if tag not in PAYLOADS:
        return None
    kind, payload = PAYLOADS[tag]
    if len(frame) != FRAME_HEADER.size + payload.size:
        return None

    values = payload.unpack_from(frame, FRAME_HEADER.size)
    if kind == "EMG":
        packed, = values
        state = (packed >> EMG_STATE_SHIFT) & 7
        has_state = bool(packed & EMG_HAS_STATE)
        if packed >> 30 or state > 5 or (state and not has_state):
            return None
        # Preserve the legacy button columns. Current firmware leaves both bits clear.
        values = (packed & 4095, (packed >> 12) & 4095,
                  (packed >> 24) & 1, (packed >> 25) & 1,
                  state if has_state else None)
    elif kind == "IMU":
        values = tuple(value / 65536 for value in values)
    elif kind == "PPG" and max(values) >= 2**18:
        return None
    return kind, (timestamp_us, *values)


def read_stream(connection, csv_file, batches, stop):
    """Drain serial and log every valid sample independently of plotting."""
    try:
        with open(csv_file, "w", newline="") as log:
            writer = csv.writer(log)
            writer.writerow(CSV_HEADER)
            pending = b""
            next_flush = monotonic() + 1

            while not stop.is_set():
                chunk = connection.read(max(1, min(connection.in_waiting, 16384)))
                if not chunk:
                    continue

                frames = (pending + chunk).split(b"\0")
                pending = frames.pop()
                if len(pending) > 35:
                    pending = b""
                batch = []
                for frame in frames:
                    if not frame:
                        continue
                    record = decode_frame(frame)
                    if record is None:
                        print("Discarded an invalid serial frame.", file=sys.stderr)
                        continue
                    kind, sample = record
                    timestamp, *values = sample
                    if kind == "dropped":
                        print(f"EMG queue overflow. Lost {values[0]} samples.", file=sys.stderr)
                        continue
                    if kind == "status":
                        print(STATUS_MESSAGES.get(values[0], "Unknown firmware status."),
                              file=sys.stderr)
                        if values[0] == 1:
                            batch.append(record)
                        continue

                    row = [kind, timestamp, *([None] * (len(CSV_HEADER) - 2))]
                    if kind == "EMG":
                        row[2:4], row[12:15] = values[:2], values[2:]
                    elif kind == "PPG":
                        row[4:6] = values
                    else:
                        row[6:12] = values
                    writer.writerow(row)
                    batch.append(record)
                if batch:
                    batches.put(batch)
                now = monotonic()
                if now >= next_flush:
                    log.flush()
                    next_flush = now + 1
    except OSError as error:
        batches.put(error)


def spectrum(samples, period_us, columns, np, *, uniform_samples=False):
    """Calculate a single-sided amplitude spectrum of the latest samples."""
    data = np.asarray(samples, dtype=float)
    times = data[:, 0] - data[-1, 0]
    # Use the latest uninterrupted segment. Resample small timing variations
    # onto a uniform grid before taking the FFT.
    gaps = np.flatnonzero(np.diff(times) > 1.8 * period_us)
    if gaps.size:
        start = gaps[-1] + 1
        times, data = times[start:], data[start:]
    count = len(data) if uniform_samples else int(-times[0] / period_us) + 1
    if count < 8:
        return None

    grid = np.arange(1 - count, 1) * period_us
    window = np.hanning(count)
    frequencies = np.fft.rfftfreq(count, period_us / 1_000_000)
    amplitudes = []
    for column in columns:
        values = data[:, column] if uniform_samples else np.interp(grid, times, data[:, column])
        amplitude = 2 * np.abs(np.fft.rfft((values - values.mean()) * window)) / window.sum()
        amplitude[0] /= 2
        if count % 2 == 0:
            amplitude[-1] /= 2
        amplitudes.append(amplitude)
    return frequencies, amplitudes


def plot_stream(connection, window_seconds, csv_file):
    import matplotlib.pyplot as plt
    import numpy as np

    groups = (
        ("EMG", (1,), ("Raw EMG",), "ADC counts", ("tab:blue",), 750),
        ("EMG", (2,), ("Signal EMG",), "ADC counts", ("tab:orange",), 750),
        ("PPG", (1,), ("Red PPG",), "counts", ("tab:red",), 10000),
        ("PPG", (2,), ("IR PPG",), "counts", ("tab:purple",), 10000),
        ("IMU", (1, 2, 3), ("X", "Y", "Z"), "g", ("C0", "C1", "C2"), 10000),
        ("IMU", (4, 5, 6), ("X", "Y", "Z"), "deg/s", ("C0", "C1", "C2"), 10000),
    )
    titles = ("Raw EMG", "Signal EMG", "Red PPG", "IR PPG", "Acceleration", "Gyroscope")
    # Fixed amplitude limits in each signal's units, based on recent recordings.
    fft_amplitude_limits = (100, 100, 100, 100, 0.6, 75)
    fig, axes = plt.subplots(len(groups), 2, figsize=(13, 10),
                             layout="constrained")
    fig.suptitle("Live EMG, PPG and IMU")
    status = fig.text(0.98, 0.98, "State: –   Fatigue button: –   Exercise flag: –",
                      ha="right", va="top")
    axes[0, 0].set_title("Time domain")
    axes[0, 1].set_title("FFT amplitude")
    axes[-1, 0].set_xlabel("Time relative to latest sample (s)")
    axes[-1, 1].set_xlabel("Frequency (Hz)")
    # Each spectrum has its own frequency range, based on its sampling rate.
    # Share only the time-domain axes.
    time_lines, fft_lines = [], []
    for title, group, (time_axis, fft_axis), fft_limit in zip(
        titles, groups, axes, fft_amplitude_limits
    ):
        kind, _, labels, unit, colors, period_us = group
        time_axis.set_ylabel(f"{title}\n({unit})")
        fft_axis.set_ylabel(unit)
        if time_axis is not axes[0, 0]:
            time_axis.sharex(axes[0, 0])
        time_axis.tick_params(labelbottom=time_axis is axes[-1, 0])
        time_axis.set_xlim(-window_seconds, 0)
        if kind == "EMG":
            time_axis.set_ylim(0, 4095)
        fft_axis.set_xlim(0, 500_000 / period_us)
        fft_axis.set_ylim(0, fft_limit)
        time_axis.grid(alpha=0.35)
        fft_axis.grid(alpha=0.35)
        time_lines.append([time_axis.plot([], [], color=color, label=label)[0]
                           for color, label in zip(colors, labels)])
        fft_lines.append([fft_axis.plot([], [], color=color)[0] for color in colors])
        if len(labels) > 1:
            time_axis.legend(loc="upper left", ncols=3)

    samples = {kind: deque() for kind in ("EMG", "PPG", "IMU")}
    batches = SimpleQueue()
    stop = Event()
    reader = Thread(target=read_stream, args=(connection, csv_file, batches, stop))
    window_us = window_seconds * 1_000_000
    error = None

    def update_time():
        nonlocal error
        latest_emg = None
        changed = False
        while True:
            try:
                batch = batches.get_nowait()
            except Empty:
                break
            if isinstance(batch, OSError):
                error = batch
                plt.close(fig)
                return

            for kind, sample in batch:
                if kind == "status":
                    samples["PPG"].clear()
                    changed = True
                    continue
                history = samples[kind]
                if history and sample[0] < history[-1][0]:
                    history.clear()
                history.append(sample)
                if kind == "EMG":
                    latest_emg = sample
                changed = True

        if not changed:
            return
        if latest_emg is not None:
            state_text = "–" if latest_emg[5] is None else str(latest_emg[5])
            status.set_text(f"State: {state_text}   Fatigue button: {latest_emg[3]}   Exercise flag: {latest_emg[4]}")

        latest = max((history[-1][0] for history in samples.values() if history), default=0)
        for history in samples.values():
            while history and history[0][0] < latest - window_us:
                history.popleft()

        for group, lines, (time_axis, _) in zip(groups, time_lines, axes):
            kind, columns, *_ = group
            history = samples[kind]
            times = [(sample[0] - latest) / 1_000_000 for sample in history]
            for column, line in zip(columns, lines):
                line.set_data(times, [sample[column] for sample in history])
            if history:
                time_axis.relim()
                time_axis.autoscale_view(scalex=False)
        fig.canvas.draw_idle()

    def update_fft():
        for group, lines in zip(groups, fft_lines):
            kind, columns, _, _, _, period_us = group
            history = samples[kind]
            result = (spectrum(history, period_us, columns, np, uniform_samples=kind == "PPG")
                      if history else None)
            if result is None:
                for line in lines:
                    line.set_data([], [])
                continue
            frequencies, amplitudes = result
            for line, amplitude in zip(lines, amplitudes):
                line.set_data(frequencies, amplitude)
        fig.canvas.draw_idle()

    time_timer = fig.canvas.new_timer(interval=50)
    time_timer.add_callback(update_time)
    fft_timer = fig.canvas.new_timer(interval=1000)
    fft_timer.add_callback(update_fft)
    reader.start()
    time_timer.start()
    fft_timer.start()
    try:
        plt.show()
    finally:
        time_timer.stop()
        fft_timer.stop()
        stop.set()
        reader.join()
    if error is not None:
        raise error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Pico serial port, for example COM5")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUD)
    parser.add_argument("--window", type=float, default=5.0,
                        help="seconds to display and use for the FFT")
    args = parser.parse_args()
    if not math.isfinite(args.window) or args.window <= 0:
        parser.error("--window must be a positive number")
    if args.baud <= 0:
        parser.error("--baud must be positive")

    import serial

    try:
        directory = Path(__file__).resolve().parent / "collected_data"
        directory.mkdir(exist_ok=True)
        filename = directory / f"emg_data_{datetime.now():%Y%m%d_%H%M%S}.csv"
        with serial.Serial(args.port, args.baud, timeout=0.05) as connection:
            print(f"Saving sensor data to {filename}")
            plot_stream(connection, args.window, filename)
    except OSError as error:
        parser.exit(1, f"Logging error on {args.port}: {error}\n")


if __name__ == "__main__":
    main()
