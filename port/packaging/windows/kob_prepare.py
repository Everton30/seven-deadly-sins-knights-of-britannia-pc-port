"""Knights of Britannia (Windows): the game's image, made from the player's own dump.

usage: kob_prepare.exe <CUSA08054 folder> <data folder>

The package without game files (packaging/windows/package_kob_publico.sh) has this program, frozen
with PyInstaller, and the port's own scripts next to it in prep\\; the launcher runs it. It does what
run.py does before the game starts, then keeps only what the launcher needs. The data folder
appears whole, at the end: a run cut short leaves the old one, or none."""
import os
import runpy
import shutil
import sys
from pathlib import Path

HERE = Path(sys.executable if getattr(sys, 'frozen', False) else __file__).resolve().parent
KEPT = ('boot-linked.bin', 'content.bin', 'patches.bin', 'isa-rewrite.bin', 'eboot_size.txt', 'window_icon.bmp')


def run(script, *arguments):
    """One of the port's scripts, as `python script arguments` would run it."""
    print(f'== {script}', flush=True)
    old = sys.argv
    sys.argv = [str(HERE / script), *map(str, arguments)]
    try:
        runpy.run_path(str(HERE / script), run_name='__main__')
    except SystemExit as end:
        if end.code not in (None, 0):
            raise RuntimeError(f'{script}: {end.code}') from None
    finally:
        sys.argv = old


def optional(script, *arguments):
    """The game starts without what this makes (run.py does the same)."""
    try:
        run(script, *arguments)
    except Exception as error:  # noqa: BLE001
        print(f'{script}: {error} (continuing without it)', flush=True)


def main():
    for stream in (sys.stdout, sys.stderr):
        if stream:
            stream.reconfigure(encoding='utf-8', errors='replace')
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    game, data = Path(sys.argv[1]), Path(sys.argv[2])
    if not (game / 'eboot.bin').is_file():
        sys.exit(f'No eboot.bin in {game}')
    sys.path.insert(0, str(HERE))
    work = data.with_name(data.name + '.new')
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        run('prepare.py', game, '--out', work)
        run('link_kob.py', game, '--out', work)
        run('content_profile.py', game, '--out', work, '--sku', 'full')
        run('patches.py', '--out', work, '--extra', '', '--game-dir', game, '--patches-dir', work / 'none',
            '--patches-config', work / 'none.json')
        optional('isa_rewrite.py', work / 'boot-linked.bin', '--out', work, '--red-zone')
        icon = game / 'sce_sys' / 'icon0.png'
        if icon.is_file():
            optional('kob_icons.py', icon, work / 'unused.ico', work / 'window_icon.bmp')
        (work / 'eboot_size.txt').write_text(f'{(game / "eboot.bin").stat().st_size}\n')
        for path in list(work.iterdir()):
            if path.name not in KEPT:
                shutil.rmtree(path) if path.is_dir() else path.unlink()
        for name in KEPT[:3]:
            if not (work / name).is_file():
                raise RuntimeError(f'{name} was not made')
        if data.exists():
            shutil.rmtree(data)
        os.replace(work, data)
    except BaseException:
        shutil.rmtree(work, ignore_errors=True)
        raise
    print(f'Ready: {data}')


if __name__ == '__main__':
    main()
