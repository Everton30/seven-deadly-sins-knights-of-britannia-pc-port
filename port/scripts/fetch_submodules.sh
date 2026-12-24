#!/usr/bin/env bash
# Fills ps4_core's submodules when this tree did not come from `git clone --recursive` (a zip):
# each one at the commit ps4_core 404c589 pins. Folders that already have files are left alone.
# Usage: bash scripts/fetch_submodules.sh
set -euo pipefail
cd -- "$(dirname -- "$0")/.."
fetch() { # path url commit
    if [[ -d $1 && -n $(ls -A "$1" 2>/dev/null) ]]; then echo "$1: present"; return; fi
    rm -rf -- "$1"
    git clone -q "$2" "$1"
    git -C "$1" checkout -q "$3"
    git -C "$1" submodule update -q --init --recursive
    echo "$1: $3"
}
fetch third_party/LibAtrac9 https://github.com/Thealexbarney/LibAtrac9.git efca2e3af35562a09a9bb6deed90e45b4b824dc4
fetch gpu/third_party/fsr-vulkan https://github.com/FireBurn/FSR-Vulkan.git c64f093404125e960813f95f1996c14780f0dd69
fetch gpu/third_party/imgui https://github.com/ocornut/imgui.git f1cc2ae15e53a861a874c3034aae6798fde194ab
fetch gpu/third_party/magic_enum https://github.com/Neargye/magic_enum.git e046b69a3736d314fad813e159b1c192eaef92cd
fetch gpu/third_party/miniz https://github.com/richgel999/miniz.git 2948eebafc5b9f1c69bebed80333e403a09bd62d
fetch gpu/third_party/xbyak https://github.com/herumi/xbyak.git cd6bad3cad2e07a3e277c23d2b1f065320024717
fetch gpu/third_party/vulkan-headers https://github.com/KhronosGroup/Vulkan-Headers.git 01393c3df0e5285b54ee6527466513f9e614be94
