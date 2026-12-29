#!/bin/sh
# Writes the Hirsel encoder's command stream (tools/cmd_stream.hirsel over the pure gfx and cmd
# modules) as raw bytes to OUT, for the C decoder's cross-language law tests/c/test_cmd_stream.c:
#   tools/cmd-stream.sh HIRSEL OUT && build/test_cmd_stream OUT
set -eu
hirsel=$1
out=$2
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$root"/*.hirsel "$root"/hirsel.lock "$root"/tools/cmd_stream.hirsel "$work"/
cp -R "$root"/metal "$root"/vulkan "$root"/gfx_core "$work"/
# The copy is gfx with the printer as its program; tests are dropped, and only cmd's pure
# encoder is reached, so no hgfx_ symbol is linked.
python3 - "$root"/hirsel.hdata "$work"/hirsel.hdata <<'PY'
import re, sys
text = open(sys.argv[1]).read()
text = text.replace('("native.hirsel", "native"),',
                    '("native.hirsel", "native"),\n        ("cmd_stream.hirsel", "cmd_stream"),', 1)
text = re.sub(r"\n    tests: Some\(Tests\(.*?\)\),\n", "\n", text, count=1, flags=re.S)
text = text.rstrip().removesuffix(")") + '    program: Some(Program(module: Some("cmd_stream"), grants: Some([Stdout]))),\n)\n'
open(sys.argv[2], "w").write(text)
PY
# Hirsel builds only packages below its working directory.
(cd "$work" && "$hirsel" build . --release -o cmd_stream)
"$work"/cmd_stream | python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(sys.stdin.read().strip()))' > "$out"
test -s "$out"
