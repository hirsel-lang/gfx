#!/bin/sh
# Runs the headless readback law across a package boundary.
set -eu
hirsel=$1
shift
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/gfx"
cp "$root"/*.hirsel "$root/hirsel.hdata" "$work/gfx/"
cp -R "$root/native" "$work/gfx/"
cp -R "$root/tests/headless" "$work/headless"
printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "headless"])' > "$work/hirsel.hdata"
cd "$work"
"$hirsel" lock . >/dev/null
"$hirsel" test headless --all --frozen --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx "$@"
