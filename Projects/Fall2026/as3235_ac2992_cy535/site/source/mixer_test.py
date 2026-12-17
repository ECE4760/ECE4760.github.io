# Generated with ChatGPT for DrumPad. See Section 4.8.
"""Offline test of simultaneous drum playback. Run with Python 3."""
from pathlib import Path
from itertools import zip_longest

drums = []
for name in 'kick snare closed_hat open_hat clap low_tom high_tom crash'.split():
    header = Path(__file__).with_name(name + '.h').read_text()
    values = header.split('{', 1)[1].split('}', 1)[0]
    drums.append([int(value) - 2048 for value in values.split(',') if value.strip()])

mix = [sum(frame) for frame in zip_longest(*drums, fillvalue=0)]
for volume in (2, 4):
    output = [2048 + int(value * volume / 8) for value in mix]
    clipped = sum(value < 0 or value > 4095 for value in output)
    print(volume, min(output), max(output), clipped)
