"""Build the firmware modules against the desktop Pico stubs."""
import os
from pathlib import Path
import re
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def source_group(name):
    text = (ROOT / 'cmake/sources.cmake').read_text()
    groups = dict(re.findall(r'set\((SPORTS_\w+)\s+([^)]*)\)', text))

    def expand(group, parents=()):
        if group in parents:
            raise ValueError(f'Circular source group: {group}')
        if group not in groups:
            raise ValueError(f'Missing CMake source group: {group}')
        sources = []
        for token in shlex.split(groups[group], comments=True):
            reference = re.fullmatch(r'\$\{(SPORTS_\w+)\}', token)
            if reference:
                sources.extend(expand(reference[1], parents + (group,)))
            else:
                path = ROOT / token
                if not path.is_file():
                    raise ValueError(f'Missing source file: {token}')
                sources.append(path)
        return sources

    return expand(name)


def build_game(output, wireless=False):
    output.parent.mkdir(parents=True, exist_ok=True)
    sources = []
    for group in ('SPORTS_MODEL_SOURCES', 'SPORTS_APP_SOURCES', 'SPORTS_VIEW_SOURCES'):
        sources.extend(source_group(group))
    extra = ['src/wireless/wire.c', 'tests/wireless_native.c'] if wireless else ['tests/bowling_native.c']
    sources.extend(ROOT / name for name in extra)
    subprocess.run([
        os.environ.get('CC', 'cc'), '-shared', '-fPIC', '-O2',
        '-I' + str(ROOT / 'tests/stubs'), '-I' + str(ROOT / 'src'),
        *(str(source) for source in sources), '-lm', '-o', str(output),
    ], check=True)
