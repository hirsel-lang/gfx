#ifndef TEST_WAYLAND_WSI_FIXTURE_H
#define TEST_WAYLAND_WSI_FIXTURE_H

#include <assert.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <wayland-server.h>

extern const struct wl_interface xdg_wm_base_interface;
extern const struct wl_interface zwp_relative_pointer_manager_v1_interface;
extern const struct wl_interface zwp_relative_pointer_v1_interface;

/*
 * Minimal in-process Wayland compositor supporting wl_compositor, wl_shm (via
 * wl_display_init_shm), and xdg_wm_base so Mesa lavapipe WSI can create a real
 * Wayland VkSwapchainKHR and run multi-frame vkAcquireNextImageKHR /
 * vkQueuePresentKHR under VK_LAYER_KHRONOS_validation + SyncVal.
 */
struct WlFixture {
    struct wl_display  *display;
    struct wl_resource *window_surface;
    struct wl_resource *wm_base;
    struct wl_resource *pointer;
    struct wl_resource *relative;
    struct wl_resource *held[16];
    unsigned held_count;
    int withhold;
    _Atomic unsigned pongs;
    _Atomic unsigned commands_processed;
    struct wl_resource *pending_buffer;
    struct wl_resource *attached_buffer;
    struct wl_resource *frame_cb;
    uint32_t            commit_count;
    int                 stop_fd;
};

static int wl_dispatch(const void *impl, void *target, uint32_t opcode,
                       const struct wl_message *message, union wl_argument *args);

static struct wl_resource *wl_make_res(struct WlFixture *f, struct wl_client *client,
                                       const struct wl_interface *iface,
                                       uint32_t version, uint32_t id) {
    struct wl_resource *res = wl_resource_create(client, iface, (int)version, id);
    assert(res);
    wl_resource_set_dispatcher(res, wl_dispatch, iface, f, NULL);
    return res;
}

static int wl_dispatch(const void *impl, void *target, uint32_t opcode,
                       const struct wl_message *message, union wl_argument *args) {
    (void)opcode;
    const struct wl_interface *iface = impl;
    struct wl_resource *res = target;
    struct WlFixture *f = wl_resource_get_user_data(res);
    const char *req = message->name;
    if (iface == &xdg_wm_base_interface && strcmp(req, "pong") == 0) {
        atomic_fetch_add(&f->pongs, 1);
        return 0;
    }

    if (iface == &wl_surface_interface && strcmp(req, "frame") == 0) {
        struct wl_resource *cb = wl_make_res(f, wl_resource_get_client(res),
                                             &wl_callback_interface, 1u, args[0].n);
        if (f->frame_cb) {
            wl_callback_send_done(f->frame_cb, f->commit_count);
            wl_resource_destroy(f->frame_cb);
        }
        f->frame_cb = cb;
        return 0;
    }

    if (message->signature[0] == 'n') {
        const struct wl_interface *child = message->types[0];
        uint32_t ver = (uint32_t)wl_resource_get_version(res);
        if (ver > (uint32_t)child->version) ver = (uint32_t)child->version;
        struct wl_resource *obj = wl_make_res(f, wl_resource_get_client(res), child, ver, args[0].n);
        if (child == &wl_pointer_interface) f->pointer = obj;
        if (child == &zwp_relative_pointer_v1_interface) f->relative = obj;
        if (child == &wl_surface_interface && !f->window_surface) {
            f->window_surface = obj;
        }
        return 0;
    }

    if (strcmp(req, "destroy") == 0 || strcmp(req, "release") == 0) {
        if (res == f->window_surface) f->window_surface = NULL;
        if (res == f->frame_cb) f->frame_cb = NULL;
        wl_resource_destroy(res);
        return 0;
    }

    if (iface == &wl_surface_interface && strcmp(req, "attach") == 0) {
        f->pending_buffer = (struct wl_resource *)args[0].o;
        return 0;
    }

    if (iface == &wl_surface_interface && strcmp(req, "commit") == 0) {
        f->commit_count++;
        if (f->pending_buffer) {
            if (f->attached_buffer && f->attached_buffer != f->pending_buffer) {
                wl_buffer_send_release(f->attached_buffer);
            }
            f->attached_buffer = f->pending_buffer;
            f->pending_buffer = NULL;
            if (f->withhold) {
                assert(f->held_count < sizeof(f->held) / sizeof(f->held[0]));
                f->held[f->held_count++] = f->attached_buffer;
            } else {
                wl_buffer_send_release(f->attached_buffer);
            }
            f->attached_buffer = NULL;
        }
        if (f->frame_cb) {
            wl_callback_send_done(f->frame_cb, f->commit_count * 16u);
            wl_resource_destroy(f->frame_cb);
            f->frame_cb = NULL;
        }
        wl_display_flush_clients(f->display);
        return 0;
    }

    return 0;
}

struct WlGlobalDesc {
    struct WlFixture          *fixture;
    const struct wl_interface *iface;
    uint32_t                   version;
};

static void wl_bind_global(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    struct WlGlobalDesc *g = data;
    struct wl_resource *res = wl_make_res(g->fixture, client, g->iface, version, id);
    if (g->iface == &xdg_wm_base_interface) g->fixture->wm_base = res;
    if (g->iface == &wl_seat_interface) wl_seat_send_capabilities(res, WL_SEAT_CAPABILITY_POINTER);
}

static int wl_stop_ready(int fd, uint32_t mask, void *data) {
    (void)mask;
    struct WlFixture *f = data;
    char byte = 0;
    ssize_t n = read(fd, &byte, 1);
    if (n != 1 || byte == 'q' || byte == 1) {
        wl_display_terminate(f->display);
    } else {
        if (byte == 'h') {
            f->withhold = 1;
        } else if (byte == 'r') {
            for (unsigned i = 0; i < f->held_count; ++i)
                wl_buffer_send_release(f->held[i]);
            f->held_count = 0;
            f->withhold = 0;
        } else if (byte == 'm') {
            assert(f->pointer && f->relative);
            wl_pointer_send_enter(f->pointer, 1, f->window_surface, 0, 0);
            wl_resource_post_event(f->relative, 0, 0u, 1000u, 256, -512, 256, -512);
            wl_pointer_send_button(f->pointer, 2, 2, 0x110, WL_POINTER_BUTTON_STATE_PRESSED);
            wl_resource_post_event(f->relative, 0, 0u, 3000u, -768, 1024, -768, 1024);
        } else if (byte == 'p') {
            assert(f->wm_base);
            wl_resource_post_event(f->wm_base, 0, (uint32_t)1);
        }
        wl_display_flush_clients(f->display);
        atomic_fetch_add(&f->commands_processed, 1);
    }
    return 0;
}

static void *wl_compositor_thread(void *arg) {
    wl_display_run((struct wl_display *)arg);
    return NULL;
}

#endif
