#!/bin/sh
# Builds web/hgfx_cmd.wasm, the shared command decoder for the browser host.
#   web/build_wasm.sh CLANG [OUT]
# CLANG must have the WebAssembly target and wasm-ld. Hirsel gap: the released
# compute clang (23.1.5) ships wasm-ld but no WebAssembly backend, so a system
# LLVM builds the decoder. The module must import only the "hgfx" opcode
# functions; the build checks this.
set -eu
clang=$1
root=$(cd "$(dirname "$0")/.." && pwd)
out=${2:-$root/web/hgfx_cmd.wasm}
inc=$("$clang" -print-resource-dir)/include
"$clang" --target=wasm32 -O2 -mbulk-memory -ffreestanding -nostdinc -nostdlib \
    -isystem "$root/web/include" -isystem "$inc" -I"$root/c" \
    -Wall -Wextra -Werror -fno-ident \
    -Wl,--no-entry -Wl,--strip-all -Wl,--export-memory \
    "$root/c/hgfx_cmd.c" "$root/web/hgfx_cmd_wasm.c" -o "$out"
python3 - "$out" <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
assert data[:8] == b"\0asm\1\0\0\0", "not a wasm module"
pos, imports = 8, []
def uleb(p):
    r = s = 0
    while True:
        b = data[p]; p += 1; r |= (b & 0x7f) << s; s += 7
        if b < 0x80: return r, p
while pos < len(data):
    sid = data[pos]; size, pos = uleb(pos + 1); end = pos + size
    if sid == 2:
        n, p = uleb(pos)
        for _ in range(n):
            ml, p = uleb(p); mod = data[p:p + ml].decode(); p += ml
            nl, p = uleb(p); name = data[p:p + nl].decode(); p += nl
            kind = data[p]; p += 1
            if kind != 0: raise SystemExit(f"error: non-function import {mod}.{name}")
            _, p = uleb(p)
            imports.append((mod, name))
    pos = end
bad = [f"{m}.{n}" for m, n in imports if m != "hgfx"]
if bad: raise SystemExit(f"error: unexpected imports {bad}")
print(f"{sys.argv[1]}: {len(data)} bytes, {len(imports)} hgfx imports")
PY
