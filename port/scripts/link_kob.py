"""Link The Seven Deadly Sins: Knights of Britannia (CUSA08054) into one probe image (G3PROBE6).

The eboot's own dependencies start at boot (libc, Fios2, mono-ps4, MonoAssembliesPS4); the
plugins Mono opens for [DllImport] and libSceNpToolkit2 (which UnityNpToolkit2 needs) start at
their first sceKernelLoadStartModule (scripts/kob_modules.py). Runs after prepare.py and
link_libc.py, like link_modules.py, and writes out/boot-linked.bin and out/link.json.

Usage: python3 scripts/link_kob.py <game folder> [--out out]
"""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from kob_modules import ALL_MODULES, LAZY_MODULES  # noqa: E402
from link_modules import link  # noqa: E402


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('game', type=Path)
    p.add_argument('--out', type=Path, default=Path(__file__).resolve().parent.parent / 'out')
    a = p.parse_args()
    missing = [name for name in ALL_MODULES if not (a.game / name).is_file()]
    if missing:
        sys.exit('Missing modules in the dump: ' + ', '.join(missing) +
                 ' (dump the whole game folder, sce_module and Media included).')
    link(a.game, a.out, ALL_MODULES, LAZY_MODULES, 6)


if __name__ == '__main__':
    main()
