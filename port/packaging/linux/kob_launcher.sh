#!/usr/bin/env bash
# "Knights of Britannia - Everton1989.sh": opens the port's launcher on Linux and the Steam Deck
# (bin/kob-launcher: packaging/linux/kob_launcher.c, the same window as on Windows). The menu entry
# of "Instalar.sh" and the Steam shortcut point here, so a new version extracted over the folder
# keeps them. --play starts the game at once, without the window.
self=$(readlink -f -- "${BASH_SOURCE[0]}") || exit 1
here=$(cd -- "$(dirname -- "$self")" && pwd -P) || exit 1
cd -- "$here" || exit 1

# A message, in a dialog when a desktop can show one (kdialog on SteamOS/KDE, else zenity), run
# without this folder's libraries. Only for what stops the launcher itself from opening.
tell() {
    printf '%s\n' "$1" >&2
    if command -v kdialog >/dev/null 2>&1; then
        env -u LD_LIBRARY_PATH kdialog --title 'Knights of Britannia - Everton1989' --error "$1" >/dev/null 2>&1
    elif command -v zenity >/dev/null 2>&1; then
        env -u LD_LIBRARY_PATH zenity --error --title='Knights of Britannia - Everton1989' --text="$1" >/dev/null 2>&1
    fi
}

for need in bin/kob-launcher bin/tlg-probe bin/gpu/libtlggpu.so bin/lib/libSDL3.so.0; do
    if [[ ! -f $need ]]; then
        tell "Falta $need nesta pasta. Extraia o pacote de novo, inteiro."
        exit 1
    fi
done
# A copy through a FAT/exFAT drive or a file manager may drop the execute bits.
chmod +x bin/kob-launcher bin/tlg-probe 2>/dev/null

# Only this folder's libraries. Steam starts non-Steam games with its runtime's LD_LIBRARY_PATH,
# whose older copies of system libraries this build was not made for.
export LD_LIBRARY_PATH=$here/bin/lib
mkdir -p logs
if ! bin/kob-launcher --version >/dev/null 2>logs/abertura.txt; then
    tell "O launcher não abriu: $(head -c 600 logs/abertura.txt)

Este pacote precisa de um Linux com glibc 2.38 ou mais nova (SteamOS 3.7 ou mais novo) e não roda de um pendrive em exFAT ou NTFS: deixe a pasta no armazenamento interno ou num cartão SD formatado pelo Deck."
    exit 127
fi
rm -f logs/abertura.txt
exec bin/kob-launcher "$@"
