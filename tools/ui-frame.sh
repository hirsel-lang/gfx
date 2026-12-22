#!/bin/sh
# Writes a hirsel.ai/ui_im frame (tools/ui_frame) as OUT_DIR/ui_frame.bin, the built-in
# bitmap atlas as OUT_DIR/bitmap_atlas.bin and a frame of rings as OUT_DIR/ring_frame.bin,
# for tests 7 and 7b of tests/c/test_vulkan_smoke.c:
#   tools/ui-frame.sh HIRSEL build/ui && build/test_vulkan_smoke shaders/out build/ui
# Further arguments go to `hirsel build`.
set -eu
hirsel=$1
out=$2
shift 2
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
# Hirsel builds only packages below its working directory.
(cd "$root"/tools/ui_frame && "$hirsel" build . --locked -o "$work"/ui_frame "$@")
"$work"/ui_frame > "$work"/hex
python3 - "$work"/hex "$out" <<'PY'
import sys
frame, atlas, ring = open(sys.argv[1]).read().split()
open(sys.argv[2] + "/ui_frame.bin", "wb").write(bytes.fromhex(frame))
open(sys.argv[2] + "/bitmap_atlas.bin", "wb").write(bytes.fromhex(atlas))
open(sys.argv[2] + "/ring_frame.bin", "wb").write(bytes.fromhex(ring))
PY
