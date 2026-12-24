#!/usr/bin/env bash
# "Instalar.sh": puts Knights of Britannia in the applications menu, pointing at this folder, and,
# the first time on a Steam Deck, in Steam's library (steamos-add-to-steam, SteamOS's own command
# for "Add to Steam"). --remove takes the menu entry out again. Run it again after moving the
# folder. packaging/linux/package_kob.sh puts it in the package.
self=$(readlink -f -- "${BASH_SOURCE[0]}") || exit 1
here=$(cd -- "$(dirname -- "$self")" && pwd -P) || exit 1
author=Everton1989
title='The Seven Deadly Sins: Knights of Britannia'
name="$title - $author"
apps=${XDG_DATA_HOME:-$HOME/.local/share}/applications
entry=$apps/knights-of-britannia-pc.desktop

say() {  # a dialog when a desktop can show one (kdialog on SteamOS/KDE, zenity), and the terminal
    printf '%s\n' "$1"
    if command -v kdialog >/dev/null 2>&1; then
        kdialog --title "$name" --msgbox "$1" >/dev/null 2>&1
    elif command -v zenity >/dev/null 2>&1; then
        zenity --info --title="$name" --text="$1" >/dev/null 2>&1
    elif command -v notify-send >/dev/null 2>&1; then
        notify-send "$name" "$1" >/dev/null 2>&1
    fi
}

if [[ ${1:-} == --remove ]]; then
    rm -f -- "$entry"
    say "Knights of Britannia saiu do menu de aplicativos. Na Steam, remova o atalho pela própria biblioteca."
    exit 0
fi
launcher="$here/Knights of Britannia - $author.sh"
if [[ ! -f $launcher || ! -f $here/bin/kob-launcher || ! -f $here/bin/tlg-probe ]]; then
    say "Esta não é a pasta do jogo inteira: falta \"Knights of Britannia - $author.sh\", bin/kob-launcher ou bin/tlg-probe. Extraia o pacote de novo."
    exit 1
fi
# A copy through a FAT/exFAT drive or a file manager may drop the execute bits.
chmod +x -- "$launcher" "$self" "$here/bin/kob-launcher" "$here/bin/tlg-probe" 2>/dev/null
[[ -f $here/bin/tlg-gpu-capabilities ]] && chmod +x -- "$here/bin/tlg-gpu-capabilities" 2>/dev/null

# The game: game_dir.txt's first line that is no comment, else the launcher's usual places.
game=
if [[ -f $here/game_dir.txt ]]; then
    game=$(sed -n '/^[[:space:]]*\(#\|$\)/!{s/[[:space:]]*$//;p;q}' "$here/game_dir.txt")
fi
for folder in "$game" "$here/../CUSA08054" "$here/CUSA08054" "$HOME"/{,Games/,Jogos/,Downloads/,Desktop/,Documents/}CUSA08054 \
              /run/media/*/CUSA08054 /run/media/*/*/CUSA08054 /run/media/*/*/*/CUSA08054; do
    if [[ -n $folder && -f $folder/eboot.bin ]]; then
        game=$(cd -- "$folder" && pwd -P)
        break
    fi
    game=
done
# The menu's icon: the package's, else the dump's own.
icon=$here/data/icon.png
if [[ ! -f $icon && -n $game && -f $game/sce_sys/icon0.png ]]; then icon=$game/sce_sys/icon0.png; fi

# freedesktop.org's Desktop Entry spec: in a quoted Exec argument \ " ` $ take a backslash and % is
# written %%; then, as in any value of the file, every backslash is doubled.
entry_value() { printf '%s' "${1//\\/\\\\}"; }
exec_quote() {
    local value=$1
    value=${value//\\/\\\\}; value=${value//\"/\\\"}; value=${value//\`/\\\`}; value=${value//\$/\\\$}
    entry_value "\"${value//%/%%}\""
}
known=
[[ -f $entry ]] && known=1
mkdir -p -- "$apps"
{
    echo '[Desktop Entry]'
    echo 'Type=Application'
    echo "Name=$name"
    echo "Comment=Port nativo para PC (ps4_core) por $author"
    echo "Exec=$(exec_quote "$launcher")"
    echo "Path=$(entry_value "$here")"
    if [[ -f $icon ]]; then echo "Icon=$(entry_value "$icon")"; fi
    echo 'Terminal=false'
    echo 'Categories=Game;'
    echo 'StartupWMClass=knights-of-britannia-pc'
} > "$entry"
chmod +x -- "$entry" 2>/dev/null
command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$apps" >/dev/null 2>&1

# Steam: only the first time (a second one would leave two shortcuts; the first keeps working).
steam=
if [[ -z $known ]] && command -v steamos-add-to-steam >/dev/null 2>&1; then
    if steamos-add-to-steam "$entry" >/dev/null 2>&1; then steam=1; fi
fi
by_hand="1. Abra a Steam aqui no Modo Desktop.
2. Clique em \"Adicionar jogo\" (canto inferior esquerdo) → \"Adicionar um jogo não Steam\".
3. Marque \"$name\" e clique em \"Adicionar selecionado(s)\"."
if [[ -n $steam ]]; then
    how="Ele também foi enviado para a Steam. No Modo de Jogo: Biblioteca → Não Steam.

Se não aparecer lá, adicione à mão:
$by_hand"
elif [[ -n $known ]]; then
    how="O atalho que você já tinha na Steam continua valendo. Se não tiver um:
$by_hand"
else
    how="Para jogar no Modo de Jogo:
$by_hand
4. Volte ao Modo de Jogo: Biblioteca → Não Steam."
fi
game_note=
if [[ -z $game ]]; then
    game_note="

Atenção: a pasta CUSA08054 (o jogo) ainda não foi encontrada. Copie-a para:
$(dirname -- "$here")/CUSA08054
ou escolha onde ela está em \"Escolher...\", no launcher."
fi
say "Pronto! \"$name\" está no menu de aplicativos.

$how$game_note"
