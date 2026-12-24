"""Knights of Britannia (Linux, Steam Deck): the game's image, made from the player's own dump.

usage: python3 -I -B prep/kob_prepare.py <CUSA08054 folder> <data folder>

A package without game files (packaging/linux/package_kob.sh with KOB_NO_DATA=1) has this file and
the port's own scripts in prep/; bin/kob-launcher runs it the first time, with the system's Python
(standard library only). It does what package_kob.sh does where the port is built: prepare.py,
link_kob.py, content_profile.py and patches.py make boot-linked.bin, content.bin and patches.bin,
the same files on every machine; then the size of the eboot.bin they were made from and the menu's
icon, the dump's icon0.png. The data folder appears whole, at the end: a run cut short leaves
none."""
import contextlib
import os
import runpy
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def run(script, *arguments):
    """One of the port's scripts, as `python3 script arguments` would run it."""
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


def main():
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
        none = work / 'none'
        run('patches.py', '--out', work, '--extra', '', '--game-dir', game, '--patches-dir', none,
            '--patches-config', work / 'none.json')
        # CPUs without SSE4A (Intel's; the Steam Deck's has it) need the ISA table, and that needs
        # the iced-x86 module.
        with contextlib.suppress(ImportError):
            import iced_x86  # noqa: F401
            run('isa_rewrite.py', work / 'boot-linked.bin', '--out', work)
        (work / 'eboot_size.txt').write_text(f'{(game / "eboot.bin").stat().st_size}\n')
        icon = game / 'sce_sys' / 'icon0.png'
        if icon.is_file():
            shutil.copyfile(icon, work / 'icon.png')
        kept = {'boot-linked.bin', 'content.bin', 'patches.bin', 'isa-rewrite.bin', 'eboot_size.txt', 'icon.png'}
        for path in list(work.iterdir()):
            if path.name not in kept:
                shutil.rmtree(path) if path.is_dir() else path.unlink()
        for name in ('boot-linked.bin', 'content.bin', 'patches.bin'):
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
