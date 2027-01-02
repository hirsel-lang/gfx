#!/bin/sh
# Writes the Hirsel encoder's command stream (tools/cmd_stream.hirsel over the pure
# command encoder) as raw bytes to OUT, for the C decoder's cross-language law tests/c/test_cmd_stream.c:
#   tools/cmd-stream.sh HIRSEL OUT && build/test_cmd_stream OUT
set -eu
hirsel=$1
out=$2
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp "$root/gfx_core/cmd.hirsel" "$root/tools/cmd_stream.hirsel" "$work/"
cp "$root/tools/cmd_stream.hdata" "$work/hirsel.hdata"
(cd "$work" && "$hirsel" build . --offline -o cmd_stream)
"$work"/cmd_stream | python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(sys.stdin.read().strip()))' > "$out"
test -s "$out"
