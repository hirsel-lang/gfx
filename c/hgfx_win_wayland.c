#define _GNU_SOURCE
#include "hgfx_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "wayland_gen/xdg-shell-client-protocol.h"
#include "wayland_gen/xdg-decoration-unstable-v1-client-protocol.h"
#include "wayland_gen/relative-pointer-unstable-v1-client-protocol.h"
#include "wayland_gen/pointer-constraints-unstable-v1-client-protocol.h"
#include "wayland_gen/fractional-scale-v1-client-protocol.h"
#include "wayland_gen/viewporter-client-protocol.h"

/*
 * Direct Wayland client shim (zero SDL3, zero libdecor, zero dlopen).
 *
 * Implements PROSPECT-DIRECT-METAL-VULKAN §6 quirks:
 *   - zwp_relative_pointer_v1 unaccelerated deltas -> atomic fixed-point
 *   - zwp_pointer_constraints_v1 lock_pointer with NULL region + PERSISTENT
 *   - wp_fractional_scale_v1 (scale/120) + wp_viewporter
 *   - zxdg_decoration_manager_v1 server-side decorations
 *   - wl_keyboard MAP_PRIVATE keymap -> libxkbcommon + raw evdev scancodes
 *   - NEVER binds wp_tearing_control_v1 (owned exclusively by Vulkan WSI)
 */

struct HgfxWindow {
    struct wl_display    *display;
    struct wl_registry   *registry;
    struct wl_compositor *compositor;
    struct wl_surface    *surface;
    struct wl_seat       *seat;
    struct wl_pointer    *pointer;
    struct wl_keyboard   *keyboard;

    struct xdg_wm_base   *xdg_wm_base;
    struct xdg_surface   *xdg_surface;
    struct xdg_toplevel  *xdg_toplevel;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct zxdg_toplevel_decoration_v1 *deco;

    struct zwp_relative_pointer_manager_v1 *rel_ptr_mgr;
    struct zwp_relative_pointer_v1         *rel_ptr;
    struct zwp_pointer_constraints_v1      *ptr_constraints;
    struct zwp_locked_pointer_v1           *locked_ptr;

    struct wp_fractional_scale_manager_v1  *frac_scale_mgr;
    struct wp_fractional_scale_v1          *frac_scale;
    struct wp_viewporter                   *viewporter;
    struct wp_viewport                     *viewport;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap  *xkb_keymap;
    struct xkb_state   *xkb_state;

    HgfxInputState *input;

    uint32_t logical_w;
    uint32_t logical_h;
    uint32_t pending_w;
    uint32_t pending_h;
    uint32_t scale_x120;
    uint32_t refresh_mhz;
    int      configured;
    int      closed;
    int      resized;
    int      occluded;
    int      fullscreen;
    int      cursor_locked;
    uint32_t pointer_enter_serial;
};

static uint32_t now_ms(void) {
    return (uint32_t)(hgfx_mono_ns() / 1000000ull);
}

static void update_viewport(HgfxWindow *w) {
    if (w->viewport && w->logical_w > 0 && w->logical_h > 0) {
        wp_viewport_set_destination(w->viewport, (int32_t)w->logical_w, (int32_t)w->logical_h);
        wp_viewport_set_source(w->viewport, wl_fixed_from_int(-1), wl_fixed_from_int(-1),
                               wl_fixed_from_int(-1), wl_fixed_from_int(-1));
    }
}

/* --- xdg_wm_base --- */
static void xdg_wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener g_wm_base_listener = {
    .ping = xdg_wm_base_ping,
};

/* --- xdg_surface --- */
static void xdg_surface_configure(void *data, struct xdg_surface *surf, uint32_t serial) {
    HgfxWindow *w = (HgfxWindow *)data;
    xdg_surface_ack_configure(surf, serial);
    if (w->pending_w > 0 && w->pending_h > 0 &&
        (w->pending_w != w->logical_w || w->pending_h != w->logical_h))
    {
        w->logical_w = w->pending_w;
        w->logical_h = w->pending_h;
        w->resized = 1;
        update_viewport(w);
        if (w->input) {
            HgfxInputEvent ev = {0};
            ev.kind = HGFX_EVENT_RESIZE;
            ev.code = (w->logical_w * w->scale_x120 + 60u) / 120u;
            ev.value = (w->logical_h * w->scale_x120 + 60u) / 120u;
            ev.time_ms = now_ms();
            hgfx_input_push_event(w->input, &ev);
        }
    }
    w->occluded = (w->logical_w == 0 || w->logical_h == 0);
    w->configured = 1;
}

static const struct xdg_surface_listener g_xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

/* --- xdg_toplevel --- */
static void xdg_toplevel_configure(
    void *data, struct xdg_toplevel *tl, int32_t width, int32_t height, struct wl_array *states)
{
    (void)tl; (void)states;
    HgfxWindow *w = (HgfxWindow *)data;
    if (width > 0 && height > 0) {
        w->pending_w = (uint32_t)width;
        w->pending_h = (uint32_t)height;
    }
}

static void xdg_toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    HgfxWindow *w = (HgfxWindow *)data;
    w->closed = 1;
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_CLOSE;
        ev.time_ms = now_ms();
        hgfx_input_push_event(w->input, &ev);
    }
}

static void xdg_toplevel_configure_bounds(
    void *data, struct xdg_toplevel *tl, int32_t width, int32_t height)
{
    (void)data; (void)tl; (void)width; (void)height;
}

static void xdg_toplevel_wm_capabilities(
    void *data, struct xdg_toplevel *tl, struct wl_array *caps)
{
    (void)data; (void)tl; (void)caps;
}

static const struct xdg_toplevel_listener g_xdg_toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close = xdg_toplevel_close,
    .configure_bounds = xdg_toplevel_configure_bounds,
    .wm_capabilities = xdg_toplevel_wm_capabilities,
};

/* --- wp_fractional_scale_v1 --- */
static void frac_scale_preferred(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    (void)fs;
    HgfxWindow *w = (HgfxWindow *)data;
    if (scale > 0 && scale != w->scale_x120) {
        w->scale_x120 = scale;
        w->resized = 1;
        update_viewport(w);
    }
}

static const struct wp_fractional_scale_v1_listener g_frac_scale_listener = {
    .preferred_scale = frac_scale_preferred,
};

/* --- zwp_relative_pointer_v1 --- */
static void rel_ptr_motion(
    void *data, struct zwp_relative_pointer_v1 *rp,
    uint32_t utime_hi, uint32_t utime_lo,
    wl_fixed_t dx, wl_fixed_t dy,
    wl_fixed_t dx_unaccel, wl_fixed_t dy_unaccel)
{
    (void)rp; (void)utime_hi; (void)utime_lo; (void)dx; (void)dy;
    HgfxWindow *w = (HgfxWindow *)data;
    if (!w->input) return;
    /* wl_fixed_t is 24.8 signed fixed point; shift << 8 to convert to 16.16 */
    int64_t adx = (int64_t)dx_unaccel << 8;
    int64_t ady = (int64_t)dy_unaccel << 8;
    atomic_fetch_add_explicit(&w->input->dx_fp16, adx, memory_order_acq_rel);
    atomic_fetch_add_explicit(&w->input->dy_fp16, ady, memory_order_acq_rel);
    atomic_store_explicit(&w->input->last_event_ns, hgfx_mono_ns(), memory_order_release);
}

static const struct zwp_relative_pointer_v1_listener g_rel_ptr_listener = {
    .relative_motion = rel_ptr_motion,
};

/* --- wl_pointer --- */
static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)s; (void)sx; (void)sy;
    HgfxWindow *w = (HgfxWindow *)data;
    w->pointer_enter_serial = serial;
    if (w->cursor_locked) {
        wl_pointer_set_cursor(p, serial, NULL, 0, 0);
    }
}

static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)data; (void)p; (void)serial; (void)s;
}

static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p;
    HgfxWindow *w = (HgfxWindow *)data;
    if (!w->input) return;
    HgfxInputEvent ev = {0};
    ev.kind = HGFX_EVENT_MOUSE_POS;
    ev.code = (uint32_t)wl_fixed_to_int(sx);
    ev.value = (uint32_t)wl_fixed_to_int(sy);
    ev.time_ms = time;
    hgfx_input_push_event(w->input, &ev);
}

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial,
                       uint32_t time, uint32_t button, uint32_t state)
{
    (void)p; (void)serial;
    HgfxWindow *w = (HgfxWindow *)data;
    if (!w->input) return;
    uint32_t bit = (button >= 0x110u && button < 0x118u) ? (1u << (button - 0x110u)) : 0u;
    if (bit) {
        if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
            atomic_fetch_or_explicit(&w->input->buttons_mask, (uint64_t)bit, memory_order_acq_rel);
        } else {
            atomic_fetch_and_explicit(&w->input->buttons_mask, ~(uint64_t)bit, memory_order_acq_rel);
        }
    }
    atomic_store_explicit(&w->input->last_event_ns, hgfx_mono_ns(), memory_order_release);
    HgfxInputEvent ev = {0};
    ev.kind = HGFX_EVENT_MOUSE_BUTTON;
    ev.code = button;
    ev.value = state;
    ev.time_ms = time;
    hgfx_input_push_event(w->input, &ev);
}

static void ptr_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)p; (void)time;
    HgfxWindow *w = (HgfxWindow *)data;
    if (!w->input) return;
    int64_t v = (int64_t)value << 8;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        atomic_fetch_add_explicit(&w->input->wheel_y_fp16, v, memory_order_acq_rel);
    } else if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) {
        atomic_fetch_add_explicit(&w->input->wheel_x_fp16, v, memory_order_acq_rel);
    }
}

static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_value120(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static void ptr_axis_rel_dir(void *d, struct wl_pointer *p, uint32_t a, uint32_t r) { (void)d; (void)p; (void)a; (void)r; }

static const struct wl_pointer_listener g_pointer_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
    .axis_value120 = ptr_axis_value120,
    .axis_relative_direction = ptr_axis_rel_dir,
};

/* --- wl_keyboard --- */
static void kbd_keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd, uint32_t size) {
    (void)k;
    HgfxWindow *w = (HgfxWindow *)data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || fd < 0 || size == 0) {
        if (fd >= 0) close(fd);
        return;
    }
    /* Wayland v7 requires MAP_PRIVATE (never MAP_SHARED) */
    char *map_str = (char *)mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map_str == MAP_FAILED) return;

    if (!w->xkb_ctx) {
        w->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    }
    if (w->xkb_ctx) {
        struct xkb_keymap *km = xkb_keymap_new_from_string(
            w->xkb_ctx, map_str, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (km) {
            if (w->xkb_state) xkb_state_unref(w->xkb_state);
            if (w->xkb_keymap) xkb_keymap_unref(w->xkb_keymap);
            w->xkb_keymap = km;
            w->xkb_state = xkb_state_new(km);
        }
    }
    munmap(map_str, size);
}

static void kbd_enter(void *data, struct wl_keyboard *k, uint32_t serial,
                      struct wl_surface *s, struct wl_array *keys)
{
    (void)k; (void)serial; (void)s; (void)keys;
    HgfxWindow *w = (HgfxWindow *)data;
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_FOCUS;
        ev.value = 1u;
        ev.time_ms = now_ms();
        hgfx_input_push_event(w->input, &ev);
    }
}

static void kbd_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
    (void)k; (void)serial; (void)s;
    HgfxWindow *w = (HgfxWindow *)data;
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_FOCUS;
        ev.value = 0u;
        ev.time_ms = now_ms();
        hgfx_input_push_event(w->input, &ev);
    }
}

static void kbd_key(void *data, struct wl_keyboard *k, uint32_t serial,
                    uint32_t time, uint32_t key, uint32_t state)
{
    (void)k; (void)serial;
    HgfxWindow *w = (HgfxWindow *)data;
    if (!w->input) return;

    /* Raw Linux evdev scancode for WASD/gameplay; xkbcommon for text/chat */
    HgfxInputEvent ev = {0};
    ev.kind = (state == WL_KEYBOARD_KEY_STATE_PRESSED) ? HGFX_EVENT_KEY_DOWN : HGFX_EVENT_KEY_UP;
    ev.code = key;
    ev.value = state;
    ev.time_ms = time;
    hgfx_input_push_event(w->input, &ev);

    if (state == WL_KEYBOARD_KEY_STATE_PRESSED && w->xkb_state) {
        uint32_t cp = xkb_state_key_get_utf32(w->xkb_state, key + 8u);
        if (cp >= 0x20u && cp != 0x7Fu) {
            HgfxInputEvent tev = {0};
            tev.kind = HGFX_EVENT_TEXT_CHAR;
            tev.code = key;
            tev.value = cp;
            tev.time_ms = time;
            hgfx_input_push_event(w->input, &tev);
        }
    }
}

static void kbd_modifiers(void *data, struct wl_keyboard *k, uint32_t serial,
                          uint32_t mods_depressed, uint32_t mods_latched,
                          uint32_t mods_locked, uint32_t group)
{
    (void)k; (void)serial;
    HgfxWindow *w = (HgfxWindow *)data;
    if (w->xkb_state) {
        xkb_state_update_mask(w->xkb_state, mods_depressed, mods_latched, mods_locked, 0, 0, group);
    }
}

static void kbd_repeat_info(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) {
    (void)d; (void)k; (void)r; (void)dl;
}

static const struct wl_keyboard_listener g_keyboard_listener = {
    .keymap = kbd_keymap,
    .enter = kbd_enter,
    .leave = kbd_leave,
    .key = kbd_key,
    .modifiers = kbd_modifiers,
    .repeat_info = kbd_repeat_info,
};

/* --- wl_seat --- */
static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    HgfxWindow *w = (HgfxWindow *)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !w->pointer) {
        w->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(w->pointer, &g_pointer_listener, w);
        if (w->rel_ptr_mgr && !w->rel_ptr) {
            w->rel_ptr = zwp_relative_pointer_manager_v1_get_relative_pointer(w->rel_ptr_mgr, w->pointer);
            zwp_relative_pointer_v1_add_listener(w->rel_ptr, &g_rel_ptr_listener, w);
        }
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !w->keyboard) {
        w->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(w->keyboard, &g_keyboard_listener, w);
    }
}

static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }

static const struct wl_seat_listener g_seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

/* --- wl_registry --- */
static void registry_global(
    void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver)
{
    HgfxWindow *w = (HgfxWindow *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        w->compositor = (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4u ? ver : 4u);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        w->xdg_wm_base = (struct xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 2u ? ver : 2u);
        xdg_wm_base_add_listener(w->xdg_wm_base, &g_wm_base_listener, w);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !w->seat) {
        w->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, ver < 7u ? ver : 7u);
        wl_seat_add_listener(w->seat, &g_seat_listener, w);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        w->deco_mgr = (struct zxdg_decoration_manager_v1 *)wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u);
    } else if (strcmp(iface, zwp_relative_pointer_manager_v1_interface.name) == 0) {
        w->rel_ptr_mgr = (struct zwp_relative_pointer_manager_v1 *)wl_registry_bind(reg, name, &zwp_relative_pointer_manager_v1_interface, 1u);
    } else if (strcmp(iface, zwp_pointer_constraints_v1_interface.name) == 0) {
        w->ptr_constraints = (struct zwp_pointer_constraints_v1 *)wl_registry_bind(reg, name, &zwp_pointer_constraints_v1_interface, 1u);
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        w->frac_scale_mgr = (struct wp_fractional_scale_manager_v1 *)wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1u);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        w->viewporter = (struct wp_viewporter *)wl_registry_bind(reg, name, &wp_viewporter_interface, 1u);
    }
}

static void registry_global_remove(void *d, struct wl_registry *r, uint32_t n) {
    (void)d; (void)r; (void)n;
}

static const struct wl_registry_listener g_registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

HgfxWindow *hgfx_win_create(
    uint32_t width, uint32_t height, uint32_t flags,
    const char *title_utf8, HgfxInputState *input)
{
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        return NULL;
    }

    HgfxWindow *w = (HgfxWindow *)calloc(1, sizeof(HgfxWindow));
    if (!w) {
        wl_display_disconnect(dpy);
        return NULL;
    }
    w->display     = dpy;
    w->input       = input;
    w->logical_w   = width ? width : 1280u;
    w->logical_h   = height ? height : 720u;
    w->scale_x120  = 120u;
    w->refresh_mhz = 60000u;

    w->registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(w->registry, &g_registry_listener, w);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy); /* deliver seat capabilities */

    if (!w->compositor || !w->xdg_wm_base) {
        hgfx_win_destroy(w);
        return NULL;
    }

    w->surface = wl_compositor_create_surface(w->compositor);
    w->xdg_surface = xdg_wm_base_get_xdg_surface(w->xdg_wm_base, w->surface);
    xdg_surface_add_listener(w->xdg_surface, &g_xdg_surface_listener, w);

    w->xdg_toplevel = xdg_surface_get_toplevel(w->xdg_surface);
    xdg_toplevel_add_listener(w->xdg_toplevel, &g_xdg_toplevel_listener, w);
    xdg_toplevel_set_title(w->xdg_toplevel, title_utf8 ? title_utf8 : "hgfx");
    xdg_toplevel_set_app_id(w->xdg_toplevel, "ai.hirsel.gfx");

    if (w->deco_mgr) {
        w->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(w->deco_mgr, w->xdg_toplevel);
        zxdg_toplevel_decoration_v1_set_mode(w->deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    if (w->frac_scale_mgr) {
        w->frac_scale = wp_fractional_scale_manager_v1_get_fractional_scale(w->frac_scale_mgr, w->surface);
        wp_fractional_scale_v1_add_listener(w->frac_scale, &g_frac_scale_listener, w);
    }
    if (w->viewporter) {
        w->viewport = wp_viewporter_get_viewport(w->viewporter, w->surface);
        update_viewport(w);
    }
    if (flags & HGFX_FLAG_FULLSCREEN) {
        w->fullscreen = 1;
        xdg_toplevel_set_fullscreen(w->xdg_toplevel, NULL);
    }

    wl_surface_commit(w->surface);
    wl_display_roundtrip(dpy);
    return w;
}

void hgfx_win_destroy(HgfxWindow *w) {
    if (!w) return;
    if (w->locked_ptr) zwp_locked_pointer_v1_destroy(w->locked_ptr);
    if (w->rel_ptr) zwp_relative_pointer_v1_destroy(w->rel_ptr);
    if (w->frac_scale) wp_fractional_scale_v1_destroy(w->frac_scale);
    if (w->viewport) wp_viewport_destroy(w->viewport);
    if (w->deco) zxdg_toplevel_decoration_v1_destroy(w->deco);
    if (w->xdg_toplevel) xdg_toplevel_destroy(w->xdg_toplevel);
    if (w->xdg_surface) xdg_surface_destroy(w->xdg_surface);
    if (w->surface) wl_surface_destroy(w->surface);
    if (w->pointer) wl_pointer_destroy(w->pointer);
    if (w->keyboard) wl_keyboard_destroy(w->keyboard);
    if (w->seat) wl_seat_destroy(w->seat);
    if (w->deco_mgr) zxdg_decoration_manager_v1_destroy(w->deco_mgr);
    if (w->rel_ptr_mgr) zwp_relative_pointer_manager_v1_destroy(w->rel_ptr_mgr);
    if (w->ptr_constraints) zwp_pointer_constraints_v1_destroy(w->ptr_constraints);
    if (w->frac_scale_mgr) wp_fractional_scale_manager_v1_destroy(w->frac_scale_mgr);
    if (w->viewporter) wp_viewporter_destroy(w->viewporter);
    if (w->xdg_wm_base) xdg_wm_base_destroy(w->xdg_wm_base);
    if (w->compositor) wl_compositor_destroy(w->compositor);
    if (w->registry) wl_registry_destroy(w->registry);
    if (w->xkb_state) xkb_state_unref(w->xkb_state);
    if (w->xkb_keymap) xkb_keymap_unref(w->xkb_keymap);
    if (w->xkb_ctx) xkb_context_unref(w->xkb_ctx);
    if (w->display) wl_display_disconnect(w->display);
    free(w);
}

int32_t hgfx_win_poll(HgfxWindow *w) {
    if (!w || !w->display) return HGFX_OK;
    while (wl_display_prepare_read(w->display) != 0) {
        if (wl_display_dispatch_pending(w->display) < 0) {
            return HGFX_ERR_DEVICE_LOST;
        }
    }
    wl_display_flush(w->display);
    struct pollfd pfd;
    pfd.fd = wl_display_get_fd(w->display);
    pfd.events = POLLIN;
    pfd.revents = 0;
    if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
        wl_display_read_events(w->display);
    } else {
        wl_display_cancel_read(w->display);
    }
    if (wl_display_dispatch_pending(w->display) < 0) {
        return HGFX_ERR_DEVICE_LOST;
    }
    return HGFX_OK;
}

int32_t hgfx_win_set_fullscreen(HgfxWindow *w, uint32_t fullscreen) {
    if (!w || !w->xdg_toplevel) return HGFX_OK;
    w->fullscreen = fullscreen ? 1 : 0;
    if (w->fullscreen) {
        xdg_toplevel_set_fullscreen(w->xdg_toplevel, NULL);
    } else {
        xdg_toplevel_unset_fullscreen(w->xdg_toplevel);
    }
    wl_display_flush(w->display);
    return HGFX_OK;
}

int32_t hgfx_win_set_cursor_locked(HgfxWindow *w, uint32_t locked) {
    if (!w) return HGFX_OK;
    w->cursor_locked = locked ? 1 : 0;
    if (w->cursor_locked) {
        if (w->pointer && w->pointer_enter_serial) {
            wl_pointer_set_cursor(w->pointer, w->pointer_enter_serial, NULL, 0, 0);
        }
        if (w->ptr_constraints && w->pointer && w->surface && !w->locked_ptr) {
            /* PROSPECT §6: NULL region + PERSISTENT lifetime avoids compositor lock races */
            w->locked_ptr = zwp_pointer_constraints_v1_lock_pointer(
                w->ptr_constraints, w->surface, w->pointer, NULL,
                ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
        }
    } else {
        if (w->locked_ptr) {
            zwp_locked_pointer_v1_destroy(w->locked_ptr);
            w->locked_ptr = NULL;
        }
    }
    if (w->display) wl_display_flush(w->display);
    return HGFX_OK;
}

void hgfx_win_get_info(
    HgfxWindow *w, uint32_t *pixel_w, uint32_t *pixel_h,
    uint32_t *scale_x120, uint32_t *refresh_mhz, int *occluded, int *resized)
{
    if (!w) return;
    uint32_t sc = w->scale_x120 ? w->scale_x120 : 120u;
    if (pixel_w)     *pixel_w     = (w->logical_w * sc + 60u) / 120u;
    if (pixel_h)     *pixel_h     = (w->logical_h * sc + 60u) / 120u;
    if (scale_x120)  *scale_x120  = sc;
    if (refresh_mhz) *refresh_mhz = w->refresh_mhz;
    if (occluded)    *occluded    = w->occluded;
    if (resized) {
        *resized = w->resized;
        w->resized = 0;
    }
}

struct wl_display *hgfx_win_wayland_display(HgfxWindow *w) {
    return w ? w->display : NULL;
}

struct wl_surface *hgfx_win_wayland_surface(HgfxWindow *w) {
    return w ? w->surface : NULL;
}
