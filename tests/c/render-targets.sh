#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"

compile_entry() {
    "${SLANGC:-slangc}" tests/c/render_targets.slang -I shaders -stage "$1" -entry "$2" \
        -target spirv -profile spirv_1_6 -fvk-use-scalar-layout -fvk-use-entrypoint-name \
        -O3 -line-directive-mode none -o "build/$3.spv"
}
compile_entry vertex vs_render_targets render_targets_vs
compile_entry fragment fs_fill_target fill_target_fs
compile_entry fragment fs_read_target read_target_fs

"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L \
    -Ic -Itests/c tests/c/test_render_targets.c build/hgfx_combined.o \
    -lvulkan -lwayland-client -lxkbcommon -lm -lpthread -o build/test_render_targets
VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT \
    VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}" \
    ./build/test_render_targets build
