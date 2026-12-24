#!/usr/bin/env bash
# Knights of Britannia: builds a folder that starts the game on Linux and the Steam Deck, with the
# same launcher window as on Windows (packaging/linux/kob_launcher.c), the Linux counterpart of
# packaging/windows/package_kob.sh. Run it after `bash build.sh`:
#   bash packaging/linux/package_kob.sh <dump folder (CUSA08054)> [destination]
#   KOB_NO_DATA=1 bash packaging/linux/package_kob.sh <destination>
# The dump may also come from KOB_GAME_DIR. Destination: "Knights of Britannia Linux" next to the
# dump folder, so the launcher also finds the dump as ../CUSA08054.
#   KOB_NO_DATA=1  a package with no file of the game: no dump is read here. It has prep/ (the
#                 port's own scripts), and its first start makes data/ from the player's dump with
#                 the system's python3 (packaging/linux/kob_prepare.py). Implies KOB_PORTABLE;
#   KOB_DATA_DIR  an image already prepared from this dump (boot-linked.bin, content.bin,
#                 patches.bin; isa-rewrite.bin and window_icon.bmp when there), for example the
#                 data\ folder of packaging/windows/package_kob.sh: the same files on every
#                 platform, so no Python is needed;
#   KOB_USER_DIR  saves copied into the new folder (default user/ here), without cache/ (GPU
#                 caches belong to the machine that made them): into user/ the first time, or for
#                 KOB_PORTABLE into saves-do-pc/, which the launcher uses while user/ has no save;
#   KOB_SETTINGS  the PC's tlg.ini, for KOB_PORTABLE: tlg-do-pc.ini, the first settings there (a
#                 Steam Deck takes all of them but the render resolution, 720p);
#   KOB_PORTABLE=1  for another machine (a Steam Deck): no game_dir.txt with a path of this one,
#                 no tlg.ini (a Steam Deck's first start writes one);
#   KOB_TARBALL   also writes this .tar.gz of the folder (tar keeps the execute bits), without
#                 user/, tlg.ini, game_dir.txt and the logs: a new version over an installed folder.
# Without KOB_DATA_DIR the image is prepared from the dump here (prepare.py, link_kob.py,
# content_profile.py, patches.py). Running it again replaces bin/, data/ and the scripts; the
# saves (user/), tlg.ini, game_dir.txt and the logs stay. Unless made with KOB_NO_DATA, the folder
# holds code made from the player's dump and the game's icon: it is for that player's own use and
# must never be shared.
set -euo pipefail
cd -- "$(dirname -- "$0")/../.."
author=Everton1989
no_data=${KOB_NO_DATA:-}
portable=${KOB_PORTABLE:-$no_data}
if [[ -n $no_data ]]; then
    game=
    dest=${1:-}
    [[ -n $dest ]] || { echo 'Usage: KOB_NO_DATA=1 bash packaging/linux/package_kob.sh <destination>' >&2; exit 1; }
else
    game=${1:-${KOB_GAME_DIR:-}}
    if [[ -z $game ]]; then
        echo 'Usage: bash packaging/linux/package_kob.sh <CUSA08054 folder> [destination]' >&2
        exit 1
    fi
    [[ -f $game/eboot.bin ]] || { echo "No eboot.bin in $game" >&2; exit 1; }
    game=$(cd -- "$game" && pwd -P)
    dest=${2:-$(dirname -- "$game")/Knights of Britannia Linux}
fi
for file in out/tlg-probe out/gpu/libtlggpu.so; do
    [[ -f $file ]] || { echo "Missing $file: build first with bash build.sh." >&2; exit 1; }
done
python=${PYTHON:-$(command -v python3 || true)}

work=out/kob_package
rm -rf -- "$work"
mkdir -p "$work/prep"
isa_note='sem tabela ISA (o Steam Deck não precisa; um processador Intel, sim)'
prep=
if [[ -n $no_data ]]; then
    :
elif [[ -n ${KOB_DATA_DIR:-} ]]; then
    prep=$KOB_DATA_DIR
    for file in boot-linked.bin content.bin patches.bin; do
        [[ -f $prep/$file ]] || { echo "No $file in $prep (KOB_DATA_DIR)" >&2; exit 1; }
    done
    if [[ -f $prep/isa-rewrite.bin ]]; then isa_note='com tabela ISA'; fi
else
    [[ -n $python ]] || { echo 'Need Python 3 to prepare the image from the dump (or KOB_DATA_DIR).' >&2; exit 1; }
    prep=$work/prep
    # The image the launcher starts (what run.sh prepares on each start), from this dump only.
    "$python" scripts/prepare.py "$game" --out "$prep"
    "$python" scripts/link_kob.py "$game" --out "$prep"
    "$python" scripts/content_profile.py "$game" --out "$prep" --sku full
    "$python" scripts/patches.py --out "$prep" --extra '' --game-dir "$game" \
        --patches-dir "$work/no-patches" --patches-config "$work/no-patches.json"
    # CPUs without MOVBE/BMI1/LZCNT/SSE4A (most Intel ones lack SSE4A) need the ISA table; the
    # Steam Deck does not. Without iced-x86 here the folder has none, and such CPUs stop where the
    # game needs it.
    if "$python" -c 'import iced_x86' 2>/dev/null; then
        if "$python" scripts/isa_rewrite.py "$prep/boot-linked.bin" --out "$prep"; then isa_note='com tabela ISA'; fi
    else
        echo 'No iced-x86 for this Python: no ISA table (pip install iced-x86==1.21.0 for Intel CPUs)'
    fi
fi

mkdir -p "$dest"
rm -rf -- "${dest:?}/bin" "${dest:?}/data" "${dest:?}/prep"
rm -f -- "$dest/Knights of Britannia.sh"
mkdir -p "$dest/bin/gpu" "$dest/bin/lib" "$dest/logs"

# The launcher: SDL3 (the game's), the fonts inside it, and miniz and stb_truetype from the GPU
# library's third_party. It finds bin/lib by itself (an RPATH: before Steam's LD_LIBRARY_PATH).
printf '#define MINIZ_EXPORT\n' > "$work/miniz_export.h"
"${CC:-gcc}" -std=gnu11 -O2 -Wall -Wextra -Wno-format-truncation \
    -DFONT_DIR="\"$PWD/packaging/linux/fonts\"" -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_STDIO -DMINIZ_NO_TIME \
    $(pkg-config --cflags sdl3) -I"$work" -Igpu/third_party/miniz -Igpu/third_party/imgui \
    -o "$work/kob-launcher" packaging/linux/kob_launcher.c -x c -w gpu/third_party/miniz/miniz_tinfl.c -x none \
    -Wl,--disable-new-dtags,-rpath,'$ORIGIN/lib' $(pkg-config --libs sdl3) -lm
strip -o "$dest/bin/kob-launcher" "$work/kob-launcher"

# The game without debug information, and the libraries it loads that a distribution may lack
# (SDL3, FFmpeg, fmt, Zydis, xxHash...). The base system comes from the player's distribution to
# match its drivers: glibc, the C++ runtime, the Vulkan loader and drivers, X11 and what it loads
# (libbsd, libmd), Wayland, audio servers (packaging/linux/package.sh's list).
strip --strip-debug -o "$dest/bin/tlg-probe" out/tlg-probe
strip --strip-debug -o "$dest/bin/gpu/libtlggpu.so" out/gpu/libtlggpu.so
if [[ -f out/tlg-gpu-capabilities ]]; then strip -o "$dest/bin/tlg-gpu-capabilities" out/tlg-gpu-capabilities; fi
system='^(ld-linux|libc|libm|libdl|libpthread|librt|libmvec|libresolv|libutil|libstdc\+\+|libgcc_s|libvulkan|libGL|libEGL|libGLX|libGLdispatch|libX|libxcb|libwayland|libdrm|libasound|libpulse|libpipewire|libudev|libdbus|libsystemd|libz\.|libgomp|libcap|libffi|libbsd|libmd\.)'
if ldd out/tlg-probe out/gpu/libtlggpu.so | grep -q 'not found'; then
    ldd out/tlg-probe out/gpu/libtlggpu.so | grep 'not found' >&2
    echo 'Set LD_LIBRARY_PATH to the libraries build.sh linked against.' >&2
    exit 1
fi
bundled=0
while read -r soname path; do
    [[ $soname == libtlggpu.so || $soname =~ $system ]] && continue
    cp -L "$path" "$dest/bin/lib/$soname"
    bundled=$((bundled + 1))
done < <(ldd out/tlg-probe out/gpu/libtlggpu.so | awk '/=> \// {print $1, $3}' | sort -u)
# Library paths of this folder only, not of the machine that built it.
if command -v patchelf >/dev/null 2>&1; then
    patchelf --force-rpath --set-rpath '$ORIGIN/lib' "$dest/bin/kob-launcher"
    patchelf --set-rpath '$ORIGIN/gpu:$ORIGIN/lib' "$dest/bin/tlg-probe"
    patchelf --set-rpath '$ORIGIN/../lib' "$dest/bin/gpu/libtlggpu.so"
    if [[ -f $dest/bin/tlg-gpu-capabilities ]]; then patchelf --set-rpath '$ORIGIN/gpu:$ORIGIN/lib' "$dest/bin/tlg-gpu-capabilities"; fi
    for library in "$dest"/bin/lib/*; do patchelf --set-rpath '$ORIGIN' "$library"; done
fi

# The game's image, or what makes it from the dump on the player's machine.
if [[ -n $no_data ]]; then
    mkdir -p "$dest/prep"
    cp packaging/linux/kob_prepare.py scripts/{prepare,link_kob,link_modules,link_libc,kob_modules,content_profile,patches,isa_rewrite,red_zone}.py "$dest/prep/"
else
    mkdir -p "$dest/data"
    cp "$prep/boot-linked.bin" "$prep/content.bin" "$prep/patches.bin" "$dest/data/"
    if [[ -f $prep/isa-rewrite.bin ]]; then cp "$prep/isa-rewrite.bin" "$dest/data/"; fi
    # The size of the dump's eboot.bin: the launcher warns when the chosen folder has another one.
    wc -c < "$game/eboot.bin" | tr -d '[:space:]' > "$dest/data/eboot_size.txt"
    # The menu's icon and the window's (the launcher makes the window's when it is not here).
    if [[ -f $game/sce_sys/icon0.png ]]; then cp "$game/sce_sys/icon0.png" "$dest/data/icon.png"; fi
    if [[ -f $prep/window_icon.bmp ]]; then cp "$prep/window_icon.bmp" "$dest/data/"; fi
fi

# The saves of the source tree (or KOB_USER_DIR), without cache/ (GPU caches belong to the machine
# that made them). For another machine (KOB_PORTABLE) they go to saves-do-pc/, which the launcher
# copies into user/ only while user/ has no save: a new package extracted over an installed folder
# never replaces the saves made there. Otherwise into user/, the first time only.
user_source=${KOB_USER_DIR:-${TLG_USER_DIR:-user}}
saves_note=
copy_saves() {  # into $1; true when a save came along
    mkdir -p "$1"
    (cd -- "$user_source" && find . -mindepth 1 -maxdepth 1 ! -name cache -exec cp -r {} "$1/" \;)
    [[ -n $(find "$1" -path '*/savedata/*' -type f -print -quit) ]]
}
if [[ -n $portable ]]; then
    rm -rf -- "$dest/saves-do-pc"
    rm -f -- "$dest/tlg-do-pc.ini"
    if [[ -d $user_source ]] && copy_saves "$dest/saves-do-pc"; then
        saves_note="- saves-do-pc/ tem uma cópia dos saves do PC de $(date '+%d/%m/%Y'). O launcher copia esses saves para
  user/ só enquanto user/ não tiver nenhum: os saves feitos aqui nunca são trocados."
    else
        rm -rf -- "$dest/saves-do-pc"
    fi
    if [[ -n ${KOB_SETTINGS:-} && -f ${KOB_SETTINGS:-} ]]; then tr -d '\r' < "$KOB_SETTINGS" > "$dest/tlg-do-pc.ini"; fi
elif [[ ! -d $dest/user ]]; then
    mkdir -p "$dest/user"
    if [[ -d $user_source ]] && copy_saves "$dest/user"; then
        saves_note="- user/ já veio com uma cópia dos saves de $(date '+%d/%m/%Y')."
    fi
fi
if [[ -z $portable && -f tlg.ini && ! -f $dest/tlg.ini ]]; then cp tlg.ini "$dest/"; fi

install -m755 packaging/linux/kob_launcher.sh "$dest/Knights of Britannia - $author.sh"
install -m755 packaging/linux/kob_install.sh "$dest/Instalar.sh"
# On another machine the launcher finds the dump next to the folder (or on an SD card) by itself;
# a game_dir.txt there is the player's own and the package never carries one.
if [[ -z $portable ]]; then printf '%s\n' "$game" > "$dest/game_dir.txt"; fi
needs=$(for elf in "$dest/bin/tlg-probe" "$dest/bin/kob-launcher" "$dest/bin/gpu/libtlggpu.so" "$dest"/bin/lib/*; do objdump -T "$elf"; done \
        | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -n 1)
needs=${needs#GLIBC_}

{
    echo "Knights of Britannia para Linux e Steam Deck - $author (port nativo sobre o ps4_core)"
    echo
    echo 'Primeira vez, no Modo Desktop do Steam Deck:'
    echo '1. Deixe esta pasta e a pasta do jogo (CUSA08054) uma ao lado da outra, por exemplo:'
    echo "     /home/deck/Jogos/$(basename -- "$dest")"
    echo '     /home/deck/Jogos/CUSA08054'
    echo '   Use o armazenamento interno ou um cartão SD formatado pelo Deck: num pendrive em exFAT ou NTFS'
    echo '   os programas não rodam.'
    echo '2. Dois cliques em "Instalar.sh" e escolha "Executar": o jogo entra no menu de aplicativos e na Steam.'
    echo '3. Volte ao Modo de Jogo: o jogo fica em Biblioteca → Não Steam. Se não estiver lá, no Modo Desktop abra a'
    echo '   Steam: "Adicionar jogo" → "Adicionar um jogo não Steam" → marque'
    echo "   \"The Seven Deadly Sins: Knights of Britannia - $author\" → \"Adicionar selecionado(s)\"."
    echo
    echo 'O jogo abre no mesmo launcher do Windows, com a capa e o ícone do seu jogo:'
    echo '- Jogo: a pasta CUSA08054 do seu dump. Ele a acha sozinho ao lado desta pasta, na pasta pessoal e em cartões'
    echo '  SD; "Escolher..." mostra as pastas numa lista que funciona pelo controle.'
    echo '- Resolução (720p a 4K), Exibição (janela, janela sem borda ou tela cheia), "Ampliar com AMD FSR 1" e'
    echo '  "Carregar o cache de shaders antes de jogar": ficam no tlg.ini, o mesmo do menu do port dentro do jogo.'
    echo '- JOGAR: A (ou Start, de qualquer lugar da janela). Direcional ou analógico esquerdo mudam de opção. O toque na'
    echo '  tela, o mouse e o teclado também funcionam. A janela some quando o jogo abre e volta quando ele fecha;'
    echo '  "Sair" volta para a Steam.'
    echo "- Para abrir direto no jogo, sem a janela: \"Knights of Britannia - $author.sh\" --play (na Steam, em"
    echo '  Propriedades → Opções de inicialização, escreva --play).'
    if [[ -n $no_data ]]; then
        echo '- Este pacote não traz nenhum arquivo do jogo: na primeira vez, o JOGAR prepara o jogo a partir da SUA'
        echo '  CUSA08054, com o Python 3 do sistema (alguns segundos). O relatório fica em logs/preparo.txt.'
    fi
    echo
    echo '- Abra sempre pela Steam: é assim que os controles do Deck chegam ao jogo (como um controle de Xbox).'
    if [[ -f $dest/tlg-do-pc.ini ]]; then
        echo '- No Steam Deck o jogo começa com as configurações do seu PC (tlg-do-pc.ini), só que em 720p: a tela do Deck'
        echo '  tem 1280x800.'
    else
        echo '- No Steam Deck o jogo começa em 720p e tela cheia (a tela do Deck tem 1280x800).'
    fi
    echo '- Menu do port por cima do jogo: aperte o analógico direito (R3) junto com o gatilho L2 (ou a tecla'
    echo '  Insert). Embaixo à esquerda, "Sair do jogo" fecha o jogo pelo controle: pede confirmação e espera o jogo'
    echo '  terminar de gravar o save. A janela do launcher volta.'
    echo '- Se o jogo fechar com erro no primeiro minuto, a resolução volta sozinha para 720p no Deck (1080p em outro PC).'
    echo '- Na abertura, a tela "Carregando o cache de shaders..." espera ficarem prontos os shaders que já'
    echo '  estão no cache, para eles não serem compilados durante o jogo.'
    echo '- Versão nova: extraia o .tar.gz novo por cima desta pasta e escolha substituir tudo. O pacote não traz'
    echo '  user/ (saves e caches), tlg.ini, game_dir.txt nem os logs, então eles ficam como estão.'
    echo '- Saves e caches ficam em user/. Guarde uma cópia dessa pasta de vez em quando.'
    if [[ -n $saves_note ]]; then echo "$saves_note"; fi
    echo '- Nas primeiras vezes em cada lugar do jogo pode haver pequenas travadas enquanto os shaders'
    echo '  são compilados; eles ficam guardados em user/ para as próximas.'
    echo '- O log desta sessão fica em logs/kob_log.txt; as 5 anteriores, em kob_log.1.txt (a mais recente)'
    echo '  até kob_log.5.txt.'
    echo "- Precisa de um Linux com glibc $needs ou mais nova (SteamOS 3.7 ou mais novo) e Vulkan."
    echo "- Pacote $isa_note."
    echo
    if [[ -n $no_data ]]; then
        echo 'Este pacote só tem o port. O jogo é o da sua pasta CUSA08054; a pasta data/, que ele cria a partir dela, é só'
        echo 'para o seu uso.'
    else
        echo 'Esta pasta contém código e o ícone tirados do SEU dump do jogo: é só para o seu uso. Não compartilhe.'
    fi
    echo 'Letras do launcher: Selawik, da Microsoft (SIL Open Font License 1.1, em bin/LICENSE-Selawik.txt).'
} > "$dest/LEIA-ME.txt"
cp packaging/linux/fonts/LICENSE-Selawik.txt "$dest/bin/"

echo "Bundled $bundled libraries; needs glibc >= $needs"
du -sh "$dest"
if [[ -n ${KOB_TARBALL:-} ]]; then
    mkdir -p "$(dirname -- "$KOB_TARBALL")"
    # Only what a new version replaces: never the player's saves, settings, game_dir.txt or logs,
    # so extracting it over an installed folder keeps them.
    name=$(basename -- "$dest")
    tar -C "$(dirname -- "$dest")" --owner=0 --group=0 --exclude="$name/user" --exclude="$name/tlg.ini" \
        --exclude="$name/game_dir.txt" --exclude="$name/logs/*" -czf "$KOB_TARBALL" "$name"
    du -sh "$KOB_TARBALL"
fi
echo "Ready: $dest/Knights of Britannia - $author.sh"
