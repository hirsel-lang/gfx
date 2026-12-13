#define _POSIX_C_SOURCE 200809L
#include "hgfx_internal.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client-core.h>
#include <wayland-server.h>

extern const struct wl_interface xdg_wm_base_interface;
extern const struct wl_interface wp_viewporter_interface;
extern const struct wl_interface wp_viewport_interface;
extern const struct wl_interface wp_fractional_scale_manager_v1_interface;
extern const struct wl_interface wp_fractional_scale_v1_interface;
extern const struct wl_interface wp_cursor_shape_manager_v1_interface;
extern const struct wl_interface wp_cursor_shape_device_v1_interface;
extern const struct wl_interface zwp_pointer_constraints_v1_interface;
extern const struct wl_interface zwp_locked_pointer_v1_interface;

extern const struct wl_interface zwp_relative_pointer_manager_v1_interface;
extern const struct wl_interface zwp_relative_pointer_v1_interface;

enum Cursor { HIDDEN, SHAPE, SURFACE };
struct Observed {
    enum Cursor cursor;
    uint32_t serial;
    unsigned cursor_requests;
    unsigned cursor_commits;
    unsigned cursor_surfaces_destroyed;
    unsigned shape_devices_destroyed;
    int locked;
    int32_t buffer_scale;
    int32_t viewport_width, viewport_height;
};

struct Fixture {
    struct wl_display *display;
    struct wl_resource *window, *seat, *pointer, *fractional, *relative;
    struct wl_resource *output[2];
    struct wl_global *second_output;
    int control;
    struct Observed seen;
};

static int dispatch(const void *, void *, uint32_t, const struct wl_message *, union wl_argument *);

static struct wl_resource *resource(struct Fixture *f, struct wl_client *client,
                                    const struct wl_interface *iface, uint32_t version, uint32_t id) {
    struct wl_resource *res = wl_resource_create(client, iface, version, id);
    assert(res);
    wl_resource_set_dispatcher(res, dispatch, iface, f, NULL);
    return res;
}

static void verify_cursor_buffer(struct wl_resource *res) {
    struct wl_shm_buffer *buffer = wl_shm_buffer_get(res);
    assert(buffer);
    assert(wl_shm_buffer_get_format(buffer) == WL_SHM_FORMAT_ARGB8888);
    wl_shm_buffer_begin_access(buffer);
    const uint32_t *pixels = wl_shm_buffer_get_data(buffer);
    assert(pixels[0] == 0xff000000u); /* visible tip at the hotspot */
    assert(pixels[wl_shm_buffer_get_width(buffer) - 1] == 0u); /* transparent background */
    wl_shm_buffer_end_access(buffer);
}

static int dispatch(const void *impl, void *target, uint32_t opcode,
                    const struct wl_message *message, union wl_argument *args) {
    (void)opcode;
    const struct wl_interface *iface = impl;
    struct wl_resource *res = target;
    struct Fixture *f = wl_resource_get_user_data(res);
    const char *request = message->name;
    if (message->signature[0] == 'n') {
        const struct wl_interface *child = message->types[0];
        uint32_t version = (uint32_t)wl_resource_get_version(res);
        if (version > (uint32_t)child->version) version = (uint32_t)child->version;
        struct wl_resource *obj = resource(f, wl_resource_get_client(res), child, version, args[0].n);
        if (child == &wl_surface_interface && !f->window) f->window = obj;
        if (child == &wl_pointer_interface) f->pointer = obj;
        if (child == &wp_fractional_scale_v1_interface) f->fractional = obj;
        if (child == &zwp_locked_pointer_v1_interface) {
            f->seen.locked = 1;
            wl_resource_post_event(obj, 0); /* locked */
        }
        if (child == &zwp_relative_pointer_v1_interface) f->relative = obj;
    } else if (strcmp(request, "destroy") == 0 || strcmp(request, "release") == 0) {
        if (iface == &zwp_locked_pointer_v1_interface) f->seen.locked = 0;
        if (iface == &wp_cursor_shape_device_v1_interface) f->seen.shape_devices_destroyed++;
        if (iface == &wl_surface_interface && res != f->window) f->seen.cursor_surfaces_destroyed++;
        if (iface == &wl_pointer_interface) f->pointer = NULL;
        wl_resource_destroy(res);
    } else if (iface == &wl_pointer_interface && strcmp(request, "set_cursor") == 0) {
        assert(args[2].i == 0 && args[3].i == 0);
        assert(!args[1].o || (struct wl_resource *)args[1].o != f->window);
        if (args[1].o) assert(!f->seen.locked);
        f->seen.cursor = args[1].o ? SURFACE : HIDDEN;
        f->seen.serial = args[0].u;
        f->seen.cursor_requests++;
    } else if (iface == &wp_cursor_shape_device_v1_interface && strcmp(request, "set_shape") == 0) {
        assert(args[1].u == 1); /* wp_cursor_shape_device_v1.shape.default */
        assert(!f->seen.locked);
        f->seen.cursor = SHAPE;
        f->seen.serial = args[0].u;
        f->seen.cursor_requests++;
    } else if (iface == &wl_surface_interface && strcmp(request, "set_buffer_scale") == 0) {
        assert(res == f->window);
        f->seen.buffer_scale = args[0].i;
    } else if (iface == &wl_surface_interface && res != f->window) {
        if (strcmp(request, "attach") == 0) verify_cursor_buffer((struct wl_resource *)args[0].o);
        if (strcmp(request, "commit") == 0) f->seen.cursor_commits++;
    } else if (iface == &wp_viewport_interface && strcmp(request, "set_destination") == 0) {
        f->seen.viewport_width = args[0].i;
        f->seen.viewport_height = args[1].i;
    }
    return 0;
}

struct Global {
    struct Fixture *fixture;
    const struct wl_interface *iface;
    uint32_t version;
    int output_scale;
};

static void bind_global(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    struct Global *global = data;
    struct Fixture *f = global->fixture;
    struct wl_resource *res = resource(f, client, global->iface, version, id);
    if (global->iface == &wl_seat_interface) {
        f->seat = res;
        wl_seat_send_capabilities(res, WL_SEAT_CAPABILITY_POINTER);
    } else if (global->iface == &wl_output_interface) {
        assert(version >= 2 && version <= 3);
        f->output[global->output_scale - 1] = res;
        wl_output_send_geometry(res, 0, 0, 500, 300, WL_OUTPUT_SUBPIXEL_UNKNOWN,
                                "Test", "Output", WL_OUTPUT_TRANSFORM_NORMAL);
        wl_output_send_mode(res, WL_OUTPUT_MODE_CURRENT, 1920, 1080, 60000);
        wl_output_send_scale(res, global->output_scale);
        wl_output_send_done(res);
    }
}

static void raw_motion(struct Fixture *f, uint64_t time_us, int dx, int dy) {
    assert(f->relative);
    wl_resource_post_event(f->relative, 0, (uint32_t)(time_us >> 32), (uint32_t)time_us,
        wl_fixed_from_int(dx), wl_fixed_from_int(dy), wl_fixed_from_int(dx), wl_fixed_from_int(dy));
}

enum Command {
    SNAPSHOT, CLICK_WITHOUT_MOTION, MOTION, LEAVE_POINTER, REENTER, DROP_POINTER, ADD_POINTER,
    ENTER_ONE, ENTER_TWO, SCALE_THREE_PENDING, SCALE_DONE, LEAVE_TWO, REMOVE_TWO,
    PREFER_240, PREFER_150, ORDERED_MOTION, RELEASE_AFTER_CAPTURE, OVERFLOW_MOTION, STOP,
};

static int control_ready(int fd, uint32_t mask, void *data) {
    (void)mask;
    struct Fixture *f = data;
    enum Command command;
    assert(recv(fd, &command, sizeof(command), 0) == sizeof(command));
    switch (command) {
        case SNAPSHOT: break;
        case CLICK_WITHOUT_MOTION:
            wl_pointer_send_enter(f->pointer, 0, f->window,
                                  wl_fixed_from_double(37.75), wl_fixed_from_double(19.25));
            wl_pointer_send_button(f->pointer, 1, 200, 0x110, WL_POINTER_BUTTON_STATE_PRESSED);
            wl_pointer_send_frame(f->pointer);
            break;
        case MOTION:
            wl_pointer_send_motion(f->pointer, 201, wl_fixed_from_double(37.75), wl_fixed_from_double(19.25));
            wl_pointer_send_frame(f->pointer);
            break;
        case LEAVE_POINTER: wl_pointer_send_leave(f->pointer, 2, f->window); break;
        case REENTER:
            wl_pointer_send_enter(f->pointer, 3, f->window, wl_fixed_from_int(4), wl_fixed_from_int(8));
            wl_pointer_send_frame(f->pointer);
            break;
        case DROP_POINTER: wl_seat_send_capabilities(f->seat, 0); break;
        case ADD_POINTER: wl_seat_send_capabilities(f->seat, WL_SEAT_CAPABILITY_POINTER); break;
        case ENTER_ONE: wl_surface_send_enter(f->window, f->output[0]); break;
        case ENTER_TWO: wl_surface_send_enter(f->window, f->output[1]); break;
        case SCALE_THREE_PENDING: wl_output_send_scale(f->output[1], 3); break;
        case SCALE_DONE: wl_output_send_done(f->output[1]); break;
        case LEAVE_TWO: wl_surface_send_leave(f->window, f->output[1]); break;
        case REMOVE_TWO: wl_global_remove(f->second_output); break;
        /* wp_fractional_scale_v1.preferred_scale */
        case PREFER_240: wl_resource_post_event(f->fractional, 0, 240u); break;
        case PREFER_150: wl_resource_post_event(f->fractional, 0, 150u); break;
        case ORDERED_MOTION: {
            uint64_t wrap = (UINT64_C(1) << 32) * 1000;
            uint64_t foreign_us = (UINT64_C(418248) << 32) | 931632304u;
            /* Related clocks first, then the observed shape of an unrelated motion clock. */
            raw_motion(f, wrap - 1100, -3, 5);
            wl_pointer_send_button(f->pointer, 1, UINT32_MAX, 0x110,
                WL_POINTER_BUTTON_STATE_PRESSED);
            raw_motion(f, wrap - 700, 7, -2);
            raw_motion(f, foreign_us, 11, -7);
            wl_pointer_send_button(f->pointer, 2, 0, 0x110, WL_POINTER_BUTTON_STATE_RELEASED);
            raw_motion(f, foreign_us + 350, 1, 2);
            wl_pointer_send_button(f->pointer, 3, 1, 0x110, WL_POINTER_BUTTON_STATE_PRESSED);
            break;
        }
        case RELEASE_AFTER_CAPTURE:
            wl_pointer_send_button(f->pointer, 4, 2, 0x110, WL_POINTER_BUTTON_STATE_RELEASED);
            break;
        case OVERFLOW_MOTION:
            for (unsigned i = 0; i < HGFX_MAX_EVENTS + 2; ++i)
                raw_motion(f, 5000000 + i, (int)i, 0);
            break;
        case STOP: wl_display_terminate(f->display); break;
    }
    wl_display_flush_clients(f->display);
    assert(send(fd, &f->seen, sizeof(f->seen), 0) == sizeof(f->seen));
    return 0;
}

static void *run_compositor(void *arg) {
    wl_display_run(arg);
    return NULL;
}

static struct Observed command(int fd, HgfxWindow *window, enum Command action) {
    struct Observed seen;
    assert(send(fd, &action, sizeof(action), 0) == sizeof(action));
    assert(recv(fd, &seen, sizeof(seen), 0) == sizeof(seen));
    if (window) {
        struct wl_display *display = hgfx_win_wayland_display(window);
        assert(wl_display_roundtrip(display) >= 0); /* receive compositor events */
        assert(wl_display_roundtrip(display) >= 0); /* send requests generated by callbacks */
    }
    return seen;
}

static void expect_scale(HgfxWindow *window, HgfxInputState *input, uint32_t scale, int changed) {
    uint32_t width = 0, height = 0, actual = 0;
    int resized = 0;
    hgfx_win_get_info(window, &width, &height, &actual, NULL, NULL, &resized);
    assert(actual == scale && width == 320 * scale / 120 && height == 180 * scale / 120);
    assert(resized == changed);
    HgfxInputEvent ev;
    assert(hgfx_input_drain_events(input, (uint8_t *)&ev, sizeof(ev)) == changed);
    if (changed) assert(ev.kind == HGFX_EVENT_RESIZE && ev.code == width && ev.value == height);
}

static void expect_cursor(int fd, enum Cursor cursor, uint32_t serial, unsigned requests,
                          unsigned commits, int locked) {
    struct Observed seen = command(fd, NULL, SNAPSHOT);
    assert(seen.cursor == cursor && seen.serial == serial && seen.cursor_requests == requests);
    assert(seen.cursor_commits == commits && seen.locked == locked);
}

static void test_cursor(HgfxWindow *window, HgfxInputState *input, int fd, enum Cursor visible) {
    unsigned fallback = visible == SURFACE;
    command(fd, window, CLICK_WITHOUT_MOTION);
    HgfxInputEvent ev[2];
    assert(hgfx_input_drain_events(input, (uint8_t *)ev, sizeof(ev)) == 2);
    assert(ev[0].kind == HGFX_EVENT_MOUSE_POS && ev[0].code == 37 && ev[0].value == 19);
    assert(ev[1].kind == HGFX_EVENT_MOUSE_BUTTON && ev[1].code == 0x110 && ev[1].value == 1);
    command(fd, window, MOTION);
    HgfxInputEvent motion;
    assert(hgfx_input_drain_events(input, (uint8_t *)&motion, sizeof(motion)) == 1);
    assert(motion.kind == ev[0].kind && motion.code == ev[0].code && motion.value == ev[0].value);
    expect_cursor(fd, visible, 0, 1, fallback, 0);

    assert(hgfx_win_set_cursor_locked(window, 1) == HGFX_OK);
    command(fd, window, SNAPSHOT);
    expect_cursor(fd, HIDDEN, 0, 2, fallback, 1);
    assert(hgfx_win_set_cursor_locked(window, 0) == HGFX_OK);
    command(fd, window, SNAPSHOT);
    expect_cursor(fd, visible, 0, 3, 2 * fallback, 0);

    command(fd, window, LEAVE_POINTER);
    assert(hgfx_win_set_cursor_locked(window, 1) == HGFX_OK);
    command(fd, window, SNAPSHOT);
    expect_cursor(fd, visible, 0, 3, 2 * fallback, 1);
    assert(hgfx_win_set_cursor_locked(window, 0) == HGFX_OK);
    command(fd, window, SNAPSHOT);
    expect_cursor(fd, visible, 0, 3, 2 * fallback, 0);
    assert(hgfx_win_set_cursor_locked(window, 1) == HGFX_OK);
    command(fd, window, REENTER);
    expect_cursor(fd, HIDDEN, 3, 4, 2 * fallback, 1);
    assert(hgfx_win_set_cursor_locked(window, 0) == HGFX_OK);
    command(fd, window, SNAPSHOT);
    expect_cursor(fd, visible, 3, 5, 3 * fallback, 0);

    command(fd, window, DROP_POINTER);
    struct Observed seen = command(fd, NULL, SNAPSHOT);
    assert(seen.cursor_surfaces_destroyed == fallback);
    assert(seen.shape_devices_destroyed == 1 - fallback);
    command(fd, window, ADD_POINTER);
    command(fd, window, CLICK_WITHOUT_MOTION);
    expect_cursor(fd, visible, 0, 6, 4 * fallback, 0);
    assert(hgfx_input_drain_events(input, NULL, sizeof(HgfxInputEvent) * HGFX_MAX_EVENTS) == 3);
}

static void test_ordered_motion(HgfxWindow *w, HgfxInputState *input, int fd) {
    HgfxPointerSample samples[HGFX_MAX_EVENTS];
    uint64_t meta[3];
    assert(hgfx_pointer_drain(input, (uint8_t *)samples, sizeof(samples), meta, 3) > 0);
    uint64_t initial_epoch = meta[1];
    assert(hgfx_win_set_cursor_locked(w, 1) == HGFX_OK);
    command(fd, w, SNAPSHOT);
    command(fd, w, ORDERED_MOTION);
    assert(hgfx_pointer_drain(input, (uint8_t *)samples, 2 * sizeof(samples[0]), meta, 3) == 2);
    assert(meta[0] == 0 && meta[1] == initial_epoch + 1);
    const uint64_t wrap_ns = (UINT64_C(1) << 32) * 1000000;
    const uint64_t foreign_ns = ((UINT64_C(418248) << 32) | 931632304u) * 1000u;
    assert(samples[0].kind == HGFX_POINTER_EPOCH && samples[0].epoch == meta[1]);
    assert(samples[0].time_ns == 0 && (samples[0].flags & HGFX_POINTER_CLOCK_MASK) == 0);
    assert(samples[1].kind == HGFX_POINTER_MOTION && samples[1].epoch == meta[1]);
    assert(samples[1].flags == (HGFX_POINTER_FOCUSED | HGFX_POINTER_CAPTURED |
        HGFX_POINTER_RAW | HGFX_POINTER_CLOCK_WAYLAND_RELATIVE));
    assert(samples[1].dx_fp16 == -3 * 65536 && samples[1].dy_fp16 == 5 * 65536);
    assert(samples[1].time_ns == wrap_ns - 1100000);
    assert(hgfx_pointer_drain(input, (uint8_t *)samples, sizeof(samples), meta, 3) == 6);
    const uint32_t kinds[] = { HGFX_POINTER_BUTTON, HGFX_POINTER_MOTION, HGFX_POINTER_MOTION,
        HGFX_POINTER_BUTTON, HGFX_POINTER_MOTION, HGFX_POINTER_BUTTON };
    const uint64_t times[] = { wrap_ns - 1000000, wrap_ns - 700000, foreign_ns,
        wrap_ns, foreign_ns + 350000, wrap_ns + 1000000 };
    for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
        assert(samples[i].kind == kinds[i] && samples[i].time_ns == times[i] &&
            samples[i].epoch == meta[1]);
        if (kinds[i] == HGFX_POINTER_BUTTON) {
            assert((samples[i].flags & HGFX_POINTER_CLOCK_MASK) == HGFX_POINTER_CLOCK_WAYLAND_BUTTON);
            assert(samples[i].code == 0x110 && samples[i].value == (i != 3));
        } else {
            assert((samples[i].flags & HGFX_POINTER_CLOCK_MASK) == HGFX_POINTER_CLOCK_WAYLAND_RELATIVE);
        }
    }
    assert(samples[1].dx_fp16 == 7 * 65536 && samples[1].dy_fp16 == -2 * 65536);
    assert(samples[2].dx_fp16 == 11 * 65536 && samples[2].dy_fp16 == -7 * 65536);

    assert(hgfx_win_set_cursor_locked(w, 0) == HGFX_OK);
    command(fd, w, RELEASE_AFTER_CAPTURE);
    assert(hgfx_pointer_drain(input, (uint8_t *)samples, sizeof(samples), meta, 3) == 2);
    assert(samples[0].kind == HGFX_POINTER_EPOCH && samples[0].epoch == initial_epoch + 2);
    assert(samples[1].kind == HGFX_POINTER_BUTTON && samples[1].value == 0 &&
        samples[1].epoch == meta[1] && samples[1].time_ns == wrap_ns + 2000000 &&
        samples[1].flags == (HGFX_POINTER_FOCUSED | HGFX_POINTER_CLOCK_WAYLAND_BUTTON));
    command(fd, w, OVERFLOW_MOTION);
    assert(hgfx_pointer_drain(input, (uint8_t *)samples, sizeof(samples), meta, 3) == HGFX_MAX_EVENTS);
    assert(meta[0] == 2 && meta[1] == initial_epoch + 2 && meta[2] == HGFX_POINTER_FOCUSED);
    for (unsigned i = 0; i < HGFX_MAX_EVENTS; ++i) {
        assert(samples[i].dx_fp16 == (int64_t)(i + 2) * 65536 && samples[i].epoch == meta[1]);
        assert(samples[i].time_ns == (UINT64_C(5000002) + i) * 1000u);
        assert(samples[i].flags == (HGFX_POINTER_FOCUSED | HGFX_POINTER_RAW |
            HGFX_POINTER_CLOCK_WAYLAND_RELATIVE));
    }
    assert(hgfx_pointer_drain(input, NULL, 0, meta, 3) == 0 && meta[0] == 2);
}

static void test_session(int fractional) {
    int wire[2], control[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, wire) == 0);
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, control) == 0);
    struct Fixture f = { .display = wl_display_create(), .control = control[1], .seen.buffer_scale = 1 };
    assert(f.display && wl_display_init_shm(f.display) == 0);
    struct Global globals[] = {
        { &f, &wl_compositor_interface, 4, 0 },
        { &f, &wl_seat_interface, 7, 0 },
        { &f, &wl_output_interface, 2, 1 },
        { &f, &wl_output_interface, 4, 2 },
        { &f, &xdg_wm_base_interface, 2, 0 },
        { &f, &zwp_pointer_constraints_v1_interface, 1, 0 },
        { &f, &zwp_relative_pointer_manager_v1_interface, 1, 0 },
        { &f, &wp_viewporter_interface, 1, 0 },
        { &f, &wp_fractional_scale_manager_v1_interface, 1, 0 },
        { &f, &wp_cursor_shape_manager_v1_interface, 1, 0 },
    };
    size_t count = sizeof(globals) / sizeof(globals[0]);
    if (!fractional) count -= 3;
    for (size_t i = 0; i < count; ++i) {
        struct Global *g = &globals[i];
        struct wl_global *global = wl_global_create(f.display, g->iface, g->version, g, bind_global);
        assert(global);
        if (g->output_scale == 2) f.second_output = global;
    }
    struct wl_event_source *source = wl_event_loop_add_fd(wl_display_get_event_loop(f.display),
                                                          f.control, WL_EVENT_READABLE, control_ready, &f);
    assert(source && wl_client_create(f.display, wire[1]));
    pthread_t thread;
    assert(pthread_create(&thread, NULL, run_compositor, f.display) == 0);
    char socket_env[24];
    snprintf(socket_env, sizeof(socket_env), "%d", wire[0]);
    assert(setenv("WAYLAND_SOCKET", socket_env, 1) == 0);

    HgfxInputState input = {0};
    HgfxWindow *window = hgfx_win_create(320, 180, NULL, &input);
    assert(window);
    int fd = control[0];
    expect_scale(window, &input, 120, 0);
    command(fd, window, ENTER_ONE);
    expect_scale(window, &input, 120, 0);
    command(fd, window, ENTER_TWO);
    expect_scale(window, &input, 240, 1);
    assert(command(fd, NULL, SNAPSHOT).buffer_scale == 2);

    if (fractional) {
        command(fd, window, PREFER_240);
        expect_scale(window, &input, 240, 0);
        assert(command(fd, NULL, SNAPSHOT).buffer_scale == 1);
        command(fd, window, PREFER_150);
        expect_scale(window, &input, 150, 1);
    }
    command(fd, window, SCALE_THREE_PENDING);
    expect_scale(window, &input, fractional ? 150 : 240, 0);
    command(fd, window, SCALE_DONE);
    expect_scale(window, &input, fractional ? 150 : 360, !fractional);
    command(fd, window, LEAVE_TWO);
    expect_scale(window, &input, fractional ? 150 : 120, !fractional);
    command(fd, window, ENTER_TWO);
    expect_scale(window, &input, fractional ? 150 : 360, !fractional);
    command(fd, window, REMOVE_TWO);
    expect_scale(window, &input, fractional ? 150 : 120, !fractional);
    struct Observed seen = command(fd, NULL, SNAPSHOT);
    assert(seen.buffer_scale == 1);
    if (fractional) assert(seen.viewport_width == 320 && seen.viewport_height == 180);
    test_cursor(window, &input, fd, fractional ? SHAPE : SURFACE);
    test_ordered_motion(window, &input, fd);

    hgfx_win_destroy(window);
    command(fd, NULL, STOP);
    assert(pthread_join(thread, NULL) == 0);
    wl_event_source_remove(source);
    wl_global_destroy(f.second_output);
    wl_display_destroy_clients(f.display);
    wl_display_destroy(f.display);
    close(control[0]);
    close(control[1]);
}

static void *worker_thread_check(void *arg) {
    uint32_t *out = arg;
    *out = hgfx_is_initial_thread();
    return NULL;
}

static void test_initial_thread_and_missing_display(void) {
    assert(hgfx_is_initial_thread() == 1u);
    uint32_t worker_is_initial = 1u;
    pthread_t worker;
    assert(pthread_create(&worker, NULL, worker_thread_check, &worker_is_initial) == 0);
    assert(pthread_join(worker, NULL) == 0);
    assert(worker_is_initial == 0u);

    assert(unsetenv("WAYLAND_SOCKET") == 0);
    assert(unsetenv("WAYLAND_DISPLAY") == 0);
    hgfx_clear_create_error();
    HgfxInputState input = {0};
    assert(hgfx_win_create(320, 180, NULL, &input) == NULL);
    uint8_t msg[256] = {0};
    int32_t n = hgfx_last_create_error(msg, sizeof(msg) - 1u);
    assert(n > 0);
    msg[n] = '\0';
    assert(strstr((const char *)msg, "WAYLAND_DISPLAY") != NULL);

    /* Compositor without wl_compositor/xdg_wm_base reports missing globals. */
    int wire[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, wire) == 0);
    struct wl_display *empty_dpy = wl_display_create();
    assert(empty_dpy && wl_client_create(empty_dpy, wire[1]));
    pthread_t server;
    assert(pthread_create(&server, NULL, run_compositor, empty_dpy) == 0);
    char socket_env[24];
    snprintf(socket_env, sizeof(socket_env), "%d", wire[0]);
    assert(setenv("WAYLAND_SOCKET", socket_env, 1) == 0);
    hgfx_clear_create_error();
    assert(hgfx_win_create(320, 180, NULL, &input) == NULL);
    memset(msg, 0, sizeof(msg));
    n = hgfx_last_create_error(msg, sizeof(msg) - 1u);
    assert(n > 0);
    msg[n] = '\0';
    assert(strstr((const char *)msg, "wl_compositor") != NULL);
    assert(strstr((const char *)msg, "xdg_wm_base") != NULL);
    wl_display_terminate(empty_dpy);
    assert(pthread_join(server, NULL) == 0);
    wl_display_destroy_clients(empty_dpy);
    wl_display_destroy(empty_dpy);
    assert(unsetenv("WAYLAND_SOCKET") == 0);
}

int main(void) {
    test_initial_thread_and_missing_display();
    test_session(0);
    test_session(1);
    puts("Wayland cursor, pointer enter, and output scaling passed");
    return 0;
}
