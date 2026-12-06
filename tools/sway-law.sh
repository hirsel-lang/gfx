#!/bin/sh
# Runs a built tests/c/test_wayland_clipboard against sway's headless backend with one output.
# sway is the compositor here because its headless seat accepts a virtual keyboard, which the
# clipboard needs for focus and an input serial; weston's headless backend has no seat. SWAY
# names the sway binary (default: sway on PATH).
set -eu
test_bin=$1
sway=${SWAY:-sway}
run=$(mktemp -d)
chmod 700 "$run"
pid=
cleanup() {
    if [ -n "$pid" ]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -rf "$run"
}
trap cleanup EXIT
printf 'xwayland disable\noutput HEADLESS-1 resolution 800x600\n' > "$run/config"
XDG_RUNTIME_DIR=$run WAYLAND_DISPLAY= DISPLAY= WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 \
    WLR_RENDERER=pixman "$sway" -c "$run/config" > "$run/sway.log" 2>&1 &
pid=$!
tries=0
while ! ls "$run"/wayland-* > /dev/null 2>&1; do
    tries=$((tries + 1))
    if [ "$tries" -gt 100 ] || ! kill -0 "$pid" 2>/dev/null; then
        echo "sway did not start" >&2
        cat "$run/sway.log" >&2 || true
        exit 1
    fi
    sleep 0.1
done
socket=$(basename "$(ls -d "$run"/wayland-* | grep -v '\.lock$' | head -n 1)")
if ! XDG_RUNTIME_DIR=$run WAYLAND_DISPLAY=$socket "$test_bin"; then
    cat "$run/sway.log" >&2 || true
    exit 1
fi
