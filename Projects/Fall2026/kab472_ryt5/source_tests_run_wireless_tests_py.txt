"""Run hardware-free wireless/input and VGA sync checks with Python and a C compiler."""
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
library = ROOT / "build_wireless/wireless_native.dll"
library.parent.mkdir(exist_ok=True)
from native_build import build_game
build_game(library,wireless=True)
for test in ("test_wireless.py", "test_vga_sync.py"):
    subprocess.run([sys.executable, str(ROOT / "tests" / test)], check=True)
