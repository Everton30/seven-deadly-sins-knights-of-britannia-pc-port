"""Which system imports of Knights of Britannia the port answers, without running the game.

The probe binds an import (NID#library) in this order: runtime_resolve (C tables that match the
NID, or the symbol name from import_names.inc), then a native export of a linked module, then the
GPU library (shadPS4 LIB_FUNCTION registrations, matched by NID). An import none of them answers
stops the game at its first call ("STOP: first unsupported PS4 import").

This reads the same sources: every {"name",function} / {"NID#library",function} pair and every
strcmp literal in src/*.c, the import_names.inc lines and the LIB_FUNCTION NIDs of the libraries
gpu/shim/tlggpu.cpp registers. It prints the imports nothing answers, by module.

Usage: python3 scripts/kob_coverage.py <game folder> [--json out.json]
"""
import argparse
import json
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from kob_names import system_imports  # noqa: E402

GPU_LIBRARIES = ('gnmdriver', 'videoout', 'avplayer', 'kernel')  # tlggpu.cpp RegisterLib/RegisterEventQueue
DATA_IMPORTS = {'f7uOxY9mM1U#libkernel', 'ZT4ODD2Ts9o#libSceLibcInternal', 'djxxOmW6-aw#libkernel'}


def host_tables(port):
    names, nids = set(), set()
    pair = re.compile(r'\{\s*"([^"]+)"\s*,\s*\(?\s*(?:void\s*\*\s*\)\s*)?&?[A-Za-z_]\w*\s*\}')
    literal = re.compile(r'strcmp\(\s*\w+\s*,\s*"([^"]+)"\s*\)')
    for path in sorted((port / 'src').glob('*.c')):
        text = path.read_text(errors='replace')
        for value in pair.findall(text) + literal.findall(text):
            (nids if '#' in value else names).add(value)
    inc = dict(re.findall(r'\{"([^"]+)","([^"]+)"\}', (port / 'src' / 'import_names.inc').read_text()))
    gpu = set()
    root = port / 'gpu' / 'shadps4' / 'core' / 'libraries'
    for lib in GPU_LIBRARIES:
        for path in (root / lib).rglob('*.cpp'):
            gpu.update(re.findall(r'LIB_FUNCTION\(\s*"([A-Za-z0-9+\-]{11})"', path.read_text(errors='replace')))
    return names, nids, inc, gpu


def main():
    port = Path(__file__).resolve().parent.parent
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('game', type=Path)
    p.add_argument('--json', type=Path)
    a = p.parse_args()
    names, nids, inc, gpu = host_tables(port)
    imports = system_imports(a.game)
    missing = {}
    how = {'runtime (NID)': 0, 'runtime (name)': 0, 'GPU': 0, 'data': 0}
    for key, users in sorted(imports.items()):
        if key in nids:
            how['runtime (NID)'] += 1
        elif inc.get(key) in names:
            how['runtime (name)'] += 1
        elif key.split('#')[0] in gpu:
            how['GPU'] += 1
        elif key in DATA_IMPORTS:
            how['data'] += 1
        else:
            missing[key] = dict(name=inc.get(key, '?'), modules=sorted(users))
    print(f'System imports: {len(imports)}; answered: ' + ', '.join(f'{k} {v}' for k, v in how.items()) +
          f'; missing: {len(missing)}')
    for key, m in missing.items():
        print(f'  MISSING {key} {m["name"]} ({", ".join(m["modules"])})')
    if a.json:
        a.json.write_text(json.dumps(dict(answered=how, missing=missing), indent=1) + '\n')
    sys.exit(1 if missing else 0)


if __name__ == '__main__':
    main()
