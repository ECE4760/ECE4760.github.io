"""Live monitor for Pico benchmark firmware. Run python vis_bench.py COM9."""
from collections import deque
from datetime import datetime
from pathlib import Path
import struct
import sys
import time

import numpy as np

HEADER = struct.Struct("<9If4I")
STATUS = struct.Struct("<8Ii90I")
SIZES = {b"PAF1": 828, b"PST1": 400}
FS, N = 16000, 128
WINDOW = FS // 2
HISTORY = 625


def records(buf):
    while len(buf) >= 4:
        size = SIZES.get(bytes(buf[:4]))
        if size is None:
            del buf[0]
        elif len(buf) < size:
            return
        elif buf[size-4:size] != b"END!":
            del buf[0]
        else:
            record = bytes(buf[:size])
            del buf[:size]
            yield record


class Monitor:
    def __init__(self):
        self.frames = deque(maxlen=63)
        self.history = deque([np.nan] * HISTORY, maxlen=HISTORY)
        self.status_time = self.rx_time = self.audio_time = -float("inf")
        self.rx = self.capture = self.enabled = self.erle = None
        self.role = "Pico"
        self.peer = False
        self.lost = self.missed = self.ring = self.aec_us = 0
        self.blank = np.full((3, N), np.nan)

    def accept(self, record, now):
        if record.startswith(b"PST1"):
            s = STATUS.unpack_from(record)
            self.role = "AP" if s[2] else "STA"
            self.peer = bool(s[3])
            if not self.peer:
                self.rx_time = -float("inf")
            elif self.rx is not None and s[12] > self.rx:
                self.rx_time = now
            self.status_time = now
            self.rx, self.lost, self.missed = s[12], s[13], s[16]
            return

        h = HEADER.unpack_from(record)
        capture, self.aec_us, enabled, valid, reset = h[1:6]
        self.ring = h[13]
        gap = 0 if self.capture is None else (capture - self.capture - 1) & 0xffffffff
        if gap:
            self.frames.extend([self.blank] * min(gap, 63))
            self.history.extend([np.nan] * min(gap, HISTORY))
        if gap or reset or self.enabled != enabled:
            self.erle = None
        self.capture, self.enabled, self.audio_time = capture, enabled, now
        audio = np.frombuffer(record, dtype="<i2", count=384, offset=HEADER.size)
        audio = audio.reshape(3, N).astype(float)
        self.frames.append(audio)
        far, near, out = np.mean(audio * audio, axis=1)
        if valid and far > 2500:
            db = 10 * np.log10((near + 1) / (out + 1))
            self.erle = db if self.erle is None else 0.85 * self.erle + 0.15 * db
        else:
            self.erle = None
        self.history.append(self.erle if self.erle is not None else np.nan)

    def state(self, now):
        if now - self.status_time > 1:
            return "Waiting for USB telemetry"
        if not self.peer:
            return "Searching for peer"
        if now - self.rx_time > 0.8:
            return "Waiting for incoming audio"
        if now - self.audio_time > 0.8:
            return "Waiting for local frames"
        return "Streaming"


def main():
    import serial
    import pyqtgraph as pg
    from pyqtgraph.Qt import QtCore, QtWidgets

    port = sys.argv[1] if len(sys.argv) > 1 else "COM9"
    app = QtWidgets.QApplication([sys.argv[0]])
    try:
        ser = serial.Serial(port, 115200, timeout=0)
        ser.reset_input_buffer()
    except (serial.SerialException, OSError) as exc:
        QtWidgets.QMessageBox.critical(None, "Cannot open " + port,
            f"{exc}\nClose benchmark.py or any other serial monitor and check the port.")
        return 1

    model = Monitor()
    buf = bytearray()
    win = QtWidgets.QWidget()
    win.setWindowTitle(f"Pico speakerphone | Live monitor | {port}")
    win.resize(1250, 860)
    win.setStyleSheet("""
        QWidget {background:#0e141d; color:#e2e8f0; font:14px 'Segoe UI';}
        QLabel {padding:5px; font-weight:600;}
        QPushButton,QComboBox {background:#1e2d40; padding:7px; border-radius:4px;}
        QPushButton:hover {background:#304660;}
    """)
    layout = QtWidgets.QVBoxLayout(win)
    bar = QtWidgets.QHBoxLayout()
    layout.addLayout(bar)
    link, mode, reduction, runtime = [QtWidgets.QLabel() for _ in range(4)]
    for label in (link, mode, reduction, runtime):
        bar.addWidget(label)
    bar.addStretch()
    scale = QtWidgets.QComboBox()
    for limit in (500, 1000, 2000, 4000, 6000, 12000, 32768):
        scale.addItem(f"PCM ±{limit}", limit)
    scale.setCurrentIndex(3)
    bar.addWidget(scale)
    button = QtWidgets.QPushButton("Save PNG  (S)")
    button.setShortcut("S")
    bar.addWidget(button)
    graph = pg.GraphicsLayoutWidget()
    graph.setBackground("#0e141d")
    layout.addWidget(graph, 1)
    detail = QtWidgets.QLabel()
    layout.addWidget(detail)
    plots, curves = [], []
    names = ("Speaker reference", "Microphone before AEC", "Transmitted audio",
             "Echo return loss enhancement")
    colors = ("#59b5ff", "#ff827b", "#56db95", "#be94ff")
    for i, (name, color) in enumerate(zip(names, colors)):
        plot = graph.addPlot(row=i, col=0)
        plot.setTitle(name, color=color, size="12pt")
        plot.setLabel("left", "PCM" if i < 3 else "dB")
        plot.setXRange(-0.5 if i < 3 else -5, 0, padding=0)
        plot.showGrid(x=True, y=True, alpha=0.18)
        plot.setMouseEnabled(x=False, y=False)
        if i >= 2:
            plot.setLabel("bottom", "Time", units="s")
        plots.append(plot)
        curves.append(plot.plot(pen=pg.mkPen(color, width=1.3), connect="finite"))
    plots[3].setYRange(-5, 35, padding=0)

    def set_scale(*args):
        limit = scale.currentData()
        for plot in plots[:3]:
            plot.setYRange(-limit, limit, padding=0)

    scale.currentIndexChanged.connect(set_scale)
    set_scale()
    time_axis = np.arange(1-WINDOW, 1) / FS
    erle_axis = np.arange(1-HISTORY, 1) * N / FS

    def save_png(*args):
        state = {0:"OFF", 1:"ON"}.get(model.enabled, "unknown")
        path = Path("screenshots") / f"{datetime.now():%Y%m%d_%H%M%S_%f}_{model.role}_AEC_{state}.png"
        try:
            path.parent.mkdir(exist_ok=True)
            if not win.grab().save(str(path), "PNG"):
                raise OSError("PNG export failed")
            print("Saved", path.resolve(), flush=True)
            win.setWindowTitle(f"Saved {path.name} | {port}")
        except OSError as exc:
            QtWidgets.QMessageBox.warning(win, "Screenshot error", str(exc))

    button.clicked.connect(save_png)
    timer = QtCore.QTimer(win)

    def refresh():
        now = time.monotonic()
        try:
            buf.extend(ser.read(min(65536, ser.in_waiting)))
        except (serial.SerialException, OSError) as exc:
            timer.stop()
            ser.close()
            link.setText("USB disconnected")
            link.setStyleSheet("color:#ff827b")
            detail.setText(str(exc))
            return
        for record in records(buf):
            model.accept(record, now)
        state = model.state(now)
        live = state == "Streaming"
        link.setText(f"{port}  ·  {model.role}  ·  {state}")
        link.setStyleSheet("color:#56db95" if live else "color:#ffbe62")
        fresh = now - model.audio_time < 0.8
        mode.setText(("AEC ON" if model.enabled else "AEC OFF") if fresh else "AEC —")
        mode.setStyleSheet("color:#56db95" if fresh and model.enabled else "color:#ffbe62")
        reduction.setText(f"ERLE  {model.erle:.1f} dB" if live and model.erle is not None else "ERLE  —")
        runtime.setText(f"Core 1  {model.aec_us} / 8000 µs" if fresh else "Core 1  —")
        detail.setText(f"RX total  {model.rx}     ·     Lost  {model.lost}     ·     "
                       f"MicMiss  {model.missed}     ·     Ring  {model.ring} frames"
                       if model.rx is not None else "Waiting for benchmark firmware…")
        if fresh and model.frames:
            samples = np.concatenate(model.frames, axis=1)[:, -WINDOW:]
            for curve, values in zip(curves, samples):
                curve.setData(time_axis[-len(values):], values)
            curves[3].setData(erle_axis, np.asarray(model.history))
        else:
            for curve in curves:
                curve.clear()

    timer.timeout.connect(refresh)
    timer.start(33)
    win.show()
    try:
        return app.exec() if hasattr(app, "exec") else app.exec_()
    finally:
        timer.stop()
        ser.close()


if __name__ == "__main__":
    sys.exit(main())
