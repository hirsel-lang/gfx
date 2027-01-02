#!/bin/sh
# Runs the headless laws across a package boundary. Every law in tests/headless/required.txt must
# pass, so one that is renamed, removed or no longer collected fails the run.
set -eu
hirsel=$1
shift
metal_out=${GFX_METAL_OUT:-}
case "$metal_out" in
    ""|/*) ;;
    *) metal_out="$PWD/$metal_out" ;;
esac
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
work=$(cd "$work" && pwd -P)
trap 'rm -rf "$work"' EXIT
mkdir "$work/gfx"
cp "$root"/*.hirsel "$root/hirsel.hdata" "$work/gfx/"
cp -R "$root/metal" "$root/vulkan" "$root/gfx_core" "$work/gfx/"
cp -R "${GFX_HEADLESS_CONSUMER:-$root/tests/headless}" "$work/headless"
if [ "${GFX_CULL_BENCH:-0}" = 1 ]; then
    printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "headless"])' > "$work/hirsel.hdata"
else
    mkdir "$work/shader"
    cp "$root/shader"/*.hirsel "$root/shader/hirsel.hdata" "$work/shader/"
    printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "headless", "shader"])' > "$work/hirsel.hdata"
fi
if [ -n "${GFX_CULL_MODULE:-}" ] || [ "${GFX_CULL_BENCH:-0}" = 1 ]; then
    cp "${GFX_CULL_MODULE:?set GFX_CULL_MODULE to the native cull product}" "$work/headless/cull_gpu.hirsel"
    if [ "${GFX_CULL_BENCH:-0}" = 1 ]; then
        cp "${GFX_CULL_VISIBILITY:?set GFX_CULL_VISIBILITY to the shared visibility predicates}" "$work/headless/visibility.hirsel"
        cp "$work/headless/cull_bench.hdata" "$work/headless/hirsel.hdata"
    else
        cp "$work/headless/cull.hdata" "$work/headless/hirsel.hdata"
    fi
    cd "$work"
    if [ "${GFX_CULL_BENCH:-0}" != 1 ]; then
        (cd gfx && "$hirsel" add ../shader --as shader --offline >/dev/null)
    fi
    "$hirsel" lock . >/dev/null
    if [ "${GFX_CULL_BENCH:-0}" = 1 ]; then
        "$hirsel" build headless --frozen -o cull-bench "$@"
        receipt="$work/benchmark.log"
        ./cull-bench > "$receipt" || { cat "$receipt"; exit 1; }
    else
        if [ -n "${VK_DRIVER_FILES:-}" ]; then
            set -- --vulkan-icd "$VK_DRIVER_FILES" "$@"
        fi
        law=local/gfx_headless_law@0/cull/generated_cull
        "$hirsel" test headless --frozen --exact "$law" \
            --test-outputs .hirsel/receipts --grant Stdout --grant Clock \
            --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx "$@"
        receipt=".hirsel/receipts/$law.stdout"
    fi
    test -s "$receipt"
    grep -v '^spirv ' "$receipt"
    if [ "${GFX_VALIDATE_SPIRV:-0}" = 1 ]; then
        awk '$1 == "spirv" && $2 == "cs_voxel_cull" {print $3}' "$receipt" | base64 -d > "$work/cull.spv"
        test -s "$work/cull.spv"
        spirv-val --target-env vulkan1.3 "$work/cull.spv"
    fi
    exit 0
fi
if [ -z "${GFX_HEADLESS_CONSUMER:-}" ]; then
    cp "$work/headless/fixture.hdata" "$work/headless/hirsel.hdata"
fi
cd "$work"
# Both consumers must use the same local shader package in this test workspace.
(cd gfx && "$hirsel" add ../shader --as shader --offline >/dev/null)
"$hirsel" lock . >/dev/null
if [ -n "${GFX_HEADLESS_CONSUMER:-}" ]; then
    if [ -n "${VK_DRIVER_FILES:-}" ]; then
        set -- --vulkan-icd "$VK_DRIVER_FILES" "$@"
    fi
    law=${GFX_HEADLESS_LAW:?set GFX_HEADLESS_LAW to the external test name}
    "$hirsel" test headless --frozen --exact "$law" --test-outputs .hirsel/receipts \
        --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx "$@" >&2
    cat ".hirsel/receipts/$law.stdout"
    exit 0
fi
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
    test "${GFX_ADAPTER:-gpu}" = gpu
    # Give the standalone build the same grants explicitly. The Darwin seed cannot
    # resolve the runner's home directory when reviewing manifest grants.
    "$hirsel" build headless --frozen -o compute --grant Stdout --grant Clock \
        --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx > "$work/build.log" || { cat "$work/build.log"; exit 1; }
    receipt="$work/compute.log"
    ./compute > "$receipt" 2>&1 || status=$?
else
    cp -R "$root/shaders/out" "$work/shaders"
    printf %s "${GFX_ADAPTER:-any}" > "$work/shaders/mode"
    if [ -n "${VK_DRIVER_FILES:-}" ]; then
        set -- --vulkan-icd "$VK_DRIVER_FILES" "$@"
    fi
    "$hirsel" test headless --all --frozen \
        --test-outputs .hirsel/receipts --grant Stdout --grant Clock --fixture shaders="$work/shaders" \
        --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx --grant Fs "$@" \
        >"$work/out" 2>&1 || status=$?
    receipt=".hirsel/receipts/$law.stdout"
    cat "$work/out"
    while read -r required; do
        if ! grep -q "^pass [a-z]* $required " "$work/out"; then
            echo "required law did not pass: $required" >&2
            status=1
        fi
    done < "$root/tests/headless/required.txt"
fi
if [ -s "$receipt" ]; then
    grep -Ev '^(spirv|metal) ' "$receipt"
    if [ -n "$metal_out" ]; then
        awk '$1 == "metal" {printf "%s", $2}' "$receipt" | openssl base64 -d -A > "$metal_out"
        grep -q 'kernel void shader_exchange(' "$metal_out"
        grep -q 'kernel void shader_strict_math(' "$metal_out"
    fi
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
exit "$status"
