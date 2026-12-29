#!/bin/sh
# Runs the headless laws across a package boundary. Every law in tests/headless/required.txt must
# pass, so one that is renamed, removed or no longer collected fails the run.
set -eu
hirsel=$1
shift
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
work=$(cd "$work" && pwd -P)
trap 'rm -rf "$work"' EXIT
mkdir "$work/gfx"
cp "$root"/*.hirsel "$root/hirsel.hdata" "$work/gfx/"
cp -R "$root/metal" "$root/vulkan" "$work/gfx/"
cp -R "$root/tests/headless" "$work/headless"
mkdir "$work/shader"
cp "$root/shader"/*.hirsel "$root/shader/hirsel.hdata" "$work/shader/"
cp -R "$root/shaders/out" "$work/shaders"
printf %s "${GFX_ADAPTER:-any}" > "$work/shaders/mode"
printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "headless", "shader"])' > "$work/hirsel.hdata"
cd "$work"
"$hirsel" lock . >/dev/null
validate_module() {
    echo "Validating $1 for Vulkan 1.3"
    spirv-val --target-env vulkan1.3 "$work/$1.spv"
}
if [ "${GFX_VALIDATE_SPIRV:-0}" = 1 ]; then
    "$hirsel" test shader --all --frozen --grant Stdout --test-outputs .hirsel/modules "$@"
    modules=.hirsel/modules/hirsel.ai/gfx/shader@1/laws/shader_contract.stdout
    test -s "$modules"
    while read -r entry data; do
        if [ "$entry" != library ]; then
            printf %s "$data" | base64 -d | gzip -dc > "$work/$entry.spv"
            validate_module "$entry"
        fi
    done < "$modules"
    test -s "$work/vs_ui.spv"
    test -s "$work/tiles.spv"
    test -s "$work/tex_chain.spv"
fi
status=0
law=local/gfx_headless_law@0/compute/bounded_compute
if [ "${GFX_COMPUTE_ONLY:-0}" = 1 ]; then
    set -- --exact "$law" "$@"
    printf '%s\n' "$law" > "$work/required"
else
    cp "$root/tests/headless/required.txt" "$work/required"
fi
if [ -n "${VK_DRIVER_FILES:-}" ]; then
    set -- --vulkan-icd "$VK_DRIVER_FILES" "$@"
fi
"$hirsel" test headless --all --frozen \
    --test-outputs .hirsel/receipts --grant Stdout --grant Clock --fixture shaders="$work/shaders" \
    --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx --grant Fs "$@" \
    >"$work/out" 2>&1 || status=$?
receipt=".hirsel/receipts/$law.stdout"
if [ -s "$receipt" ]; then
    grep -v '^spirv ' "$receipt"
    if [ "${GFX_VALIDATE_SPIRV:-0}" = 1 ] && [ "$status" = 0 ]; then
        while read -r kind entry data; do
            if [ "$kind" = spirv ]; then
                printf %s "$data" | base64 -d > "$work/$entry.spv"
                validate_module "$entry"
            fi
        done < "$receipt"
        test -s "$work/exchange.spv"
        test -s "$work/strict_math.spv"
    fi
else
    echo "missing compute receipt" >&2
    status=1
fi
cat "$work/out"
while read -r law; do
    if ! grep -q "^pass [a-z]* $law " "$work/out"; then
        echo "required law did not pass: $law" >&2
        status=1
    fi
done < "$work/required"
exit "$status"
