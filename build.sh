#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
OS="$(uname -s)"
ARCH="$(uname -m)"
OUT_DIR="${OUT_DIR:-$ROOT/build}"
mkdir -p "$OUT_DIR/obj"

export SOURCE_DATE_EPOCH=0
export ZERO_AR_DATE=1
export LC_ALL=C

echo "Building libhgfx.a for $OS/$ARCH into $OUT_DIR"

# The display record layout is stated once, in gfx.hirsel; the C header is generated from it.
python3 "$ROOT/tools/display_layout.py" --check

if [ "$OS" = "Linux" ]; then
    CC="${CC:-$(command -v clang || command -v cc)}"
    OBJCOPY="${OBJCOPY:-$(command -v llvm-objcopy || command -v objcopy)}"
    LD="${LD:-$(command -v ld.lld || command -v ld)}"
    AR="${AR:-$(command -v llvm-ar || command -v ar)}"

    VULKAN_INC="${VULKAN_INC:-/usr/include}"
    WAYLAND_INC="${WAYLAND_INC:-/usr/include}"
    XKB_INC="${XKB_INC:-/usr/include}"

    CFLAGS=(
        -std=c11 -O2 -fPIC -fno-ident
        -ffile-prefix-map="$ROOT=."
        -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0
        -Wall -Wextra -Werror
        -Wno-unused-parameter
        -D_POSIX_C_SOURCE=200809L
        -I"$ROOT/c"
        -I"$ROOT/c/wayland_gen"
        -I"$VULKAN_INC"
        -I"$WAYLAND_INC"
        -I"$XKB_INC"
    )

    # Wayland generated private-code glue (relaxed warnings for scanner output)
    WL_CFLAGS=(
        -std=c11 -O2 -fPIC -fno-ident
        -ffile-prefix-map="$ROOT=."
        -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0
        -I"$WAYLAND_INC"
        -I"$ROOT/c/wayland_gen"
    )

    objs=()
    for src in "$ROOT"/c/wayland_gen/*-protocol.c; do
        base="$(basename "$src" .c)"
        "$CC" "${WL_CFLAGS[@]}" -c "$src" -o "$OUT_DIR/obj/${base}.o"
        objs+=("$OUT_DIR/obj/${base}.o")
    done

    for src in c/hgfx_cmd.c c/hgfx_display.c c/hgfx_clipboard.c c/hgfx_win_wayland.c c/hgfx_vulkan.c; do
        base="$(basename "$src" .c)"
        "$CC" "${CFLAGS[@]}" -c "$ROOT/$src" -o "$OUT_DIR/obj/${base}.o"
        objs+=("$OUT_DIR/obj/${base}.o")
    done

    # Relocatable link + keep only the exact 39 public hgfx_* symbols (FFI-3)
    EXPORTS_FILE="$OUT_DIR/hgfx_exports_elf.txt"
    cat > "$EXPORTS_FILE" <<'EOF'
hgfx_is_initial_thread
hgfx_last_create_error
hgfx_create
hgfx_destroy
hgfx_set_present_mode
hgfx_get_displays
hgfx_get_display_modes
hgfx_set_window_placement
hgfx_set_clipboard_text
hgfx_get_clipboard_text
hgfx_set_cursor_locked
hgfx_get_surface_info
hgfx_present_counts
hgfx_validation_counts
hgfx_poll_input
hgfx_poll_pointer_samples
hgfx_drain_raw_mouse
hgfx_load_shader_library
hgfx_create_compute_pipeline
hgfx_create_graphics_pipeline
hgfx_destroy_pipeline
hgfx_pipeline_id
hgfx_save_pso_cache
hgfx_create_buffer
hgfx_destroy_buffer
hgfx_buffer_bindless_id
hgfx_upload_u8
hgfx_upload_u32
hgfx_upload_f32
hgfx_download_u8
hgfx_create_texture
hgfx_destroy_texture
hgfx_texture_bindless_id
hgfx_upload_texture_u8
hgfx_frame_begin
hgfx_try_frame_begin
hgfx_frame_encode
hgfx_frame_latch_and_submit
hgfx_wait_idle
EOF
    "$LD" -r "${objs[@]}" -o "$OUT_DIR/hgfx_combined.o"
    "$OBJCOPY" --keep-global-symbols="$EXPORTS_FILE" \
        "$OUT_DIR/hgfx_combined.o" "$OUT_DIR/hgfx.o"

    rm -f "$OUT_DIR/libhgfx.a"
    "$AR" rcsD "$OUT_DIR/libhgfx.a" "$OUT_DIR/hgfx.o"

    echo "--- FFI-3 ELF Audit ($OUT_DIR/libhgfx.a) ---"
    EXPORTS="$(nm --defined-only -g -P "$OUT_DIR/libhgfx.a" | awk '$2 ~ /^[A-Z]$/ {print $1}' | sort -u)"
    EXPORT_COUNT="$(printf '%s\n' "$EXPORTS" | grep -c '^hgfx_' || true)"
    NON_HGFX="$(printf '%s\n' "$EXPORTS" | grep -v '^hgfx_' || true)"
    if [ -n "$NON_HGFX" ]; then
        echo "FFI-3 VIOLATION: non-hgfx_ global symbols:"
        echo "$NON_HGFX"
        exit 1
    fi
    if [ "$EXPORT_COUNT" -ne 39 ]; then
        echo "FFI-3 VIOLATION: expected 39 hgfx_* exports, got $EXPORT_COUNT"
        echo "$EXPORTS"
        exit 1
    fi
    if readelf -SW "$OUT_DIR/hgfx.o" | grep -E '\.(init_array|fini_array|ctors|dtors)' >/dev/null; then
        echo "FFI-3 VIOLATION: static constructors/destructors present"
        exit 1
    fi
    if nm -u "$OUT_DIR/libhgfx.a" | grep -E '\b(dlopen|dlsym|dlclose|_GLOBAL_OFFSET_TABLE_)\b' >/dev/null; then
        echo "FFI-3 VIOLATION: forbidden dlopen/dlsym/_GLOBAL_OFFSET_TABLE_ reference"
        exit 1
    fi
    echo "FFI-3 OK: exactly $EXPORT_COUNT hgfx_* exports, 0 init_array/fini_array, 0 dlopen"
    echo "Undefined symbols:"
    nm -u "$OUT_DIR/libhgfx.a" | awk '{print $NF}' | sort -u | tr '\n' ' '; echo ""

elif [ "$OS" = "Darwin" ]; then
    CC="${CC:-clang}"
    export MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-15.0}"
    SDK_VERSION="$(xcrun --sdk macosx --show-sdk-version)"
    OBJCFLAGS=(
        -std=c11 -O2 -fPIC -fno-ident -fno-autolink
        -ffile-prefix-map="$ROOT=."
        -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0
        -fno-objc-arc
        -fno-objc-msgsend-selector-stubs
        -Wall -Wextra -Werror
        -Wno-unused-parameter
        -I"$ROOT/c"
    )
    CFLAGS=(
        -std=c11 -O2 -fPIC -fno-ident -fno-autolink
        -ffile-prefix-map="$ROOT=."
        -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0
        -Wall -Wextra -Werror
        -Wno-unused-parameter
        -I"$ROOT/c"
    )

    "$CC" "${CFLAGS[@]}"    -c "$ROOT/c/hgfx_cmd.c"       -o "$OUT_DIR/obj/hgfx_cmd.o"
    "$CC" "${CFLAGS[@]}"    -c "$ROOT/c/hgfx_display.c"   -o "$OUT_DIR/obj/hgfx_display.o"
    "$CC" "${CFLAGS[@]}"    -c "$ROOT/c/hgfx_clipboard.c" -o "$OUT_DIR/obj/hgfx_clipboard.o"
    "$CC" "${OBJCFLAGS[@]}" -c "$ROOT/c/hgfx_win_macos.m" -o "$OUT_DIR/obj/hgfx_win_macos.o"
    "$CC" "${OBJCFLAGS[@]}" -c "$ROOT/c/hgfx_metal.m"     -o "$OUT_DIR/obj/hgfx_metal.o"

    "$CC" "${CFLAGS[@]}"    -c "$ROOT/c/hgfx_metal_validation.c" -o "$OUT_DIR/obj/hgfx_metal_validation.o"

    # Build export list for the Metal and Cocoa objects (Mach-O leading underscore)
    EXPORTS_FILE="$OUT_DIR/hgfx_exports.txt"
    cat > "$EXPORTS_FILE" <<'EOF'
_hgfx_is_initial_thread
_hgfx_last_create_error
_hgfx_create
_hgfx_destroy
_hgfx_set_present_mode
_hgfx_get_displays
_hgfx_get_display_modes
_hgfx_set_window_placement
_hgfx_set_clipboard_text
_hgfx_get_clipboard_text
_hgfx_set_cursor_locked
_hgfx_get_surface_info
_hgfx_present_counts
_hgfx_poll_input
_hgfx_poll_pointer_samples
_hgfx_drain_raw_mouse
_hgfx_load_shader_library
_hgfx_create_compute_pipeline
_hgfx_create_graphics_pipeline
_hgfx_destroy_pipeline
_hgfx_pipeline_id
_hgfx_save_pso_cache
_hgfx_create_buffer
_hgfx_destroy_buffer
_hgfx_buffer_bindless_id
_hgfx_upload_u8
_hgfx_upload_u32
_hgfx_upload_f32
_hgfx_download_u8
_hgfx_create_texture
_hgfx_destroy_texture
_hgfx_texture_bindless_id
_hgfx_upload_texture_u8
_hgfx_frame_begin
_hgfx_try_frame_begin
_hgfx_frame_encode
_hgfx_frame_latch_and_submit
_hgfx_wait_idle
EOF

    ld -r -platform_version macos "$MACOSX_DEPLOYMENT_TARGET" "$SDK_VERSION" \
        -exported_symbols_list "$EXPORTS_FILE" \
        "$OUT_DIR/obj/hgfx_cmd.o" \
        "$OUT_DIR/obj/hgfx_display.o" \
        "$OUT_DIR/obj/hgfx_clipboard.o" \
        "$OUT_DIR/obj/hgfx_win_macos.o" \
        "$OUT_DIR/obj/hgfx_metal.o" \
        -o "$OUT_DIR/hgfx.o"

    rm -f "$OUT_DIR/libhgfx.a"
    ar rcs "$OUT_DIR/libhgfx.a" "$OUT_DIR/hgfx.o" "$OUT_DIR/obj/hgfx_metal_validation.o"

    echo "--- FFI-3 Mach-O Audit ($OUT_DIR/libhgfx.a) ---"
    EXPORTS="$( { nm -g -j --defined-only "$OUT_DIR/hgfx.o"; nm -g -j --defined-only "$OUT_DIR/obj/hgfx_metal_validation.o"; } | sort -u)"
    EXPORT_COUNT="$(printf '%s\n' "$EXPORTS" | grep -c '^_hgfx_' || true)"
    NON_HGFX="$(printf '%s\n' "$EXPORTS" | grep -v '^_hgfx_' || true)"
    if [ -n "$NON_HGFX" ]; then
        echo "FFI-3 VIOLATION: non-_hgfx_ global symbols:"
        echo "$NON_HGFX"
        exit 1
    fi
    if [ "$EXPORT_COUNT" -ne 39 ]; then
        echo "FFI-3 VIOLATION: expected 39 _hgfx_ exports, got $EXPORT_COUNT"
        echo "$EXPORTS"
        exit 1
    fi
    if otool -l "$OUT_DIR/hgfx.o" "$OUT_DIR/obj/hgfx_metal_validation.o" | grep -E '__objc_classlist|__mod_init_func|__mod_term_func|LC_LINKER_OPTION' >/dev/null; then
        echo "FFI-3 VIOLATION: forbidden Mach-O section or load command (__objc_classlist / __mod_init_func / LC_LINKER_OPTION)"
        exit 1
    fi
    if nm -u "$OUT_DIR/hgfx.o" | grep -E 'objc_msgSend\$|dlopen|dlsym' >/dev/null; then
        echo "FFI-3 VIOLATION: forbidden objc_msgSend$ stub or dlopen reference"
        exit 1
    fi
    echo "FFI-3 Mach-O OK: exactly $EXPORT_COUNT _hgfx_ exports, 0 __objc_classlist, 0 __mod_init_func, 0 objc_msgSend\$ stubs"
else
    echo "Unsupported OS: $OS" >&2
    exit 1
fi
