#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
if [[ ${1:-} == --software ]]; then
    shift
    if [[ -z ${VK_DRIVER_FILES:-} ]]; then
        for candidate in /run/opengl-driver/share/vulkan/icd.d/lvp_icd*.json /usr/share/vulkan/icd.d/lvp_icd*.json; do
            if [[ -f $candidate ]]; then export VK_DRIVER_FILES=$candidate; break; fi
        done
    fi
    if [[ -z ${VK_DRIVER_FILES:-} ]]; then echo 'Lavapipe not found; set VK_DRIVER_FILES.' >&2; exit 1; fi
    export VK_LOADER_LAYERS_DISABLE='~implicit~'
fi
# TLG_PREBUILT=1 (packaged builds): out/tlg-probe and its GPU library are installed
# next to this script; nothing is built and no nix-shell is needed.
# TLG_DATA_DIR: writable directory for the generated files (out/), saves (user/) and tlg.ini;
# by default this directory.
data=${TLG_DATA_DIR:-.}
out=$data/out
mkdir -p "$out"
export TLG_CONFIG=${TLG_CONFIG:-$data/tlg.ini}
# FSR 4.1.1 assets (tools/fsr4cap/build_assets.sh): next to run.sh or in the data directory.
if [[ -z ${TLG_FSR411_DIR:-} && ! -d fsr4_411 && -d $data/fsr4_411 ]]; then
    export TLG_FSR411_DIR=$data/fsr4_411
fi
if [[ -z ${TLG_PREBUILT:-} && -z ${TLG_IN_NIX_SHELL:-} ]] && ! { command -v pkg-config >/dev/null && pkg-config --exists vulkan sdl3; } && command -v nix-shell >/dev/null; then
    args=''; if (( $# )); then args=$(printf '%q ' "$@"); fi
    exec env TLG_IN_NIX_SHELL=1 nix-shell shell.nix --run "bash run.sh $args"
fi
if [[ -z ${PYTHON:-} ]]; then
    PYTHON=$(command -v python3 || true)
    if [[ -z $PYTHON ]]; then
        for candidate in /nix/store/*-python3-*/bin/python3; do
            if [[ -x $candidate ]]; then PYTHON=$candidate; break; fi
        done
    fi
fi
if [[ -z ${PYTHON:-} ]]; then echo 'Install Python 3 or set PYTHON.' >&2; exit 1; fi
# TLG_GAME_DIR (or KOB_GAME_DIR): the game's folder (eboot.bin, sce_module, Media, ...);
# default ../game/CUSA08054.
game=${KOB_GAME_DIR:-${TLG_GAME_DIR:-../game/CUSA08054}}
if [[ ! -f $game/eboot.bin ]]; then echo "No eboot.bin in $game (set TLG_GAME_DIR)." >&2; exit 1; fi
original_game=$game
game=$("$PYTHON" scripts/mods.py "$game" --out "$out" \
    --mods-dir "${TLG_MODS_DIR:-$data/mods}" --config "${TLG_MODS_CONFIG:-$data/mods.json}" \
    --enabled "${TLG_MODS_ENABLED:-1}")
# A private merged view lasts for this launch, including restarts. Cleanup only our own view.
if [[ $game != "$(realpath "$original_game")" ]]; then
    mod_game=$game
    trap '"$PYTHON" -c '\''import shutil,sys; shutil.rmtree(sys.argv[1])'\'' "$mod_game"' EXIT
fi
"$PYTHON" scripts/prepare.py "$game" --out "$out"
# Knights of Britannia: every module of the game in one image, the plugins started on demand
# (link_kob.py; link_libc.py is the single-module linker of older ports and is not needed).
"$PYTHON" scripts/link_kob.py "$game" --out "$out"
"$PYTHON" scripts/content_profile.py "$game" --out "$out" --sku "${TLG_CONTENT_SKU:-full}"
# TLG_PATCHES adds patch names ("a;b") to the game's built-in patch file.
"$PYTHON" scripts/patches.py --out "$out" --extra "${TLG_PATCHES:-}" --game-dir "$game"     --patches-dir "${TLG_PATCHES_DIR:-$data/patches}" --patches-config "${TLG_PATCHES_CONFIG:-$data/patches.json}"
export TLG_VBLANK_HZ=${TLG_VBLANK_HZ:-60}
# FSR 4: faster post passes next to the downloaded ones (incremental; tools/fsr4_optimize.sh).
if [[ -z ${TLG_PREBUILT:-} && -d fsr4_shaders ]] && command -v spirv-cross >/dev/null; then
    bash tools/fsr4_optimize.sh || echo 'FSR 4: optimized post passes not built' >&2
fi
if [[ -n ${TLG_PREBUILT:-} ]]; then
    probe=${TLG_PROBE:-bin/tlg-probe}
else
    bash build.sh
    probe=out/tlg-probe
fi
# Instruction sets this CPU lacks (Intel: AMD's SSE4A, which Knights of Britannia uses in 2 places;
# older CPUs: MOVBE, BMI1, LZCNT, F16C): the game's code is rewritten for them, as run.py does
# (scripts/isa_rewrite.py needs `pip install iced-x86==1.21.0`). KOB_ISA_REWRITE/TLG_ISA_REWRITE=0 never,
# =1 always (tests).
isa_args=()
isa_policy=${KOB_ISA_REWRITE:-${TLG_ISA_REWRITE:-}}
missing_sets=$("$probe" --cpu-features 2>/dev/null | sed -n 's/^CPU: missing //p' || true)
if [[ $isa_policy != 0 && ( -n $missing_sets || -n $isa_policy ) ]]; then
    if "$PYTHON" scripts/isa_rewrite.py "$out/boot-linked.bin" --out "$out"; then
        isa_args=(--isa-rewrite "$out/isa-rewrite.bin")
    else
        echo "ISA rewrite failed (CPU lacks: ${missing_sets:-none}); the game stops where it needs it" >&2
    fi
fi
probe_args=("$out/boot-linked.bin" --content-profile "$out/content.bin" --patches "$out/patches.bin" --app0 "$game" --user "${TLG_USER_DIR:-$data/user}" --timeout "${TLG_TIMEOUT:-0}" "${isa_args[@]}" "$@")
if [[ -n ${mod_game:-} ]]; then
    "$probe" "${probe_args[@]}" &
    mod_pid=$!
    trap 'kill -TERM "$mod_pid" 2>/dev/null || true' TERM INT
    mod_status=0
    wait "$mod_pid" || mod_status=$?
    # An interrupted wait must finish the child before removing its mounted view.
    if kill -0 "$mod_pid" 2>/dev/null; then wait "$mod_pid" || mod_status=$?; fi
    exit "$mod_status"
fi
exec "$probe" "${probe_args[@]}"
