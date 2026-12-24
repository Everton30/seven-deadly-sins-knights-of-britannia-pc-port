#!/usr/bin/env bash
# Linux diagnostics: runs Knights of Britannia's CPU side without the GPU library. tlg-probe is
# linked with tests/kob_headless_stubs.c and started with --cpu-only: the game boots its libc,
# Fios2, Mono and the Unity player, then stops at the first video call (sceVideoOutOpen), which
# only the real build (bash build.sh, then bash run.sh) answers. Needs SDL3 and FFmpeg (pkg-config),
# like build.sh, and third_party/LibAtrac9 (scripts/fetch_submodules.sh).
#   KOB_PRELOAD_MODULES=1 (or a list of .prx names) also starts the Mono plugins at boot.
#   UnityNpToolkit2.prx reads the arguments Mono passes it: leave it out of that list.
# Usage: bash scripts/kob_headless.sh [game folder] [extra tlg-probe options]
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
game=${1:-${KOB_GAME_DIR:-../game/CUSA08054}}
shift || true
[[ -f $game/eboot.bin ]] || { echo "No eboot.bin in $game" >&2; exit 1; }
PYTHON=${PYTHON:-python3}
CC=${CC:-cc}
out=out/headless
mkdir -p "$out" out/atrac9
"$PYTHON" scripts/prepare.py "$game" --out "$out"
"$PYTHON" scripts/link_kob.py "$game" --out "$out"
"$PYTHON" scripts/content_profile.py "$game" --out "$out" --sku full
"$PYTHON" scripts/patches.py --out "$out" --extra "" --game-dir "$game" \
    --patches-dir "$out/no-patches" --patches-config "$out/no-patches.json"
read -r -a flags <<< "$(pkg-config --cflags sdl3 libavcodec libavutil libswscale)"
read -r -a libraries <<< "$(pkg-config --libs sdl3 libavcodec libavutil libswscale)"
if [[ ! -f out/libatrac9.a ]]; then
    for source in third_party/LibAtrac9/C/src/*.c; do
        "$CC" -std=c99 -O2 -g -w -c "$source" -o "out/atrac9/$(basename "${source%.c}").o"
    done
    ar rcs out/libatrac9.a out/atrac9/*.o
fi
"$CC" -std=c11 -O2 -g -Wall -Wextra -Werror -mgeneral-regs-only -c src/isa_emulate.c -o "$out/isa_emulate.o"
"$CC" -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -no-pie -DPORT_ENV_PREFIX='"KOB_"' "${flags[@]}" -I. -Isrc \
    src/probe.c src/runtime*.c src/cpu_check.c src/isa_rewrite.c "$out/isa_emulate.o" tests/kob_headless_stubs.c \
    out/libatrac9.a "${libraries[@]}" -lm -ldl -o out/kob-headless
# KOB_ISA_TABLE=<file>: a rewrite table made before for this same image (no iced-x86 needed).
isa=()
missing=$(out/kob-headless --cpu-features 2>/dev/null | sed -n 's/^CPU: missing //p' || true)
if [[ -n ${KOB_ISA_TABLE:-} ]]; then
    isa=(--isa-rewrite "$KOB_ISA_TABLE")
elif [[ -n $missing ]]; then
    echo "CPU lacks $missing: rewriting those instructions (scripts/isa_rewrite.py, iced-x86)"
    "$PYTHON" scripts/isa_rewrite.py "$out/boot-linked.bin" --out "$out"
    isa=(--isa-rewrite "$out/isa-rewrite.bin")
fi
mkdir -p "$out/user"
SDL_AUDIO_DRIVER=${SDL_AUDIO_DRIVER:-dummy} SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-dummy} \
    out/kob-headless "$out/boot-linked.bin" --cpu-only "${isa[@]}" --content-profile "$out/content.bin" \
    --patches "$out/patches.bin" --app0 "$game" --user "$out/user" --timeout "${KOB_TIMEOUT:-120}" "$@"
