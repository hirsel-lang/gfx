#!/bin/sh
# Runs a built tests/c/test_wayland_weston against weston's headless backend with one output of
# a known size. WESTON names the weston binary (default: weston on PATH).
set -eu
test_bin=$1
weston=${WESTON:-weston}
width=1024
height=640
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
XDG_RUNTIME_DIR=$run "$weston" --backend=headless --renderer=pixman --width=$width \
    --height=$height --socket=hgfx-law --idle-time=0 --no-config --log="$run/weston.log" &
pid=$!
tries=0
while [ ! -S "$run/hgfx-law" ]; do
    tries=$((tries + 1))
    if [ "$tries" -gt 100 ] || ! kill -0 "$pid" 2>/dev/null; then
        echo "weston did not start" >&2
        cat "$run/weston.log" >&2 || true
        exit 1
    fi
    sleep 0.1
done
if ! XDG_RUNTIME_DIR=$run WAYLAND_DISPLAY=hgfx-law "$test_bin" "$width" "$height"; then
    cat "$run/weston.log" >&2 || true
    exit 1
fi
