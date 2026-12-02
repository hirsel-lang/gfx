#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
SLANGC="${SLANGC:-slangc}"
OUT="$DIR/out"
mkdir -p "$OUT"

echo "Using slangc: $("$SLANGC" -v 2>&1)"

compile_entry() {
    local src="$1"
    local stage="$2"
    local entry="$3"
    local out_name="$4"

    # Vulkan 1.3 / SPIR-V 1.6
    "$SLANGC" "$DIR/$src" -I "$DIR" \
        -stage "$stage" -entry "$entry" \
        -target spirv -profile spirv_1_6 \
        -fvk-use-scalar-layout -fvk-use-entrypoint-name \
        -matrix-layout-column-major -O3 -line-directive-mode none \
        -o "$OUT/${out_name}.spv"

    # Metal 3 MSL (runs on any host)
    "$SLANGC" "$DIR/$src" -I "$DIR" \
        -stage "$stage" -entry "$entry" \
        -target metal \
        -matrix-layout-column-major -O3 -line-directive-mode none \
        -o "$OUT/${out_name}.metal"
}

compile_entry voxel_cull.slang    compute  cs_voxel_cull   voxel_cull
compile_entry voxel_forward.slang vertex   vs_voxel        voxel_vs
compile_entry voxel_forward.slang fragment fs_voxel_opaque voxel_fs_opaque
compile_entry voxel_forward.slang fragment fs_voxel_cutout voxel_fs_cutout
compile_entry ui_im.slang         vertex   vs_ui           ui_vs
compile_entry ui_im.slang         fragment fs_ui           ui_fs
compile_entry sdf_decal.slang     vertex   vs_sdf_decal    sdf_decal_vs
compile_entry sdf_decal.slang     fragment fs_sdf_decal    sdf_decal_fs
compile_entry mesh_instanced.slang vertex  vs_mesh         mesh_vs
compile_entry mesh_instanced.slang fragment fs_mesh        mesh_fs

# Enforce the 4 Metal portability rules + A5 no-discard rule
python3 "$DIR/check_metal_rules.py" "$DIR"

# On macOS with Xcode Metal toolchain, compile .metal -> .air -> hgfx_shaders.metallib
if [ "$(uname -s)" = "Darwin" ] && xcrun -sdk macosx --find metal >/dev/null 2>&1; then
    airs=()
    for m in "$OUT"/*.metal; do
        base="$(basename "$m" .metal)"
        xcrun -sdk macosx metal -std=metal3.1 -O2 -c "$m" -o "$OUT/${base}.air"
        airs+=("$OUT/${base}.air")
    done
    xcrun -sdk macosx metallib "${airs[@]}" -o "$OUT/hgfx_shaders.metallib"
    rm -f "${airs[@]}"
    echo "Built $OUT/hgfx_shaders.metallib"
fi

ls -lh "$OUT"
