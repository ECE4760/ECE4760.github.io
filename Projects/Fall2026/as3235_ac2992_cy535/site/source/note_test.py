# Generated with ChatGPT for DrumPad. See Section 4.8.
"""Check the ADC mapping and pitch lookup table against final_project.c."""
from pathlib import Path
import re
from math import log2
from collections import Counter

firmware = Path(__file__).with_name("final_project.c").read_text()
table = re.search(r"note_steps\[NUM_NOTES\] = \{([^}]+)", firmware)[1]
steps = [int(value) for value in table.split(",")]
assert len(steps) == 13
counts = Counter((4095 - adc) * 13 // 4096 for adc in range(4096))
assert set(counts) == set(range(13))
for index, step in enumerate(steps):
    error = 1200 * log2(step / 4096) - 100 * (index + 3)
    print(index, counts[index], round(error, 4))
