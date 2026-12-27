#!/bin/sh
# Runs the headless laws across a package boundary. Every law in tests/headless/required.txt must
# pass, so one that is renamed, removed or no longer collected fails the run.
set -eu
hirsel=$1
shift
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/gfx"
cp "$root"/*.hirsel "$root/hirsel.hdata" "$work/gfx/"
cp -R "$root/metal" "$root/vulkan" "$work/gfx/"
cp -R "$root/tests/headless" "$work/headless"
printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "headless"])' > "$work/hirsel.hdata"
cd "$work"
"$hirsel" lock . >/dev/null
status=0
"$hirsel" test headless --all --frozen \
    --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx --grant Fs --fixture shaders="$root/shaders/out" "$@" \
    >"$work/out" 2>&1 || status=$?
cat "$work/out"
while read -r law; do
    if ! grep -q "^pass [a-z]* $law " "$work/out"; then
        echo "required law did not pass: $law" >&2
        status=1
    fi
done < "$root/tests/headless/required.txt"
exit "$status"
