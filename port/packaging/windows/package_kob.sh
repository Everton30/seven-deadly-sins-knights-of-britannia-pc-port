#!/usr/bin/env bash
# Knights of Britannia: builds a folder that starts the game with a double click, with no Python
# or MSYS2 (packaging/windows/kob_launcher.c). Run it in the MSYS2 CLANG64 shell after
# `bash build.sh` and one start with run.py, which prepares the image from the dump in out/
# (boot-linked.bin, isa-rewrite.bin, content.bin, patches.bin).
#   bash packaging/windows/package_kob.sh <dump folder (CUSA08054)> [destination]
# The dump may also come from KOB_GAME_DIR. Destination: "Knights of Britannia PC" next to the
# dump folder, so the launcher also finds the dump as ..\CUSA08054.
# Running it again (after a new build) replaces bin\, data\ and the launcher; the saves (user\),
# tlg.ini and the logs stay. The folder holds code made from the player's dump and the game's
# icon: it is for that player's own use and must never be shared.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
# shellcheck source=../../msys2-env.sh
source ./msys2-env.sh
game=${1:-${KOB_GAME_DIR:-}}
if [[ -z $game ]]; then
    echo 'Usage: bash packaging/windows/package_kob.sh <CUSA08054 folder> [destination]' >&2
    exit 1
fi
game=$(cygpath -u "$game")
game=${game%/}
[[ -f $game/eboot.bin ]] || { echo "No eboot.bin in $game" >&2; exit 1; }
dest=${2:-$(dirname -- "$game")/Knights of Britannia PC}
dest=$(cygpath -u "$dest")
for file in out/tlg-probe.exe out/boot-linked.bin out/content.bin out/patches.bin; do
    if [[ ! -f $file ]]; then
        echo "Missing $file: build with bash build.sh, then start the game once with run.py." >&2
        exit 1
    fi
done
# The port's author follows the launcher's name (and the window title: kob_launcher.c AUTHOR).
author=Everton1989
launcher_name="Knights of Britannia - $author"
launcher="$dest/$launcher_name.exe"
mkdir -p "$dest"
rm -rf -- "$dest/bin" "$dest/data"
# The launcher had no author in its name before.
rm -f -- "$launcher" "$dest/Knights of Britannia.exe"
mkdir -p "$dest/bin" "$dest/data" "$dest/logs"

# The game: tlg-probe.exe without debug information, and every DLL it loads from the CLANG64 tree
# (SDL3, FFmpeg, FreeType, the Vulkan loader, libc++...), found by walking the import tables
# against /clang64/bin as package.sh does. Names not found there are Windows' own DLLs.
llvm-strip --strip-debug -o "$dest/bin/tlg-probe.exe" out/tlg-probe.exe
declare -A shipped=()
queue=("$dest/bin/tlg-probe.exe")
while ((${#queue[@]})); do
    binary=${queue[0]}
    queue=("${queue[@]:1}")
    while read -r dll; do
        key=${dll,,}
        if [[ -n ${shipped[$key]:-} ]]; then continue; fi
        shipped[$key]=1
        source=$(find /clang64/bin -maxdepth 1 -iname "$dll" -print -quit)
        if [[ -z $source ]]; then continue; fi
        cp "$source" "$dest/bin/"
        queue+=("$source")
    done < <(llvm-readobj --coff-imports "$binary" | awk '$1 == "Name:" && tolower($2) ~ /\.dll$/ {print $2}')
done

# The image run.py prepared from this dump (it depends on the dump only: the CPU checks and the
# ISA table are applied by tlg-probe at start).
cp out/boot-linked.bin out/content.bin out/patches.bin "$dest/data/"
if [[ -f out/isa-rewrite.bin ]]; then cp out/isa-rewrite.bin "$dest/data/"; fi
# The size of the dump's eboot.bin: the launcher warns when the folder chosen in it has another
# one (another version or dump, which this image was not made from).
printf '%s\r\n' "$(wc -c < "$game/eboot.bin" | tr -d '[:space:]')" > "$dest/data/eboot_size.txt"

# The saves and GPU caches of the source tree, the first time only (later the folder keeps its own).
user_source=$(cygpath -u "${KOB_USER_DIR:-${TLG_USER_DIR:-user}}")
if [[ ! -d $dest/user ]]; then
    if [[ -d $user_source ]]; then cp -r "$user_source" "$dest/user"; else mkdir -p "$dest/user"; fi
fi
if [[ -f tlg.ini && ! -f $dest/tlg.ini ]]; then cp tlg.ini "$dest/"; fi

# Icons from the dump's icon0.png (the launcher's .ico and the window's .bmp); without them the
# folder still works.
work=out/kob_package
rm -rf -- "$work"
mkdir -p "$work"
python=$(command -v python3 || command -v python || true)
icon_line=
if [[ -n $python ]] && "$python" -I packaging/windows/kob_icons.py "$(cygpath -w "$game/sce_sys/icon0.png")" "$(cygpath -w "$work/kob.ico")" \
        "$(cygpath -w "$dest/data/window_icon.bmp")" 2> "$work/icons.log"; then
    icon_line='1 ICON "kob.ico"'
else
    echo "No icons: $(tail -n 1 "$work/icons.log" 2>/dev/null || echo 'no Python in the CLANG64 shell')"
fi
# The launcher's resources: the icon, when made, its manifest (the current Windows controls,
# per-monitor DPI) and the version information Windows shows in the file's properties and in Task
# Manager (description and company: the port's author). Plain numbers instead of winver.h names
# (24: RT_MANIFEST): the file needs no headers.
cp packaging/windows/kob_launcher.manifest "$work/"
cat > "$work/kob_launcher.rc" <<EOF
$icon_line
1 24 "kob_launcher.manifest"
1 VERSIONINFO
FILEVERSION 0,1,0,0
PRODUCTVERSION 0,1,0,0
FILEOS 0x40004
FILETYPE 0x1
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName", "$author"
            VALUE "FileDescription", "$launcher_name"
            VALUE "ProductName", "Knights of Britannia PC"
            VALUE "FileVersion", "0.1.0"
            VALUE "ProductVersion", "0.1.0"
            VALUE "OriginalFilename", "$launcher_name.exe"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
EOF
resource_object=()
rc=$(command -v windres || command -v llvm-windres || true)
if [[ -n $rc ]] && (cd "$work" && "$rc" -O coff -i kob_launcher.rc -o kob_launcher_res.o); then
    resource_object=("$work/kob_launcher_res.o")
else
    echo 'No launcher resources (icon, manifest, version information): no windres in the CLANG64 shell'
fi
# Windows' own DLLs only: GDI+ (the dump's art), dwmapi and bin\SDL3.dll (the controllers) are
# loaded at run time.
clang -O2 -municode -mwindows -o "$launcher" packaging/windows/kob_launcher.c "${resource_object[@]}" \
    -lshell32 -luser32 -lgdi32 -lole32
llvm-strip "$launcher"
# A DLL of the CLANG64 tree the launcher would need goes next to it (none is expected).
while read -r dll; do
    source=$(find /clang64/bin -maxdepth 1 -iname "$dll" -print -quit)
    if [[ -n $source ]]; then cp "$source" "$dest/"; fi
done < <(llvm-readobj --coff-imports "$launcher" | awk '$1 == "Name:" && tolower($2) ~ /\.dll$/ {print $2}')

# The dump next to the folder needs no game_dir.txt: the launcher looks for ..\CUSA08054, which
# stays right when both folders move together (to another PC too). An absolute path is written
# only for a dump somewhere else.
game_win=$(cygpath -w -a "$game")
beside_win=$(cygpath -w -a "$(dirname -- "$dest")/CUSA08054")
if [[ ${game_win,,} == "${beside_win,,}" ]]; then
    rm -f -- "$dest/game_dir.txt"
    where_game='- O jogo é a pasta CUSA08054 ao lado desta pasta. Se ele for para outro lugar, escolha a pasta de novo no launcher ("Escolher...").'
else
    printf '%s\r\n' "$game_win" > "$dest/game_dir.txt"
    where_game='- O jogo é lido da pasta gravada em game_dir.txt (a sua CUSA08054). Se mudar o jogo de lugar, escolha a pasta de novo no launcher ("Escolher...").'
fi
msys2_prefix=${MSYS2_ROOT:+MSYS2_ROOT=$MSYS2_ROOT }
update="cd \"$PWD\" && ${msys2_prefix}bash build.sh && ${msys2_prefix}bash packaging/windows/package_kob.sh \"$game\""
printf '%s\r\n' \
    "Knights of Britannia PC - $author (port nativo sobre o ps4_core)" \
    '' \
    "Para jogar: dois cliques em \"$launcher_name.exe\". Abre o launcher, com a capa e o ícone do seu jogo:" \
    '- Jogo: a pasta CUSA08054 do seu dump. "Escolher..." troca a pasta (o launcher recusa a pasta de outro jogo).' \
    '- Resolução (720p a 4K), Exibição (janela, janela sem borda ou tela cheia), "Ampliar com AMD FSR 1" e "Carregar o' \
    '  cache de shaders antes de jogar": ficam no tlg.ini, o mesmo do menu do port dentro do jogo, e valem no próximo JOGAR.' \
    '- JOGAR: Enter, ou A / X no controle (Start / Options joga direto). Setas ou direcional mudam de opção; Esc fecha.' \
    '  A janela some quando o jogo abre e volta quando ele fecha.' \
    "- Para abrir direto no jogo, sem a janela (um atalho, a Steam): \"$launcher_name.exe\" --play" \
    '' \
    "$where_game" \
    '- Saves e caches ficam em user\. Guarde uma cópia dessa pasta de vez em quando.' \
    '- Logs: logs\kob_log.txt é a última sessão; as 5 anteriores ficam em kob_log.1.txt (a mais recente) até kob_log.5.txt.' \
    '  Se o jogo fechar por um erro, uma mensagem mostra o código. Mande o log dessa sessão junto.' \
    '- Controle: Xbox, DualShock e DualSense (SDL). Teclado: WASD analógico esquerdo, setas analógico direito,' \
    '  Espaço = X, Shift = O, E = quadrado, Q = triângulo, IJKL direcional, Enter = Options.' \
    '- Um clique dentro da janela prende o mouse e os botões dele viram botões do controle; Esc solta.' \
    '- Menu do port por cima do jogo: tecla Insert ou R3+L2. Embaixo à esquerda, "Sair do jogo" fecha o jogo pelo' \
    '  controle (pede confirmação e espera o jogo terminar de gravar o save); a janela do launcher volta.' \
    '- Resolução: no launcher, ou no menu do port, aba Imagem, "Resolução de renderização" (vale ao reiniciar pelo botão' \
    '  "Aplicar e reiniciar"). Abaixo de 1080p, ligue também "Ampliar com AMD FSR 1". Se o jogo fechar no primeiro minuto,' \
    '  a resolução volta sozinha para 1080p.' \
    '- Na abertura, a tela "Carregando o cache de shaders..." espera ficarem prontos os shaders que já estão no cache' \
    '  (os que o jogo já usou), para eles não serem compilados durante o jogo. Para começar sem esperar, desligue' \
    '  "Carregar o cache de shaders antes de jogar" no launcher (ou no menu do port, aba Desempenho).' \
    '- Em outro PC seu: copie as duas pastas, CUSA08054 e esta, uma ao lado da outra. Lá não precisa de MSYS2 nem de Python.' \
    "  Para atualizar essa cópia, copie por cima só bin\\, data\\ e \"$launcher_name.exe\" (e apague o antigo \"Knights of Britannia.exe\", se houver):" \
    '  os saves (user\) e o tlg.ini de lá ficam.' \
    '' \
    'Esta pasta contém código e o ícone tirados do SEU dump do jogo: é só para o seu uso. Não compartilhe.' \
    '' \
    'Depois de mudar o código do port, recompile e atualize a pasta no MSYS2 CLANG64 (os saves e o tlg.ini ficam):' \
    "  $update" \
    > "$dest/LEIA-ME.txt"

echo "Packaged ${#shipped[@]} imports, $(find "$dest/bin" -maxdepth 1 -iname '*.dll' | wc -l) DLLs from /clang64/bin"
du -sh "$dest"
echo "Ready: $(cygpath -w "$launcher")"
