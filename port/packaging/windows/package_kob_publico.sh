#!/usr/bin/env bash
# Knights of Britannia: builds the Windows package to SHARE, with no file of the game, for
# "Gerar versão para compartilhar.bat" (MSYS2 CLANG64). It is package_kob.sh without data\ (code made
# from the dump), the game's icon, user\ and tlg.ini; prep\kob_prepare.exe (kob_prepare.py frozen
# with PyInstaller, from a python.org Python) makes data\ on the player's PC, from their own dump.
# No dump is read here. Result: dist/kob-windows-x86_64.zip. Log: out/gerar-publico.log.
set -uo pipefail
cd -- "$(dirname -- "$0")/../.." || exit 1
mkdir -p out dist
exec > >(tee out/gerar-publico.log) 2>&1
fail() { echo; echo "ERRO: $1"; exit 1; }
step() { echo; echo "== $1"; }
# shellcheck source=../../msys2-env.sh
source ./msys2-env.sh
folder='Knights of Britannia - Everton1989'
exe="$folder.exe"
zip=dist/kob-windows-x86_64.zip
stage="out/publico/$folder"
rm -f "$zip"

if [[ ! -f out/tlg-probe.exe ]]; then
    step 'Compilando (build.sh)'
    bash build.sh || fail 'o build.sh falhou'
fi

step 'Python do python.org (só para gerar o pacote; quem joga não precisa dele)'
python=${WINPYTHON:-}
if [[ -z $python ]]; then
    programs=$(cygpath -u "${LOCALAPPDATA:-C:\\Users\\$USERNAME\\AppData\\Local}")/Programs/Python
    for version in 312 313 314 315 311; do
        for candidate in "/c/Python$version/python.exe" "$programs/Python$version/python.exe" \
                         "/c/Program Files/Python$version/python.exe"; do
            if [[ -x $candidate ]] && "$candidate" -c 'import venv' >/dev/null 2>&1; then python=$candidate; break 2; fi
        done
    done
fi
[[ -n $python ]] || fail 'não achei um Python do python.org (3.11 a 3.15); ou defina WINPYTHON'
pyenv=out/pyenv/Scripts/python.exe
if [[ -d out/pyenv ]] && ! "$pyenv" -c 'import sys' >/dev/null 2>&1; then rm -rf out/pyenv; fi
[[ -x $pyenv ]] || "$python" -m venv out/pyenv || fail 'não consegui criar out/pyenv'
"$pyenv" -m pip install -q --disable-pip-version-check 'pyinstaller>=6' 'iced-x86==1.21.0' ||
    fail 'não consegui instalar o PyInstaller e o iced-x86 (sem internet?)'

step 'Preparador (kob_prepare.exe)'
hidden=()
for module in argparse base64 collections dataclasses hashlib json re struct zlib xml.etree.ElementTree iced_x86; do
    hidden+=(--hidden-import "$module")
done
rm -rf out/pyi-dist out/pyi-work
"$pyenv" -m PyInstaller --noconfirm --clean --log-level WARN --console --name kob_prepare "${hidden[@]}" \
    --distpath out/pyi-dist --workpath out/pyi-work --specpath out/pyi-work \
    "$(cygpath -w "$PWD/packaging/windows/kob_prepare.py")" || fail 'o PyInstaller falhou'

step 'Montando a pasta'
rm -rf out/publico
mkdir -p "$stage/bin" "$stage/prep"
cp -r out/pyi-dist/kob_prepare/. "$stage/prep/" || fail 'faltou o kob_prepare.exe'
cp scripts/{prepare,link_kob,link_modules,link_libc,kob_modules,content_profile,patches,isa_rewrite,red_zone}.py \
    packaging/windows/kob_icons.py "$stage/prep/" || fail 'faltou um script'
cp LICENSE "$stage/" || fail 'faltou a LICENSE'
llvm-strip --strip-debug -o "$stage/bin/tlg-probe.exe" out/tlg-probe.exe || fail 'o llvm-strip falhou'
declare -A shipped=()
queue=("$stage/bin/tlg-probe.exe")
while ((${#queue[@]})); do
    binary=${queue[0]}
    queue=("${queue[@]:1}")
    while read -r dll; do
        key=${dll,,}
        [[ -n ${shipped[$key]:-} ]] && continue
        shipped[$key]=1
        source=$(find /clang64/bin -maxdepth 1 -iname "$dll" -print -quit)
        [[ -n $source ]] || continue
        cp "$source" "$stage/bin/" || fail "não copiei $dll"
        queue+=("$source")
    done < <(llvm-readobj --coff-imports "$binary" | awk '$1 == "Name:" && tolower($2) ~ /\.dll$/ {print $2}')
done

step 'Launcher (sem o ícone do jogo)'
work=out/kob_publico_rc
rm -rf "$work"; mkdir -p "$work"
cp packaging/windows/kob_launcher.manifest "$work/"
echo '1 24 "kob_launcher.manifest"' > "$work/launcher.rc"
rc=$(command -v windres || command -v llvm-windres || true)
[[ -n $rc ]] || fail 'não achei o windres'
(cd "$work" && "$rc" -O coff -i launcher.rc -o launcher_res.o) || fail 'o windres falhou'
clang -O2 -municode -mwindows -o "$stage/$exe" packaging/windows/kob_launcher.c "$work/launcher_res.o" \
    -lshell32 -luser32 -lgdi32 -lole32 || fail 'o launcher não compilou'
llvm-strip "$stage/$exe"

printf '%s\r\n' \
    "$folder - port para PC" '' \
    'Este pacote não tem nenhum arquivo do jogo: ele vem do seu próprio dump do PS4.' '' \
    "1. Abra \"$exe\"." \
    '2. Em "Jogo", clique em "Escolher..." e escolha a pasta CUSA08054 do seu dump, completa.' \
    '3. Clique em JOGAR. Na primeira vez, o port prepara o jogo a partir do dump: um ou dois minutos.' '' \
    'Menu do port: Insert, ou R3+L2 no controle. Saves: pasta user. Logs: pasta logs.' \
    'Depois da primeira vez, a pasta data tem código do SEU dump: não compartilhe a pasta usada, só o zip original.' '' \
    'This package has no game files: it uses your own PS4 dump.' \
    "Run \"$exe\", pick your complete CUSA08054 folder (\"Escolher...\"), then press JOGAR (Play)." \
    'The first start prepares the game from your dump. Do not share the folder after playing: data holds your game code.' \
    > "$stage/LEIA-ME.txt"

step 'Conferindo'
bash packaging/check_package.sh "$stage" || fail 'a pasta tem arquivos que não podem ir junto'
extra=$(find "$stage" \( -iname '*.bin' -o -iname '*.elf' -o -iname '*.bmp' -o -iname 'game_dir.txt' -o -name data -o -name user \) -print)
[[ -z $extra ]] || fail "arquivos que não podem ir junto: $extra"
clean=(env -i "SYSTEMROOT=${SYSTEMROOT:-C:\\Windows}" "WINDIR=${WINDIR:-C:\\Windows}" "PATH=/c/Windows/System32:/c/Windows")
timeout 60 "${clean[@]}" "$stage/bin/tlg-probe.exe" --cpu-features >/dev/null 2>&1
code=$?
[[ $code == 0 || $code == 20 ]] || fail "o tlg-probe.exe não abre sozinho (código $code)"
answer=$(timeout 60 "${clean[@]}" "$stage/prep/kob_prepare.exe" 2>&1)
[[ $answer == *usage:* ]] || fail 'o kob_prepare.exe não abre sozinho'

step "Zip ($zip)"
"$pyenv" -m zipfile -c "$zip" "$stage" || fail 'não consegui criar o zip'
echo
echo "Pronto: $(cygpath -w "$PWD/$zip") ($(du -sh "$zip" | cut -f1))"
