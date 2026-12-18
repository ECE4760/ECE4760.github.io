"""Build both desktop adapters and run the complete regression suite."""
from pathlib import Path
import subprocess
import sys

from native_build import build_game


def main():
    root = Path(__file__).resolve().parents[1]
    build_game(root / 'build/bowling_native.dll')
    build_game(root / 'build_wireless/wireless_native.dll', wireless=True)
    subprocess.run([
        sys.executable, '-m', 'unittest', 'discover', '-s', str(root / 'tests'),
    ], cwd=root, check=True)


if __name__ == '__main__':
    main()
