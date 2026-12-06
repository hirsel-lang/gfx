/*
 * Clipboard text through the public hgfx API on a real compositor: sway's headless backend
 * (tools/sway-law.sh starts it). sway's headless seat has no keyboard, so a second client, the
 * reader, first adds one through zwp_virtual_keyboard_v1. The hgfx window maps, takes keyboard
 * focus and sets the clipboard; the reader then maps its own window, which takes focus, receives
 * the selection on its wl_data_device and reads both text types through pipes while hgfx serves
 * the transfers from hgfx_poll_input. The bytes read must be the bytes set, non-ASCII included,
 * and a set without keyboard focus must fail rather than pretend. A reader that closes its pipe
 * unread must not take the hgfx process down with SIGPIPE. Then the reader sets text of its own
 * and unmaps, focus returns to the hgfx window, and hgfx must read the reader's text back while
 * a thread serves the reader's side.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "hgfx.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

static const char TEXT[] = "clip h\xc3\xa9llo \xe2\x9c\x93 \xf0\x9f\x93\x8b";
static const char *MIME_UTF8 = "text/plain;charset=utf-8";
static const char *MIME_PLAIN = "text/plain";
static const char OTHER[] = "from the reader \xc3\x9f\xe2\x82\xac";

struct Reader {
    struct wl_display *display;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct wl_seat *seat;
    struct wl_data_device_manager *ddm;
    struct zwp_virtual_keyboard_manager_v1 *vkm;
    struct wl_keyboard *keyboard;
    struct wl_data_device *device;
    uint32_t seat_caps;
    int focused;
    uint32_t key_serial;
    int configured;
    uint32_t configure_serial;
    struct wl_data_offer *pending;
    unsigned pending_mimes;
    struct wl_data_offer *selection;
    unsigned selection_mimes;
};

static void offer_offer(void *data, struct wl_data_offer *offer, const char *mime) {
    struct Reader *r = data;
    if (offer != r->pending) return;
    if (strcmp(mime, MIME_UTF8) == 0) r->pending_mimes |= 1u;
    if (strcmp(mime, MIME_PLAIN) == 0) r->pending_mimes |= 2u;
}
static void offer_source_actions(void *d, struct wl_data_offer *o, uint32_t a) {
    (void)d; (void)o; (void)a;
}
static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = {
    offer_offer, offer_source_actions, offer_action,
};

static void dev_data_offer(void *data, struct wl_data_device *dev, struct wl_data_offer *offer) {
    struct Reader *r = data;
    (void)dev;
    r->pending = offer;
    r->pending_mimes = 0u;
    wl_data_offer_add_listener(offer, &offer_listener, r);
}
static void dev_enter(void *d, struct wl_data_device *dev, uint32_t s, struct wl_surface *sf,
                      wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
    (void)d; (void)dev; (void)s; (void)sf; (void)x; (void)y;
    if (o) wl_data_offer_destroy(o);
}
static void dev_leave(void *d, struct wl_data_device *dev) { (void)d; (void)dev; }
static void dev_motion(void *d, struct wl_data_device *dev, uint32_t t, wl_fixed_t x,
                       wl_fixed_t y) {
    (void)d; (void)dev; (void)t; (void)x; (void)y;
}
static void dev_drop(void *d, struct wl_data_device *dev) { (void)d; (void)dev; }
static void dev_selection(void *data, struct wl_data_device *dev, struct wl_data_offer *offer) {
    struct Reader *r = data;
    (void)dev;
    if (r->selection) wl_data_offer_destroy(r->selection);
    r->selection = offer;
    r->selection_mimes = offer && offer == r->pending ? r->pending_mimes : 0u;
}
static const struct wl_data_device_listener device_listener = {
    dev_data_offer, dev_enter, dev_leave, dev_motion, dev_drop, dev_selection,
};

static void kbd_keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t s) {
    (void)d; (void)k; (void)f; (void)s;
    close(fd);
}
static void kbd_enter(void *data, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf,
                      struct wl_array *keys) {
    (void)k; (void)sf; (void)keys;
    ((struct Reader *)data)->focused = 1;
    ((struct Reader *)data)->key_serial = s;
}
static void kbd_leave(void *data, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {
    (void)k; (void)s; (void)sf;
    ((struct Reader *)data)->focused = 0;
}
static void kbd_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key,
                    uint32_t st) {
    (void)d; (void)k; (void)s; (void)t; (void)key; (void)st;
}
static void kbd_modifiers(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b,
                          uint32_t c, uint32_t g) {
    (void)d; (void)k; (void)s; (void)a; (void)b; (void)c; (void)g;
}
static void kbd_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)d; (void)k; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener keyboard_listener = {
    kbd_keymap, kbd_enter, kbd_leave, kbd_key, kbd_modifiers, kbd_repeat,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    struct Reader *r = data;
    r->seat_caps = caps;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !r->keyboard) {
        r->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(r->keyboard, &keyboard_listener, r);
    }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) {
    (void)d;
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void xs_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    struct Reader *r = data;
    (void)xs;
    r->configured = 1;
    r->configure_serial = serial;
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                       uint32_t version) {
    struct Reader *r = data;
    (void)version;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        r->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        r->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        r->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(r->wm_base, &wm_listener, r);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !r->seat) {
        r->seat = wl_registry_bind(reg, name, &wl_seat_interface, 5);
        wl_seat_add_listener(r->seat, &seat_listener, r);
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
        r->ddm = wl_registry_bind(reg, name, &wl_data_device_manager_interface, 3);
    } else if (strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name) == 0) {
        r->vkm = wl_registry_bind(reg, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    }
}
static void reg_remove(void *d, struct wl_registry *reg, uint32_t name) {
    (void)d; (void)reg; (void)name;
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Gives the seat a keyboard: a virtual keyboard with the default xkb keymap. */
static struct zwp_virtual_keyboard_v1 *add_keyboard(struct Reader *r) {
    struct xkb_context *xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    assert(xkb != NULL);
    struct xkb_keymap *keymap = xkb_keymap_new_from_names(xkb, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
    assert(keymap != NULL);
    char *text = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    assert(text != NULL);
    size_t size = strlen(text) + 1u;
    int fd = memfd_create("hgfx-keymap", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(write(fd, text, size) == (ssize_t)size);
    struct zwp_virtual_keyboard_v1 *vk =
        zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(r->vkm, r->seat);
    zwp_virtual_keyboard_v1_keymap(vk, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)size);
    close(fd);
    free(text);
    xkb_keymap_unref(keymap);
    xkb_context_unref(xkb);
    for (int i = 0; i < 100 && !(r->seat_caps & WL_SEAT_CAPABILITY_KEYBOARD); ++i) {
        assert(wl_display_roundtrip(r->display) >= 0);
    }
    assert(r->seat_caps & WL_SEAT_CAPABILITY_KEYBOARD);
    return vk;
}

static void poll_hgfx(void *ctx) {
    HgfxInputEvent events[16];
    assert(hgfx_poll_input(ctx, (uint8_t *)events, sizeof(events), NULL, 0u) >= 0);
}

static void present(void *ctx, void *camera) {
    uint64_t timing[7];
    int32_t rc = hgfx_frame_begin(ctx, timing, 7u);
    assert(rc >= 0);
    if (rc != HGFX_OK) return;
    assert(hgfx_frame_encode(ctx, NULL, 0u) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, camera, 0u, NULL, 0u) == HGFX_OK);
}

/* Maps a 64x64 shm window for the reader, which sway then focuses. */
struct ReaderWindow {
    struct wl_surface *surface;
    struct xdg_surface *xdg;
    struct xdg_toplevel *toplevel;
    struct wl_buffer *buffer;
};

static struct ReaderWindow map_reader_window(struct Reader *r) {
    struct wl_surface *surface = wl_compositor_create_surface(r->compositor);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(r->wm_base, surface);
    xdg_surface_add_listener(xs, &xs_listener, r);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xs);
    xdg_toplevel_set_title(top, "hgfx_clipboard_reader");
    wl_surface_commit(surface);
    for (int i = 0; i < 100 && !r->configured; ++i) assert(wl_display_roundtrip(r->display) >= 0);
    assert(r->configured);
    xdg_surface_ack_configure(xs, r->configure_serial);
    int fd = memfd_create("hgfx-reader", MFD_CLOEXEC);
    assert(fd >= 0 && ftruncate(fd, 64 * 64 * 4) == 0);
    struct wl_shm_pool *pool = wl_shm_create_pool(r->shm, fd, 64 * 64 * 4);
    struct wl_buffer *buffer =
        wl_shm_pool_create_buffer(pool, 0, 64, 64, 64 * 4, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage(surface, 0, 0, 64, 64);
    wl_surface_commit(surface);
    return (struct ReaderWindow){ surface, xs, top, buffer };
}

/* Reads the selection as `mime` through a pipe, letting hgfx serve the transfer, and returns the
 * bytes read (malloc'd) and their count. */
static char *read_selection(struct Reader *r, void *ctx, const char *mime, size_t *len_out) {
    int fds[2];
    assert(pipe2(fds, O_CLOEXEC | O_NONBLOCK) == 0);
    wl_data_offer_receive(r->selection, mime, fds[1]);
    close(fds[1]);
    assert(wl_display_flush(r->display) >= 0);
    size_t cap = 256u, len = 0u;
    char *buf = malloc(cap);
    assert(buf != NULL);
    double deadline = now_s() + 5.0;
    for (;;) {
        assert(now_s() < deadline);
        poll_hgfx(ctx);
        struct pollfd pfd = { fds[0], POLLIN, 0 };
        if (poll(&pfd, 1, 10) <= 0) continue;
        if (len == cap) {
            cap *= 2u;
            buf = realloc(buf, cap);
            assert(buf != NULL);
        }
        ssize_t n = read(fds[0], buf + len, cap - len);
        if (n == 0) break;
        if (n < 0) {
            assert(errno == EAGAIN || errno == EINTR);
            continue;
        }
        len += (size_t)n;
    }
    close(fds[0]);
    *len_out = len;
    return buf;
}

static void expect_text(const char *mime, const char *got, size_t len) {
    if (len != strlen(TEXT) || memcmp(got, TEXT, len) != 0) {
        fprintf(stderr, "%s read %zu bytes \"%.*s\", expected \"%s\"\n", mime, len, (int)len, got,
                TEXT);
        exit(1);
    }
}

static void source_target(void *d, struct wl_data_source *src, const char *mime) {
    (void)d; (void)src; (void)mime;
}
static void source_send(void *d, struct wl_data_source *src, const char *mime, int32_t fd) {
    (void)d; (void)src; (void)mime;
    assert(write(fd, OTHER, strlen(OTHER)) == (ssize_t)strlen(OTHER));
    close(fd);
}
static void source_cancelled(void *d, struct wl_data_source *src) { (void)d; (void)src; }
static const struct wl_data_source_listener source_listener = {
    .target = source_target, .send = source_send, .cancelled = source_cancelled,
};

/* Serves the reader's connection while the main thread is blocked in hgfx. */
struct Pump {
    struct wl_display *display;
    atomic_int stop;
};
static void *pump_reader(void *arg) {
    struct Pump *p = arg;
    while (!atomic_load(&p->stop)) {
        while (wl_display_prepare_read(p->display) != 0) wl_display_dispatch_pending(p->display);
        wl_display_flush(p->display);
        struct pollfd pfd = { wl_display_get_fd(p->display), POLLIN, 0 };
        if (poll(&pfd, 1, 10) > 0) {
            wl_display_read_events(p->display);
        } else {
            wl_display_cancel_read(p->display);
        }
        wl_display_dispatch_pending(p->display);
    }
    return NULL;
}

int main(void) {
    struct Reader r;
    memset(&r, 0, sizeof(r));
    r.display = wl_display_connect(NULL);
    assert(r.display != NULL);
    struct wl_registry *reg = wl_display_get_registry(r.display);
    wl_registry_add_listener(reg, &reg_listener, &r);
    assert(wl_display_roundtrip(r.display) >= 0);
    assert(r.compositor && r.shm && r.wm_base && r.seat && r.ddm && r.vkm);
    struct zwp_virtual_keyboard_v1 *vk = add_keyboard(&r);
    r.device = wl_data_device_manager_get_data_device(r.ddm, r.seat);
    wl_data_device_add_listener(r.device, &device_listener, &r);

    void *ctx = hgfx_create(320u, 200u, 0u, (const uint8_t *)"hgfx_clipboard", 14u, NULL, 0u);
    assert(ctx != NULL);
    void *camera = hgfx_create_buffer(ctx, 16u, HGFX_USAGE_HOST_RING | HGFX_USAGE_UNIFORM);
    assert(camera != NULL);

    /* The window takes focus once it maps; until then a set must say there is no focus. */
    int32_t rc = HGFX_ERR_NO_FOCUS;
    for (int frames = 0; frames < 500 && rc == HGFX_ERR_NO_FOCUS; ++frames) {
        present(ctx, camera);
        poll_hgfx(ctx);
        rc = hgfx_set_clipboard_text(ctx, (const uint8_t *)TEXT, strlen(TEXT));
    }
    if (rc != HGFX_OK) {
        fprintf(stderr, "set_clipboard_text returned %d\n", rc);
        return 1;
    }

    /* The reader's window takes focus and with it the selection, which hgfx now owns. */
    struct ReaderWindow win = map_reader_window(&r);
    for (int i = 0; i < 500 && !(r.focused && r.selection); ++i) {
        poll_hgfx(ctx);
        assert(wl_display_roundtrip(r.display) >= 0);
    }
    assert(r.focused && r.selection);
    if (r.selection_mimes != 3u) {
        fprintf(stderr, "selection offers mime bits %u, expected both text types\n",
                r.selection_mimes);
        return 1;
    }
    size_t len;
    char *got = read_selection(&r, ctx, MIME_UTF8, &len);
    expect_text(MIME_UTF8, got, len);
    free(got);
    got = read_selection(&r, ctx, MIME_PLAIN, &len);
    expect_text(MIME_PLAIN, got, len);
    free(got);

    /* A reader that hangs up before reading: hgfx must survive the broken pipe and go on
     * serving the next reader. */
    int fds[2];
    assert(pipe2(fds, O_CLOEXEC) == 0);
    wl_data_offer_receive(r.selection, MIME_UTF8, fds[1]);
    close(fds[1]);
    close(fds[0]);
    assert(wl_display_roundtrip(r.display) >= 0);
    for (int i = 0; i < 20; ++i) {
        poll_hgfx(ctx);
        assert(wl_display_roundtrip(r.display) >= 0);
    }
    got = read_selection(&r, ctx, MIME_UTF8, &len);
    expect_text("after a broken pipe", got, len);
    free(got);

    /* hgfx has lost keyboard focus, so a new set has no serial to claim the selection with. */
    poll_hgfx(ctx);
    assert(hgfx_set_clipboard_text(ctx, (const uint8_t *)"x", 1u) == HGFX_ERR_NO_FOCUS);

    /* The reader takes the selection, then unmaps; focus and the reader's offer go to hgfx. */
    struct wl_data_source *source = wl_data_device_manager_create_data_source(r.ddm);
    wl_data_source_add_listener(source, &source_listener, &r);
    wl_data_source_offer(source, MIME_UTF8);
    wl_data_device_set_selection(r.device, source, r.key_serial);
    assert(wl_display_roundtrip(r.display) >= 0);
    wl_data_offer_destroy(r.selection);
    r.selection = NULL;
    xdg_toplevel_destroy(win.toplevel);
    xdg_surface_destroy(win.xdg);
    wl_surface_destroy(win.surface);
    wl_buffer_destroy(win.buffer);
    assert(wl_display_flush(r.display) >= 0);
    struct Pump pump = { r.display, 0 };
    pthread_t thread;
    assert(pthread_create(&thread, NULL, pump_reader, &pump) == 0);
    uint8_t out[256];
    uint64_t full = 0u;
    int matched = 0;
    for (int frames = 0; frames < 500 && !matched; ++frames) {
        present(ctx, camera);
        rc = hgfx_get_clipboard_text(ctx, out, sizeof(out), &full, 1u);
        if (rc == HGFX_ERR_NO_FOCUS || rc == HGFX_STATUS_NO_TEXT) continue;
        if (rc != HGFX_OK) {
            fprintf(stderr, "get_clipboard_text returned %d\n", rc);
            return 1;
        }
        matched = full == strlen(OTHER) && memcmp(out, OTHER, (size_t)full) == 0;
    }
    atomic_store(&pump.stop, 1);
    assert(pthread_join(thread, NULL) == 0);
    if (!matched) {
        fprintf(stderr, "hgfx read %llu bytes \"%.*s\", expected \"%s\"\n",
                (unsigned long long)full, (int)(full < sizeof(out) ? full : sizeof(out)),
                (const char *)out, OTHER);
        return 1;
    }

    wl_data_source_destroy(source);
    if (r.selection) wl_data_offer_destroy(r.selection);
    zwp_virtual_keyboard_v1_destroy(vk);
    wl_display_roundtrip(r.display);
    wl_display_disconnect(r.display);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    assert(hgfx_destroy_buffer(camera) == HGFX_OK);
    assert(hgfx_destroy(ctx) == HGFX_OK);
    printf("Wayland clipboard text through sway passed\n");
    return 0;
}
