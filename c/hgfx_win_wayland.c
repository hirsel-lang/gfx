#define _GNU_SOURCE
#include "hgfx_display_layout.h"
#include "hgfx_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static char g_last_create_error[256];
static uint32_t g_last_create_error_len = 0u;

void hgfx_clear_create_error(void) {
    g_last_create_error[0] = '\0';
    g_last_create_error_len = 0u;
}

void hgfx_set_create_error(const char *msg) {
    if (!msg || !msg[0]) {
        hgfx_clear_create_error();
        return;
    }
    size_t n = strlen(msg);
    if (n >= sizeof(g_last_create_error)) n = sizeof(g_last_create_error) - 1u;
    memcpy(g_last_create_error, msg, n);
    g_last_create_error[n] = '\0';
    g_last_create_error_len = (uint32_t)n;
}

int32_t hgfx_last_create_error(uint8_t *out, uint64_t out_len) {
    if (!out || out_len == 0u || g_last_create_error_len == 0u) return 0;
    uint64_t n = g_last_create_error_len;
    if (n > out_len) n = out_len;
    memcpy(out, g_last_create_error, (size_t)n);
    return (int32_t)n;
}

uint32_t hgfx_is_initial_thread(void) {
#if defined(__linux__)
    return syscall(SYS_gettid) == syscall(SYS_getpid) ? 1u : 0u;
#else
    return 0u;
#endif
}

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "wayland_gen/xdg-shell-client-protocol.h"
#include "wayland_gen/xdg-decoration-unstable-v1-client-protocol.h"
#include "wayland_gen/relative-pointer-unstable-v1-client-protocol.h"
#include "wayland_gen/pointer-constraints-unstable-v1-client-protocol.h"
#include "wayland_gen/cursor-shape-v1-client-protocol.h"
#include "wayland_gen/fractional-scale-v1-client-protocol.h"
#include "wayland_gen/viewporter-client-protocol.h"

/*
 * Direct Wayland client shim (zero SDL3, zero libdecor, zero dlopen).
 *
 * Implements PROSPECT-DIRECT-METAL-VULKAN §6 quirks:
 *   - zwp_relative_pointer_v1 unaccelerated deltas -> atomic fixed-point
 *   - zwp_pointer_constraints_v1 lock_pointer with NULL region + PERSISTENT
 *   - wp_fractional_scale_v1 + wp_viewporter, with wl_output integer scaling
 *   - zxdg_decoration_manager_v1 server-side decorations
 *   - wl_keyboard MAP_PRIVATE keymap -> libxkbcommon + raw evdev scancodes
 *   - NEVER binds wp_tearing_control_v1 (owned exclusively by Vulkan WSI)
 *   - wl_data_device CLIPBOARD selection: a wl_data_source served from hgfx_win_poll, and
 *     the selection wl_data_offer read through a pipe
 */

/* The clipboard read gives up when the owner sends nothing for this long. */
#define HGFX_CLIPBOARD_IDLE_MS 2000

static const char *const g_text_mimes[] = { "text/plain;charset=utf-8", "text/plain" };
#define TEXT_MIME_COUNT 2u

/* A wl_data_offer's advertised text types: bit i set for g_text_mimes[i]. */
struct HgfxOffer {
    uint32_t text_mimes;
};

/* One pending wl_data_source.send: the text still to write to a non-blocking pipe. */
struct HgfxSend {
    struct HgfxSend *next;
    int fd;
    uint8_t *data;
    uint64_t len, off;
};

/* wl_output state; geometry, mode and scale apply together on done. */
struct HgfxOutputState {
    int32_t  x, y, transform, scale;
    uint32_t mode_w, mode_h, refresh_mhz;
};

struct HgfxOutput {
    HgfxWindow *window;
    struct HgfxOutput *next;
    struct wl_output *output;
    uint32_t name;
    struct HgfxOutputState pending;
    struct HgfxOutputState state;
    int ready; /* a done has arrived */
    int entered;
};

struct HgfxWindow {
    struct wl_display    *display;
    struct wl_registry   *registry;
    struct wl_compositor *compositor;
    struct wl_surface    *surface;
    struct wl_seat       *seat;
    struct wl_pointer    *pointer;
    struct wl_keyboard   *keyboard;
    struct wl_shm        *shm;
    struct wl_surface    *cursor_surface;
    struct wl_buffer     *cursor_buffer;
    struct wp_cursor_shape_manager_v1 *cursor_shape_mgr;
    struct wp_cursor_shape_device_v1  *cursor_shape;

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
    struct HgfxOutput *outputs;

    struct wl_data_device_manager *data_mgr;
    struct wl_data_device         *data_device;
    struct wl_data_offer          *selection;   /* the current selection's offer, or NULL */
    struct wl_data_source         *source;      /* our clipboard source while it is live */
    uint8_t  *source_text;
    uint64_t  source_len;
    struct HgfxSend *sends;
    uint32_t  input_serial;   /* the latest keyboard or pointer button serial */
    int       have_serial;
    int       keyboard_focused;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap  *xkb_keymap;
    struct xkb_state   *xkb_state;

    HgfxInputState *input;

    uint32_t logical_w;
    uint32_t logical_h;
    uint32_t pending_w;
    uint32_t pending_h;
    uint32_t want_w; /* windowed size asked for by hgfx_win_place, until a configure applies it */
    uint32_t want_h;
    uint32_t scale_x120;
    int32_t  buffer_scale;
    int      have_fractional_scale;
    uint32_t refresh_mhz;
    int      configured;
    int      closed;
    int      resized;
    int      occluded;
    int      fullscreen; /* the last configure's states */
    int      maximized;
    int      cursor_locked;
    int      pointer_focused;
    int      pointer_capture_active;
    uint64_t pointer_button_ms;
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

static uint32_t pixel_extent(uint32_t logical, uint32_t scale_x120) {
    return (uint32_t)(((uint64_t)logical * scale_x120 + 60u) / 120u);
}

static void window_resized(HgfxWindow *w) {
    w->resized = 1;
    update_viewport(w);
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_RESIZE;
        ev.code = pixel_extent(w->logical_w, w->scale_x120);
        ev.value = pixel_extent(w->logical_h, w->scale_x120);
        ev.time_ms = now_ms();
        hgfx_input_push_event(w->input, &ev);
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
        window_resized(w);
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
    (void)tl;
    HgfxWindow *w = (HgfxWindow *)data;
    int tiled = 0;
    w->fullscreen = w->maximized = 0;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == XDG_TOPLEVEL_STATE_FULLSCREEN) w->fullscreen = 1;
        else if (*state == XDG_TOPLEVEL_STATE_MAXIMIZED) w->maximized = 1;
        else if (*state >= XDG_TOPLEVEL_STATE_TILED_LEFT && *state <= XDG_TOPLEVEL_STATE_TILED_BOTTOM)
            tiled = 1;
    }
    /* xdg_toplevel.configure: in the fullscreen, maximized and tiled states the size is a
     * bound; a floating window may pick its own size, so a placed size wins over the hint. */
    if ((w->fullscreen || w->maximized || tiled) && width > 0 && height > 0) {
        w->pending_w = (uint32_t)width;
        w->pending_h = (uint32_t)height;
    } else if (!w->fullscreen && !w->maximized && !tiled && w->want_w > 0) {
        w->pending_w = w->want_w;
        w->pending_h = w->want_h;
        w->want_w = w->want_h = 0u;
    } else if (width > 0 && height > 0) {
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

/* --- Surface scaling --- */
static void set_scale(HgfxWindow *w, uint32_t scale_x120, int32_t buffer_scale) {
    if (w->buffer_scale != buffer_scale) {
        w->buffer_scale = buffer_scale;
        if (wl_surface_get_version(w->surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
            wl_surface_set_buffer_scale(w->surface, buffer_scale);
        }
    }
    if (w->scale_x120 != scale_x120) {
        w->scale_x120 = scale_x120;
        window_resized(w);
    }
}

static void update_output_scale(HgfxWindow *w) {
    if (w->have_fractional_scale) return;
    int32_t scale = 1;
    for (struct HgfxOutput *out = w->outputs; out; out = out->next) {
        if (out->entered && out->state.scale > scale) scale = out->state.scale;
    }
    set_scale(w, (uint32_t)scale * 120u, scale);
}

static void frac_scale_preferred(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    (void)fs;
    HgfxWindow *w = (HgfxWindow *)data;
    if (scale > 0) {
        /* Fractional scaling uses buffer scale 1, even for an integral preference. */
        w->have_fractional_scale = 1;
        set_scale(w, scale, 1);
    }
}

static const struct wp_fractional_scale_v1_listener g_frac_scale_listener = {
    .preferred_scale = frac_scale_preferred,
};

static void output_geometry(void *data, struct wl_output *output, int32_t x, int32_t y,
                            int32_t width, int32_t height, int32_t subpixel,
                            const char *make, const char *model, int32_t transform) {
    (void)output; (void)width; (void)height; (void)subpixel; (void)make; (void)model;
    struct HgfxOutput *out = data;
    out->pending.x = x;
    out->pending.y = y;
    out->pending.transform = transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh) {
    (void)output;
    struct HgfxOutput *out = data;
    /* The current mode is the last one sent with the current flag. */
    if (!(flags & WL_OUTPUT_MODE_CURRENT) || width <= 0 || height <= 0) return;
    out->pending.mode_w = (uint32_t)width;
    out->pending.mode_h = (uint32_t)height;
    out->pending.refresh_mhz = refresh > 0 ? (uint32_t)refresh : 0u;
}

static void output_scale(void *data, struct wl_output *output, int32_t scale) {
    (void)output;
    struct HgfxOutput *out = data;
    if (scale > 0 && (uint32_t)scale <= UINT32_MAX / 120u) out->pending.scale = scale;
}

static void output_done(void *data, struct wl_output *output) {
    (void)output;
    struct HgfxOutput *out = data;
    out->state = out->pending;
    out->ready = 1;
    if (out->entered) update_output_scale(out->window);
}

static const struct wl_output_listener g_output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
};

static void destroy_output(struct HgfxOutput *out) {
    if (wl_output_get_version(out->output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
        wl_output_release(out->output);
    } else {
        wl_output_destroy(out->output);
    }
    free(out);
}

static void surface_output(HgfxWindow *w, struct wl_output *output, int entered) {
    for (struct HgfxOutput *out = w->outputs; out; out = out->next) {
        if (out->output == output) {
            out->entered = entered;
            update_output_scale(w);
            return;
        }
    }
}

static void surface_enter(void *data, struct wl_surface *surface, struct wl_output *output) {
    (void)surface;
    surface_output(data, output, 1);
}

static void surface_leave(void *data, struct wl_surface *surface, struct wl_output *output) {
    (void)surface;
    surface_output(data, output, 0);
}

static const struct wl_surface_listener g_surface_listener = {
    .enter = surface_enter,
    .leave = surface_leave,
};

static void pointer_boundary(HgfxWindow *w) {
    if (!w->input) return;
    uint32_t flags = w->pointer_focused ? HGFX_POINTER_FOCUSED : 0u;
    if (w->pointer_focused && w->pointer_capture_active) flags |= HGFX_POINTER_CAPTURED;
    hgfx_pointer_boundary(w->input, flags, 0);
}

static uint64_t pointer_button_ns(HgfxWindow *w, uint32_t ms) {
    /* wl_pointer time has its own origin; only earlier button times can
     * anchor this modulo-2^32 timestamp. */
    uint64_t last_ms = w->pointer_button_ms;
    uint64_t near = (last_ms & ~UINT64_C(0xffffffff)) | ms;
    if (last_ms != 0 && near + UINT64_C(0x80000000) < last_ms)
        near += UINT64_C(0x100000000);
    else if (near > last_ms + UINT64_C(0x80000000) && near >= UINT64_C(0x100000000))
        near -= UINT64_C(0x100000000);
    w->pointer_button_ms = near;
    return near * 1000000u;
}

static void pointer_locked(void *data, struct zwp_locked_pointer_v1 *ptr) {
    (void)ptr;
    HgfxWindow *w = data;
    w->pointer_capture_active = 1;
    pointer_boundary(w);
}

static void pointer_unlocked(void *data, struct zwp_locked_pointer_v1 *ptr) {
    (void)ptr;
    HgfxWindow *w = data;
    w->pointer_capture_active = 0;
    pointer_boundary(w);
}

static const struct zwp_locked_pointer_v1_listener locked_listener = {
    .locked = pointer_locked,
    .unlocked = pointer_unlocked,
};

/* --- zwp_relative_pointer_v1 --- */
static void rel_ptr_motion(
    void *data, struct zwp_relative_pointer_v1 *rp,
    uint32_t utime_hi, uint32_t utime_lo,
    wl_fixed_t dx, wl_fixed_t dy,
    wl_fixed_t dx_unaccel, wl_fixed_t dy_unaccel)
{
    (void)rp; (void)dx; (void)dy;
    HgfxWindow *w = (HgfxWindow *)data;
    if (!w->input) return;
    /* wl_fixed_t is 24.8 signed fixed point; shift << 8 to convert to 16.16 */
    int64_t adx = (int64_t)dx_unaccel * 256;
    int64_t ady = (int64_t)dy_unaccel * 256;
    atomic_fetch_add_explicit(&w->input->dx_fp16, adx, memory_order_acq_rel);
    atomic_fetch_add_explicit(&w->input->dy_fp16, ady, memory_order_acq_rel);
    atomic_store_explicit(&w->input->last_event_ns, hgfx_mono_ns(), memory_order_release);
    uint64_t time_us = ((uint64_t)utime_hi << 32) | utime_lo;
    hgfx_pointer_push(w->input, (HgfxPointerSample){
        .kind = HGFX_POINTER_MOTION,
        .flags = HGFX_POINTER_RAW | HGFX_POINTER_CLOCK_WAYLAND_RELATIVE,
        .time_ns = time_us * 1000u, .dx_fp16 = adx, .dy_fp16 = ady,
    }, HGFX_POINTER_FOCUSED);
}

static const struct zwp_relative_pointer_v1_listener g_rel_ptr_listener = {
    .relative_motion = rel_ptr_motion,
};

/* --- Cursor and pointer constraint --- */
static void create_cursor_surface(HgfxWindow *w) {
    if (!w->shm) return;
    static const char arrow[][13] = {
        "X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X",
        "X......X", "X.......X", "X........X", "X.....XXXXX", "X..X..X",
        "X.X X..X", "XX  X..X", "X    X..X", "     X..X", "      XX",
    };
    enum { width = sizeof(arrow[0]) - 1, height = sizeof(arrow) / sizeof(arrow[0]),
           stride = width * sizeof(uint32_t), bytes = stride * height };
    int fd = memfd_create("hgfx-cursor", MFD_CLOEXEC);
    if (fd < 0) return;
    if (ftruncate(fd, bytes) < 0) {
        close(fd);
        return;
    }
    uint32_t *pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return;
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (arrow[y][x] == 'X') pixels[y * width + x] = 0xff000000u;
            if (arrow[y][x] == '.') pixels[y * width + x] = 0xffffffffu;
        }
    }
    munmap(pixels, bytes);

    struct wl_shm_pool *pool = wl_shm_create_pool(w->shm, fd, bytes);
    close(fd);
    if (!pool) return;
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
                                                         WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!buffer) return;
    w->cursor_surface = wl_compositor_create_surface(w->compositor);
    if (!w->cursor_surface) {
        wl_buffer_destroy(buffer);
        return;
    }
    w->cursor_buffer = buffer;
}

static void update_cursor(HgfxWindow *w) {
    if (!w->pointer_focused) return;
    uint32_t serial = w->pointer_enter_serial;
    if (w->cursor_locked) {
        wl_pointer_set_cursor(w->pointer, serial, NULL, 0, 0);
    } else if (w->cursor_shape) {
        wp_cursor_shape_device_v1_set_shape(w->cursor_shape, serial,
                                           WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    } else {
        if (!w->cursor_surface) create_cursor_surface(w);
        if (!w->cursor_surface) return;
        wl_pointer_set_cursor(w->pointer, serial, w->cursor_surface, 0, 0);
        wl_surface_attach(w->cursor_surface, w->cursor_buffer, 0, 0);
        wl_surface_damage(w->cursor_surface, 0, 0, INT32_MAX, INT32_MAX);
        wl_surface_commit(w->cursor_surface);
    }
}

static void update_pointer_constraint(HgfxWindow *w) {
    if (w->cursor_locked) {
        if (w->ptr_constraints && w->pointer && w->surface && !w->locked_ptr) {
            w->locked_ptr = zwp_pointer_constraints_v1_lock_pointer(
                w->ptr_constraints, w->surface, w->pointer, NULL,
                ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
            if (w->locked_ptr)
                zwp_locked_pointer_v1_add_listener(w->locked_ptr, &locked_listener, w);
        }
    } else if (w->locked_ptr) {
        zwp_locked_pointer_v1_destroy(w->locked_ptr);
        w->locked_ptr = NULL;
        w->pointer_capture_active = 0;
        pointer_boundary(w);
    }
}

/* --- wl_pointer --- */
static void pointer_position(HgfxWindow *w, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    if (!w->input) return;
    HgfxInputEvent ev = {0};
    ev.kind = HGFX_EVENT_MOUSE_POS;
    ev.code = (uint32_t)(int32_t)wl_fixed_to_double(sx);
    ev.value = (uint32_t)(int32_t)wl_fixed_to_double(sy);
    ev.time_ms = time;
    hgfx_input_push_event(w->input, &ev);
}

static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial,
                      struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)p;
    HgfxWindow *w = (HgfxWindow *)data;
    if (s != w->surface) return;
    w->pointer_focused = 1;
    pointer_boundary(w);
    w->pointer_enter_serial = serial;
    pointer_position(w, now_ms(), sx, sy);
    update_cursor(w);
}

static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)p; (void)serial;
    HgfxWindow *w = (HgfxWindow *)data;
    if (s == w->surface) {
        w->pointer_focused = 0;
        pointer_boundary(w);
    }
}

static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p;
    pointer_position(data, time, sx, sy);
}

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial,
                       uint32_t time, uint32_t button, uint32_t state)
{
    (void)p;
    HgfxWindow *w = (HgfxWindow *)data;
    w->input_serial = serial;
    w->have_serial = 1;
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
    hgfx_pointer_push(w->input, (HgfxPointerSample){
        .kind = HGFX_POINTER_BUTTON, .code = button, .value = state,
        .flags = HGFX_POINTER_CLOCK_WAYLAND_BUTTON, .time_ns = pointer_button_ns(w, time),
    }, HGFX_POINTER_FOCUSED);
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
    (void)k; (void)s; (void)keys;
    HgfxWindow *w = (HgfxWindow *)data;
    w->keyboard_focused = 1;
    w->input_serial = serial;
    w->have_serial = 1;
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_FOCUS;
        ev.value = 1u;
        ev.time_ms = now_ms();
        hgfx_input_push_event(w->input, &ev);
    }
}

static void drop_selection(HgfxWindow *w);

static void kbd_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
    (void)k; (void)serial; (void)s;
    HgfxWindow *w = (HgfxWindow *)data;
    /* wl_data_device.selection: the offer is valid only until keyboard focus leaves. Our own
     * source stays live and keeps serving sends. */
    w->keyboard_focused = 0;
    drop_selection(w);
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
    (void)k;
    HgfxWindow *w = (HgfxWindow *)data;
    w->input_serial = serial;
    w->have_serial = 1;
    if (!w->input) return;

    /* Raw Linux evdev scancode for key events, xkbcommon for text events */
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

/* --- Clipboard: wl_data_device, wl_data_offer, wl_data_source --- */
static void destroy_offer(struct wl_data_offer *offer) {
    if (!offer) return;
    free(wl_data_offer_get_user_data(offer));
    wl_data_offer_destroy(offer);
}

static void drop_selection(HgfxWindow *w) {
    destroy_offer(w->selection);
    w->selection = NULL;
}

static void offer_offer(void *data, struct wl_data_offer *offer, const char *mime) {
    (void)offer;
    struct HgfxOffer *o = data;
    if (!o) return;
    for (uint32_t i = 0u; i < TEXT_MIME_COUNT; ++i) {
        if (strcmp(mime, g_text_mimes[i]) == 0) o->text_mimes |= 1u << i;
    }
}

static void offer_source_actions(void *d, struct wl_data_offer *o, uint32_t a) {
    (void)d; (void)o; (void)a;
}

static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) {
    (void)d; (void)o; (void)a;
}

static const struct wl_data_offer_listener g_offer_listener = {
    .offer = offer_offer,
    .source_actions = offer_source_actions,
    .action = offer_action,
};

static void device_data_offer(void *data, struct wl_data_device *dev, struct wl_data_offer *offer) {
    (void)data; (void)dev;
    /* The mime types follow at once. Without memory for them the offer reads as no text. */
    wl_data_offer_add_listener(offer, &g_offer_listener, calloc(1, sizeof(struct HgfxOffer)));
}

/* The window takes no drops: a drag-and-drop offer is destroyed as it enters. */
static void device_enter(void *data, struct wl_data_device *dev, uint32_t serial,
                         struct wl_surface *s, wl_fixed_t x, wl_fixed_t y,
                         struct wl_data_offer *offer) {
    (void)data; (void)dev; (void)serial; (void)s; (void)x; (void)y;
    destroy_offer(offer);
}

static void device_leave(void *d, struct wl_data_device *dev) { (void)d; (void)dev; }

static void device_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x,
                          wl_fixed_t y) {
    (void)d; (void)dev; (void)t; (void)x; (void)y;
}

static void device_drop(void *d, struct wl_data_device *dev) { (void)d; (void)dev; }

static void device_selection(void *data, struct wl_data_device *dev, struct wl_data_offer *offer) {
    (void)dev;
    HgfxWindow *w = data;
    drop_selection(w);
    w->selection = offer;
}

static const struct wl_data_device_listener g_data_device_listener = {
    .data_offer = device_data_offer,
    .enter = device_enter,
    .leave = device_leave,
    .motion = device_motion,
    .drop = device_drop,
    .selection = device_selection,
};

/* Writes to a pipe whose reader may have gone, without letting SIGPIPE end the process: the
 * signal is blocked on this thread around the write, and one the write raised is consumed
 * before the old mask returns, unless one was already pending. */
static ssize_t write_no_sigpipe(int fd, const uint8_t *buf, size_t len) {
    sigset_t pipe_set, old_mask, pending;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    sigpending(&pending);
    int was_pending = sigismember(&pending, SIGPIPE) == 1;
    pthread_sigmask(SIG_BLOCK, &pipe_set, &old_mask);
    ssize_t n = write(fd, buf, len);
    int err = errno;
    if (n < 0 && err == EPIPE && !was_pending) {
        const struct timespec zero = {0, 0};
        sigtimedwait(&pipe_set, NULL, &zero);
    }
    pthread_sigmask(SIG_SETMASK, &old_mask, NULL);
    errno = err;
    return n;
}

/* Writes what each pending send can take now, and closes the finished and failed ones. */
static void pump_sends(HgfxWindow *w) {
    for (struct HgfxSend **link = &w->sends; *link;) {
        struct HgfxSend *s = *link;
        int done = 0;
        while (s->off < s->len) {
            ssize_t n = write_no_sigpipe(s->fd, s->data + s->off, (size_t)(s->len - s->off));
            if (n > 0) {
                s->off += (uint64_t)n;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                done = !(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK));
                break;
            }
        }
        if (s->off == s->len) done = 1;
        if (done) {
            close(s->fd);
            free(s->data);
            *link = s->next;
            free(s);
        } else {
            link = &s->next;
        }
    }
}

static void destroy_source(HgfxWindow *w) {
    if (w->source) wl_data_source_destroy(w->source);
    w->source = NULL;
    free(w->source_text);
    w->source_text = NULL;
    w->source_len = 0u;
}

static void source_target(void *d, struct wl_data_source *s, const char *m) {
    (void)d; (void)s; (void)m;
}

/* wl_data_source.send: queue the text for the fd; hgfx_win_poll writes it without blocking. */
static void source_send(void *data, struct wl_data_source *src, const char *mime, int32_t fd) {
    (void)mime;
    HgfxWindow *w = data;
    struct HgfxSend *s = NULL;
    if (src == w->source && fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK) == 0)
        s = calloc(1, sizeof(*s));
    if (s && w->source_len) {
        s->data = malloc(w->source_len);
        if (!s->data) {
            free(s);
            s = NULL;
        } else {
            memcpy(s->data, w->source_text, w->source_len);
        }
    }
    if (!s) {
        close(fd);
        return;
    }
    s->fd = fd;
    s->len = w->source_len;
    s->next = w->sends;
    w->sends = s;
    pump_sends(w);
}

static void source_cancelled(void *data, struct wl_data_source *src) {
    HgfxWindow *w = data;
    if (src == w->source) destroy_source(w);
    else wl_data_source_destroy(src);
}

static void source_dnd_drop_performed(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void source_dnd_finished(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void source_action(void *d, struct wl_data_source *s, uint32_t a) {
    (void)d; (void)s; (void)a;
}

static const struct wl_data_source_listener g_source_listener = {
    .target = source_target,
    .send = source_send,
    .cancelled = source_cancelled,
    .dnd_drop_performed = source_dnd_drop_performed,
    .dnd_finished = source_dnd_finished,
    .action = source_action,
};

static void add_data_device(HgfxWindow *w) {
    if (w->data_mgr && w->seat && !w->data_device) {
        w->data_device = wl_data_device_manager_get_data_device(w->data_mgr, w->seat);
        if (w->data_device)
            wl_data_device_add_listener(w->data_device, &g_data_device_listener, w);
    }
}

static void destroy_clipboard(HgfxWindow *w) {
    while (w->sends) {
        struct HgfxSend *s = w->sends;
        w->sends = s->next;
        close(s->fd);
        free(s->data);
        free(s);
    }
    destroy_source(w);
    drop_selection(w);
    if (w->data_device) {
        if (wl_data_device_get_version(w->data_device) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
            wl_data_device_release(w->data_device);
        else
            wl_data_device_destroy(w->data_device);
        w->data_device = NULL;
    }
    if (w->data_mgr) wl_data_device_manager_destroy(w->data_mgr);
    w->data_mgr = NULL;
}

/* --- wl_seat --- */
static void add_cursor_shape(HgfxWindow *w) {
    if (w->pointer && w->cursor_shape_mgr && !w->cursor_shape) {
        w->cursor_shape = wp_cursor_shape_manager_v1_get_pointer(w->cursor_shape_mgr, w->pointer);
        if (w->cursor_shape && !w->cursor_locked) update_cursor(w);
    }
}

static void destroy_pointer(HgfxWindow *w) {
    w->pointer_focused = 0;
    w->pointer_capture_active = 0;
    pointer_boundary(w);
    if (w->locked_ptr) {
        zwp_locked_pointer_v1_destroy(w->locked_ptr);
        w->locked_ptr = NULL;
    }
    if (w->rel_ptr) {
        zwp_relative_pointer_v1_destroy(w->rel_ptr);
        w->rel_ptr = NULL;
    }
    if (w->cursor_shape) {
        wp_cursor_shape_device_v1_destroy(w->cursor_shape);
        w->cursor_shape = NULL;
    }
    if (w->cursor_surface) {
        wl_surface_destroy(w->cursor_surface);
        wl_buffer_destroy(w->cursor_buffer);
        w->cursor_surface = NULL;
        w->cursor_buffer = NULL;
    }
    if (w->pointer) {
        if (wl_pointer_get_version(w->pointer) >= WL_POINTER_RELEASE_SINCE_VERSION) {
            wl_pointer_release(w->pointer);
        } else {
            wl_pointer_destroy(w->pointer);
        }
        w->pointer = NULL;
    }
}

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    HgfxWindow *w = (HgfxWindow *)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !w->pointer) {
        w->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(w->pointer, &g_pointer_listener, w);
        add_cursor_shape(w);
        if (w->rel_ptr_mgr && !w->rel_ptr) {
            w->rel_ptr = zwp_relative_pointer_manager_v1_get_relative_pointer(w->rel_ptr_mgr, w->pointer);
            zwp_relative_pointer_v1_add_listener(w->rel_ptr, &g_rel_ptr_listener, w);
        }
        update_pointer_constraint(w);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && w->pointer) {
        destroy_pointer(w);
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
    } else if (strcmp(iface, wl_shm_interface.name) == 0 && !w->shm) {
        w->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1u);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && ver >= WL_OUTPUT_SCALE_SINCE_VERSION) {
        struct HgfxOutput *out = calloc(1, sizeof(*out));
        if (!out) return;
        out->output = wl_registry_bind(reg, name, &wl_output_interface, ver < 3u ? ver : 3u);
        if (!out->output) {
            free(out);
            return;
        }
        out->window = w;
        out->name = name;
        out->state.scale = out->pending.scale = 1;
        out->next = w->outputs;
        w->outputs = out;
        wl_output_add_listener(out->output, &g_output_listener, out);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        w->xdg_wm_base = (struct xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 2u ? ver : 2u);
        xdg_wm_base_add_listener(w->xdg_wm_base, &g_wm_base_listener, w);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !w->seat) {
        w->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, ver < 7u ? ver : 7u);
        wl_seat_add_listener(w->seat, &g_seat_listener, w);
        add_data_device(w);
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0 && !w->data_mgr) {
        w->data_mgr = wl_registry_bind(reg, name, &wl_data_device_manager_interface,
                                       ver < 3u ? ver : 3u);
        add_data_device(w);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        w->deco_mgr = (struct zxdg_decoration_manager_v1 *)wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u);
    } else if (strcmp(iface, zwp_relative_pointer_manager_v1_interface.name) == 0) {
        w->rel_ptr_mgr = (struct zwp_relative_pointer_manager_v1 *)wl_registry_bind(reg, name, &zwp_relative_pointer_manager_v1_interface, 1u);
    } else if (strcmp(iface, zwp_pointer_constraints_v1_interface.name) == 0) {
        w->ptr_constraints = (struct zwp_pointer_constraints_v1 *)wl_registry_bind(reg, name, &zwp_pointer_constraints_v1_interface, 1u);
    } else if (strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0 && !w->cursor_shape_mgr) {
        w->cursor_shape_mgr = wl_registry_bind(reg, name, &wp_cursor_shape_manager_v1_interface, 1u);
        add_cursor_shape(w);
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        w->frac_scale_mgr = (struct wp_fractional_scale_manager_v1 *)wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1u);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        w->viewporter = (struct wp_viewporter *)wl_registry_bind(reg, name, &wp_viewporter_interface, 1u);
    }
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    HgfxWindow *w = data;
    for (struct HgfxOutput **link = &w->outputs; *link; link = &(*link)->next) {
        struct HgfxOutput *out = *link;
        if (out->name != name) continue;
        *link = out->next;
        int entered = out->entered;
        destroy_output(out);
        if (entered) update_output_scale(w);
        return;
    }
}

static const struct wl_registry_listener g_registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

HgfxWindow *hgfx_win_create(
    uint32_t width, uint32_t height,
    const char *title_utf8, HgfxInputState *input)
{
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        hgfx_set_create_error(
            "gfx: cannot connect to Wayland display (WAYLAND_DISPLAY is unset or unreachable)");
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
    w->buffer_scale = 1;
    w->refresh_mhz = 60000u;

    w->registry = wl_display_get_registry(dpy);
    wl_registry_add_listener(w->registry, &g_registry_listener, w);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy); /* deliver seat capabilities */

    if (!w->compositor || !w->xdg_wm_base) {
        if (!w->compositor && !w->xdg_wm_base) {
            hgfx_set_create_error(
                "gfx: Wayland compositor is missing required globals (wl_compositor, xdg_wm_base)");
        } else if (!w->compositor) {
            hgfx_set_create_error(
                "gfx: Wayland compositor is missing required global (wl_compositor)");
        } else {
            hgfx_set_create_error(
                "gfx: Wayland compositor is missing required global (xdg_wm_base)");
        }
        hgfx_win_destroy(w);
        return NULL;
    }

    w->surface = wl_compositor_create_surface(w->compositor);
    wl_surface_add_listener(w->surface, &g_surface_listener, w);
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
    wl_surface_commit(w->surface);
    wl_display_roundtrip(dpy);
    return w;
}

void hgfx_win_destroy(HgfxWindow *w) {
    if (!w) return;
    destroy_clipboard(w);
    destroy_pointer(w);
    if (w->frac_scale) wp_fractional_scale_v1_destroy(w->frac_scale);
    if (w->viewport) wp_viewport_destroy(w->viewport);
    if (w->deco) zxdg_toplevel_decoration_v1_destroy(w->deco);
    if (w->xdg_toplevel) xdg_toplevel_destroy(w->xdg_toplevel);
    if (w->xdg_surface) xdg_surface_destroy(w->xdg_surface);
    if (w->surface) wl_surface_destroy(w->surface);
    if (w->keyboard) wl_keyboard_destroy(w->keyboard);
    if (w->seat) wl_seat_destroy(w->seat);
    if (w->deco_mgr) zxdg_decoration_manager_v1_destroy(w->deco_mgr);
    if (w->rel_ptr_mgr) zwp_relative_pointer_manager_v1_destroy(w->rel_ptr_mgr);
    if (w->ptr_constraints) zwp_pointer_constraints_v1_destroy(w->ptr_constraints);
    if (w->cursor_shape_mgr) wp_cursor_shape_manager_v1_destroy(w->cursor_shape_mgr);
    if (w->frac_scale_mgr) wp_fractional_scale_manager_v1_destroy(w->frac_scale_mgr);
    if (w->viewporter) wp_viewporter_destroy(w->viewporter);
    if (w->xdg_wm_base) xdg_wm_base_destroy(w->xdg_wm_base);
    while (w->outputs) {
        struct HgfxOutput *out = w->outputs;
        w->outputs = out->next;
        destroy_output(out);
    }
    if (w->shm) wl_shm_destroy(w->shm);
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
    pump_sends(w);
    return HGFX_OK;
}

static struct HgfxOutput *find_output(HgfxWindow *w, uint32_t id) {
    for (struct HgfxOutput *out = w->outputs; out; out = out->next) {
        if (out->ready && out->name == id) return out;
    }
    return NULL;
}

/* The current mode in the output's own orientation: a 90 or 270 degree transform swaps it. */
static void output_extent(const struct HgfxOutput *out, uint32_t *w, uint32_t *h) {
    int swap = (out->state.transform & 1) != 0;
    *w = swap ? out->state.mode_h : out->state.mode_w;
    *h = swap ? out->state.mode_w : out->state.mode_h;
}

int32_t hgfx_win_get_displays(HgfxWindow *w, HgfxDisplay **out_displays) {
    *out_displays = NULL;
    uint32_t count = 0u;
    for (struct HgfxOutput *out = w->outputs; out; out = out->next) count += out->ready ? 1u : 0u;
    if (count == 0u) return 0;
    HgfxDisplay *d = calloc(count, sizeof(*d));
    if (!d) return HGFX_ERR_OOM;
    uint32_t i = 0u;
    for (struct HgfxOutput *out = w->outputs; out; out = out->next) {
        if (!out->ready) continue;
        uint32_t scale = out->state.scale > 0 ? (uint32_t)out->state.scale : 1u;
        output_extent(out, &d[i].pixel_w, &d[i].pixel_h);
        d[i].id = out->name;
        d[i].x = out->state.x;
        d[i].y = out->state.y;
        /* wl_output.scale is an integer; under fractional scaling the logical size is
         * the compositor's, which wl_output does not report. */
        d[i].logical_w = d[i].pixel_w / scale;
        d[i].logical_h = d[i].pixel_h / scale;
        d[i].scale_x120 = scale * 120u;
        d[i].refresh_mhz = out->state.refresh_mhz;
        d[i].primary = 0u; /* Wayland has no primary output */
        d[i].current = out->entered ? 1u : 0u;
        ++i;
    }
    *out_displays = d;
    return (int32_t)count;
}

int32_t hgfx_win_get_display_modes(HgfxWindow *w, uint32_t display_id, HgfxDisplayMode **out_modes) {
    *out_modes = NULL;
    struct HgfxOutput *out = find_output(w, display_id);
    if (!out) return HGFX_ERR_INVALID_ARG;
    /* wl_output promises only the current mode, and clients cannot switch modes. */
    HgfxDisplayMode *m = calloc(1u, sizeof(*m));
    if (!m) return HGFX_ERR_OOM;
    output_extent(out, &m->pixel_w, &m->pixel_h);
    m->refresh_mhz = out->state.refresh_mhz;
    *out_modes = m;
    return 1;
}

int32_t hgfx_win_place(HgfxWindow *w, uint32_t kind, uint32_t display_id,
                       uint32_t width, uint32_t height, uint32_t refresh_mhz) {
    (void)refresh_mhz;
    if (!w->xdg_toplevel) return HGFX_ERR_UNSUPPORTED;
    struct HgfxOutput *out = find_output(w, display_id);
    if (!out) return HGFX_ERR_INVALID_ARG;
    if (kind == HGFX_PLACE_EXCLUSIVE) return HGFX_ERR_UNSUPPORTED;
    if (kind == HGFX_PLACE_BORDERLESS) {
        w->want_w = w->want_h = 0u;
        w->fullscreen = 1; /* until a configure says otherwise */
        xdg_toplevel_set_fullscreen(w->xdg_toplevel, out->output);
    } else if (w->fullscreen || w->maximized) {
        /* The compositor answers with a configure; a floating one takes this size. Clients
         * cannot position a toplevel, so the window stays where the compositor puts it. */
        w->want_w = width;
        w->want_h = height;
        if (w->fullscreen) xdg_toplevel_unset_fullscreen(w->xdg_toplevel);
        if (w->maximized) xdg_toplevel_unset_maximized(w->xdg_toplevel);
    } else if (width != w->logical_w || height != w->logical_h) {
        /* Already floating: no configure will come, and the client sets its own size. */
        w->want_w = w->want_h = 0u;
        w->logical_w = width;
        w->logical_h = height;
        window_resized(w);
    }
    wl_display_flush(w->display);
    return HGFX_OK;
}

/* wl_data_device.set_selection needs the serial of a recent input event, and compositors take
 * the selection only from the client with keyboard focus. */
int32_t hgfx_win_set_clipboard_text(HgfxWindow *w, const uint8_t *text, uint64_t len) {
    if (!w->data_device) return HGFX_ERR_UNSUPPORTED;
    if (!w->keyboard_focused || !w->have_serial) return HGFX_ERR_NO_FOCUS;
    uint8_t *copy = malloc(len ? len : 1u);
    if (!copy) return HGFX_ERR_OOM;
    if (len) memcpy(copy, text, len);
    struct wl_data_source *src = wl_data_device_manager_create_data_source(w->data_mgr);
    if (!src) {
        free(copy);
        return HGFX_ERR_OOM;
    }
    wl_data_source_add_listener(src, &g_source_listener, w);
    for (uint32_t i = 0u; i < TEXT_MIME_COUNT; ++i) wl_data_source_offer(src, g_text_mimes[i]);
    wl_data_device_set_selection(w->data_device, src, w->input_serial);
    destroy_source(w);
    w->source = src;
    w->source_text = copy;
    w->source_len = len;
    if (wl_display_flush(w->display) < 0 && errno != EAGAIN) return HGFX_ERR_DEVICE_LOST;
    return HGFX_OK;
}

/* Reads the selection offer through a pipe. The selection is ours while our source is live, so
 * its text comes from memory: reading our own offer would wait on a send only this thread can
 * serve. */
int32_t hgfx_win_get_clipboard_text(HgfxWindow *w, uint8_t **text, uint64_t *len) {
    *text = NULL;
    *len = 0u;
    if (!w->data_device) return HGFX_ERR_UNSUPPORTED;
    int32_t rc = hgfx_win_poll(w);
    if (rc != HGFX_OK) return rc;
    if (w->source) {
        *text = malloc(w->source_len ? w->source_len : 1u);
        if (!*text) return HGFX_ERR_OOM;
        if (w->source_len) memcpy(*text, w->source_text, w->source_len);
        *len = w->source_len;
        return HGFX_OK;
    }
    if (!w->keyboard_focused) return HGFX_ERR_NO_FOCUS;
    struct HgfxOffer *o = w->selection ? wl_data_offer_get_user_data(w->selection) : NULL;
    if (!o || !o->text_mimes) return HGFX_STATUS_NO_TEXT;
    const char *mime = (o->text_mimes & 1u) ? g_text_mimes[0] : g_text_mimes[1];
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return HGFX_ERR_OOM;
    wl_data_offer_receive(w->selection, mime, fds[1]);
    close(fds[1]);
    if (wl_display_flush(w->display) < 0 && errno != EAGAIN) {
        close(fds[0]);
        return HGFX_ERR_DEVICE_LOST;
    }
    uint8_t *buf = NULL;
    uint64_t used = 0u, cap = 0u;
    rc = HGFX_OK;
    for (;;) {
        struct pollfd pfd = { .fd = fds[0], .events = POLLIN };
        int ready = poll(&pfd, 1, HGFX_CLIPBOARD_IDLE_MS);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) {
            rc = ready == 0 ? HGFX_ERR_TIMEOUT : HGFX_ERR_DEVICE_LOST;
            break;
        }
        if (used == cap) {
            uint64_t grown = cap ? cap * 2u : 4096u;
            uint8_t *next = realloc(buf, grown);
            if (!next) {
                rc = HGFX_ERR_OOM;
                break;
            }
            buf = next;
            cap = grown;
        }
        ssize_t n = read(fds[0], buf + used, (size_t)(cap - used));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            rc = HGFX_ERR_DEVICE_LOST;
            break;
        }
        if (n == 0) break;
        used += (uint64_t)n;
    }
    close(fds[0]);
    if (rc != HGFX_OK) {
        free(buf);
        return rc;
    }
    *text = buf ? buf : malloc(1u);
    if (!*text) return HGFX_ERR_OOM;
    *len = used;
    return HGFX_OK;
}

int32_t hgfx_win_set_cursor_locked(HgfxWindow *w, uint32_t locked) {
    if (!w) return HGFX_OK;
    w->cursor_locked = locked ? 1 : 0;
    update_pointer_constraint(w);
    update_cursor(w);
    if (w->display) wl_display_flush(w->display);
    return HGFX_OK;
}

void hgfx_win_get_info(
    HgfxWindow *w, uint32_t *pixel_w, uint32_t *pixel_h,
    uint32_t *scale_x120, uint32_t *refresh_mhz, int *occluded, int *resized)
{
    if (!w) return;
    uint32_t sc = w->scale_x120 ? w->scale_x120 : 120u;
    if (pixel_w)     *pixel_w     = pixel_extent(w->logical_w, sc);
    if (pixel_h)     *pixel_h     = pixel_extent(w->logical_h, sc);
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
