#ifndef HGFX_INTERNAL_H
#define HGFX_INTERNAL_H

#include <stdint.h>
#include <stdatomic.h>
#include "hgfx.h"
#include "hgfx_cmd.h"
#include "hgfx_pacer.h"

#define HGFX_MAX_BUFFERS   4096u
#define HGFX_MAX_TEXTURES  4096u
#define HGFX_MAX_PIPELINES 256u
#define HGFX_MAX_EVENTS    512u
#define HGFX_FRAMES_IN_FLIGHT 2u

/* Shared lock-free raw mouse + input event ring used by Wayland & Cocoa shims */
typedef struct HgfxInputState {
    _Atomic int64_t  dx_fp16;       /* 16.16 fixed-point raw unaccelerated delta X */
    _Atomic int64_t  dy_fp16;       /* 16.16 fixed-point raw unaccelerated delta Y */
    _Atomic int64_t  wheel_x_fp16;
    _Atomic int64_t  wheel_y_fp16;
    _Atomic uint64_t buttons_mask;
    _Atomic uint64_t last_event_ns;
    HgfxInputEvent   events[HGFX_MAX_EVENTS];
    uint32_t         ev_head;
    uint32_t         ev_tail;
    _Atomic uint32_t pointer_lock;
    uint32_t pointer_head, pointer_count, pointer_flags;
    uint64_t pointer_epoch, pointer_dropped;
    HgfxPointerSample pointer_samples[HGFX_MAX_EVENTS];
} HgfxInputState;

static inline void hgfx_input_push_event(HgfxInputState *st, const HgfxInputEvent *ev) {
    uint32_t next = (st->ev_tail + 1u) % HGFX_MAX_EVENTS;
    if (next == st->ev_head) {
        st->ev_head = (st->ev_head + 1u) % HGFX_MAX_EVENTS; /* drop oldest */
    }
    st->events[st->ev_tail] = *ev;
    st->ev_tail = next;
}

_Static_assert(sizeof(HgfxPointerSample) == 48, "pointer sample layout");

static inline void hgfx_pointer_lock(HgfxInputState *st) {
    while (atomic_exchange_explicit(&st->pointer_lock, 1, memory_order_acquire)) {}
}

static inline void hgfx_pointer_unlock(HgfxInputState *st) {
    atomic_store_explicit(&st->pointer_lock, 0, memory_order_release);
}

/* Must hold pointer_lock. On overflow, discard the oldest sample and keep a
 * cumulative count so a consumer detects even a dropped epoch boundary. */
static inline void hgfx_pointer_push_locked(HgfxInputState *st, HgfxPointerSample sample) {
    if (st->pointer_count == HGFX_MAX_EVENTS) {
        st->pointer_head = (st->pointer_head + 1u) % HGFX_MAX_EVENTS;
        if (st->pointer_dropped != UINT64_MAX) st->pointer_dropped++;
        st->pointer_count--;
    }
    sample.epoch = st->pointer_epoch;
    sample.flags |= st->pointer_flags;
    st->pointer_samples[(st->pointer_head + st->pointer_count++) % HGFX_MAX_EVENTS] = sample;
}

static inline void hgfx_pointer_boundary(HgfxInputState *st, uint32_t flags, uint64_t time_ns) {
    hgfx_pointer_lock(st);
    if (st->pointer_flags != flags) {
        st->pointer_flags = flags;
        st->pointer_epoch++;
        hgfx_pointer_push_locked(st, (HgfxPointerSample){ .kind = HGFX_POINTER_EPOCH,
            .time_ns = time_ns });
    }
    hgfx_pointer_unlock(st);
}

static inline void hgfx_pointer_push(HgfxInputState *st, HgfxPointerSample sample,
                                     uint32_t required_flags) {
    hgfx_pointer_lock(st);
    if ((st->pointer_flags & required_flags) == required_flags)
        hgfx_pointer_push_locked(st, sample);
    hgfx_pointer_unlock(st);
}

static inline int32_t hgfx_pointer_drain(HgfxInputState *st, uint8_t *out, uint64_t bytes,
                                         uint64_t *meta, uint64_t words) {
    if ((!out && bytes != 0) || !meta || words < 3) return HGFX_ERR_INVALID_ARG;
    hgfx_pointer_lock(st);
    uint64_t count = bytes / sizeof(HgfxPointerSample);
    if (count > st->pointer_count) count = st->pointer_count;
    for (uint64_t i = 0; i < count; ++i) {
        __builtin_memcpy(out + i * sizeof(HgfxPointerSample), &st->pointer_samples[st->pointer_head],
                         sizeof(HgfxPointerSample));
        st->pointer_head = (st->pointer_head + 1u) % HGFX_MAX_EVENTS;
    }
    st->pointer_count -= (uint32_t)count;
    meta[0] = st->pointer_dropped;
    meta[1] = st->pointer_epoch;
    meta[2] = st->pointer_flags;
    hgfx_pointer_unlock(st);
    return (int32_t)count;
}

static inline int32_t hgfx_input_drain_mouse(
    HgfxInputState *st, int64_t *raw_mouse_out, uint64_t raw_mouse_len)
{
    if (raw_mouse_out == NULL || raw_mouse_len < 6u) {
        return HGFX_ERR_INVALID_ARG;
    }
    raw_mouse_out[0] = atomic_exchange_explicit(&st->dx_fp16, 0, memory_order_acq_rel);
    raw_mouse_out[1] = atomic_exchange_explicit(&st->dy_fp16, 0, memory_order_acq_rel);
    raw_mouse_out[2] = atomic_exchange_explicit(&st->wheel_x_fp16, 0, memory_order_acq_rel);
    raw_mouse_out[3] = atomic_exchange_explicit(&st->wheel_y_fp16, 0, memory_order_acq_rel);
    raw_mouse_out[4] = (int64_t)atomic_load_explicit(&st->buttons_mask, memory_order_acquire);
    raw_mouse_out[5] = (int64_t)atomic_load_explicit(&st->last_event_ns, memory_order_acquire);
    return HGFX_OK;
}

static inline int32_t hgfx_input_drain_events(
    HgfxInputState *st, uint8_t *events_out, uint64_t events_cap)
{
    uint64_t max_ev = events_cap / sizeof(HgfxInputEvent);
    uint32_t count = 0;
    while (st->ev_head != st->ev_tail && count < max_ev) {
        HgfxInputEvent ev = st->events[st->ev_head];
        st->ev_head = (st->ev_head + 1u) % HGFX_MAX_EVENTS;
        if (events_out != NULL) {
            uint8_t *dst = events_out + (uint64_t)count * sizeof(HgfxInputEvent);
            __builtin_memcpy(dst, &ev, sizeof(ev));
        }
        count++;
    }
    return (int32_t)count;
}

static inline uint32_t hgfx_mip_extent(uint32_t extent, uint32_t mip) {
    uint32_t size = mip < 32u ? extent >> mip : 0u;
    return size ? size : 1u;
}

static inline uint32_t hgfx_color_texel_bytes(uint32_t format) {
    switch (format) {
    case HGFX_FORMAT_RGBA8_UNORM:
    case HGFX_FORMAT_RGBA8_SRGB:
    case HGFX_FORMAT_BGRA8_UNORM:
    case HGFX_FORMAT_BGRA8_SRGB:
    case HGFX_FORMAT_R32_FLOAT:    return 4u;
    case HGFX_FORMAT_R8_UNORM:     return 1u;
    case HGFX_FORMAT_RGBA16_FLOAT: return 8u;
    default:                      return 0u;
    }
}

/* Platform windowing shim interface (Wayland on Linux, Cocoa on macOS) */
typedef struct HgfxWindow HgfxWindow;

/* Displays and modes (c/hgfx_display.c). The u32 record layout is c/hgfx_display_layout.h. */
typedef struct HgfxDisplay {
    uint32_t id;
    int32_t  x, y;
    uint32_t logical_w, logical_h, pixel_w, pixel_h, scale_x120, refresh_mhz;
    uint32_t primary, current;
} HgfxDisplay;

typedef struct HgfxDisplayMode {
    uint32_t pixel_w, pixel_h, refresh_mhz;
    uint32_t native; /* sorts first; not part of the record */
} HgfxDisplayMode;

/* Orders modes native first, then by pixel area, width and refresh, largest first, and drops
 * repeated (pixel_w, pixel_h, refresh_mhz) triples. Returns the new count. */
uint32_t hgfx_display_modes_order(HgfxDisplayMode *modes, uint32_t count);
int      hgfx_display_mode_listed(const HgfxDisplayMode *modes, uint32_t count,
                                  uint32_t pixel_w, uint32_t pixel_h, uint32_t refresh_mhz);
/* Refuses a kind above 2 and an empty windowed size, before any backend state changes. */
int32_t  hgfx_placement_check(uint32_t kind, uint32_t width, uint32_t height);

/* The public entry points' shared bodies. A NULL window means the headless backend: one fixed
 * display that accepts every placement, writing the new surface size to *pixel_w, *pixel_h and
 * *scale_x120 and pushing one HGFX_EVENT_RESIZE to input. */
int32_t  hgfx_display_get_displays(HgfxWindow *win, uint32_t *out, uint64_t out_len);
int32_t  hgfx_display_get_modes(HgfxWindow *win, uint32_t display_id,
                                uint32_t *out, uint64_t out_len);
int32_t  hgfx_display_place(HgfxWindow *win, HgfxInputState *input, uint32_t kind,
                            uint32_t display_id, uint32_t width, uint32_t height,
                            uint32_t refresh_mhz, uint32_t *pixel_w, uint32_t *pixel_h,
                            uint32_t *scale_x120);

HgfxWindow *hgfx_win_create(
    uint32_t width, uint32_t height,
    const char *title_utf8, HgfxInputState *input);
void     hgfx_clear_create_error(void);
void     hgfx_set_create_error(const char *msg);
void     hgfx_win_destroy(HgfxWindow *win);
int32_t  hgfx_win_poll(HgfxWindow *win);
/* Lists the displays into a malloc'd array the caller frees; returns the count or an error. */
int32_t  hgfx_win_get_displays(HgfxWindow *win, struct HgfxDisplay **out);
/* Lists the modes of display_id, unordered, into a malloc'd array the caller frees; returns the
 * count, HGFX_ERR_INVALID_ARG for an unknown display, or another error. */
int32_t  hgfx_win_get_display_modes(HgfxWindow *win, uint32_t display_id,
                                    struct HgfxDisplayMode **out);
/* Places the window (hgfx_set_window_placement). Arguments passed hgfx_placement_check. */
int32_t  hgfx_win_place(HgfxWindow *win, uint32_t kind, uint32_t display_id,
                        uint32_t width, uint32_t height, uint32_t refresh_mhz);
int32_t  hgfx_win_set_cursor_locked(HgfxWindow *win, uint32_t locked);
/* Clipboard text. hgfx_clipboard_set and _get (c/hgfx_clipboard.c) are the public entries'
 * shared bodies; a NULL window is the headless backend's per-process clipboard. The shim's
 * hgfx_win_get_clipboard_text stores a malloc'd copy of the text, which the caller frees, in
 * *text and returns HGFX_OK, or returns HGFX_STATUS_NO_TEXT or an error with *text NULL. */
int32_t  hgfx_clipboard_set(HgfxWindow *win, const uint8_t *text, uint64_t len);
int32_t  hgfx_clipboard_get(HgfxWindow *win, uint8_t *out, uint64_t out_len,
                            uint64_t *len_out, uint64_t len_words);
int32_t  hgfx_win_set_clipboard_text(HgfxWindow *win, const uint8_t *text, uint64_t len);
int32_t  hgfx_win_get_clipboard_text(HgfxWindow *win, uint8_t **text, uint64_t *len);
void     hgfx_win_get_info(
    HgfxWindow *win, uint32_t *pixel_w, uint32_t *pixel_h,
    uint32_t *scale_x120, uint32_t *refresh_mhz, int *occluded, int *resized);

#if defined(__linux__)
struct wl_display;
struct wl_surface;
struct wl_display *hgfx_win_wayland_display(HgfxWindow *win);
struct wl_surface *hgfx_win_wayland_surface(HgfxWindow *win);
#elif defined(__APPLE__)
void *hgfx_win_macos_metal_layer(HgfxWindow *win);
/* Releases a display exclusive placement captured and restores its mode; idempotent. */
void  hgfx_win_macos_restore_display(HgfxWindow *win);
int   hgfx_win_macos_is_occluded(HgfxWindow *win);
int   hgfx_win_macos_in_live_resize(HgfxWindow *win);
#endif

/* Backend helper shared by the public readback entry and native tests. */
int32_t hgfx_internal_readback_buffer(
    HgfxContext *ctx, HgfxBuffer *buf, uint64_t offset, void *dst, uint64_t size);
uint32_t hgfx_internal_validation_error_count(HgfxContext *ctx);

#endif /* HGFX_INTERNAL_H */
