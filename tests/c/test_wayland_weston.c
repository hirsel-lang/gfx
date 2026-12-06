/*
 * Display listing and window placement through the public hgfx API on a real compositor:
 * weston's headless backend with one output of the size given on the command line
 * (tools/weston-law.sh starts it). The output must be listed with that size and one mode, and
 * a borderless then a windowed placement must each arrive as one resize of the size asked for.
 * The law presents empty frames while it waits, as an application does: weston applies an
 * acknowledged state only when the client commits a frame, and it compares a new request against
 * the committed state, so a placement sent between the acknowledgement and that commit is lost.
 */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx.h"
#include "hgfx_display_layout.h"

/* Presents one empty frame, which commits the window's surface, and says whether it did; a
 * frame that begins with a status (a resized swapchain) presents nothing. */
static int present(void *ctx, void *camera) {
    uint64_t timing[7];
    int32_t rc = hgfx_frame_begin(ctx, timing, 7u);
    assert(rc >= 0);
    if (rc != HGFX_OK) return 0;
    assert(hgfx_frame_encode(ctx, NULL, 0u) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, camera, 0u, NULL, 0u) == HGFX_OK);
    return 1;
}

/* Presents frames until a resize arrives, then one frame at the new size, or fails after 500
 * frames. */
static void expect_resize(void *ctx, void *camera, uint32_t width, uint32_t height) {
    for (int frames = 0; frames < 500; ++frames) {
        HgfxInputEvent events[16];
        int32_t count = hgfx_poll_input(ctx, (uint8_t *)events, sizeof(events), NULL, 0u);
        assert(count >= 0);
        for (int32_t i = 0; i < count; ++i) {
            if (events[i].kind != HGFX_EVENT_RESIZE) continue;
            if (events[i].code != width || events[i].value != height) {
                fprintf(stderr, "resize %ux%u, expected %ux%u\n", events[i].code,
                        events[i].value, width, height);
                exit(1);
            }
            for (int tries = 0; !present(ctx, camera); ++tries) assert(tries < 8);
            return;
        }
        present(ctx, camera);
    }
    fprintf(stderr, "no resize to %ux%u arrived\n", width, height);
    exit(1);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s OUTPUT_WIDTH OUTPUT_HEIGHT\n", argv[0]);
        return 2;
    }
    uint32_t out_w = (uint32_t)strtoul(argv[1], NULL, 10);
    uint32_t out_h = (uint32_t)strtoul(argv[2], NULL, 10);

    void *ctx = hgfx_create(320u, 200u, 0u, (const uint8_t *)"hgfx_weston", 11u, NULL, 0u);
    assert(ctx != NULL);
    void *camera = hgfx_create_buffer(ctx, 16u, HGFX_USAGE_HOST_RING | HGFX_USAGE_UNIFORM);
    assert(camera != NULL);
    present(ctx, camera);

    uint32_t displays[2 * HGFX_DISPLAY_WORDS];
    assert(hgfx_get_displays(ctx, displays, 2u * HGFX_DISPLAY_WORDS) == 1);
    const uint32_t *d = displays;
    uint32_t id = d[HGFX_DISPLAY_ID];
    assert(d[HGFX_DISPLAY_PIXEL_W] == out_w && d[HGFX_DISPLAY_PIXEL_H] == out_h);
    assert(d[HGFX_DISPLAY_LOGICAL_W] == out_w && d[HGFX_DISPLAY_LOGICAL_H] == out_h);
    assert(d[HGFX_DISPLAY_SCALE_X120] == 120u && d[HGFX_DISPLAY_PRIMARY] == 0u);

    uint32_t modes[4 * HGFX_MODE_WORDS];
    assert(hgfx_get_display_modes(ctx, id, modes, 4u * HGFX_MODE_WORDS) == 1);
    assert(modes[HGFX_MODE_PIXEL_W] == out_w && modes[HGFX_MODE_PIXEL_H] == out_h);
    assert(modes[HGFX_MODE_REFRESH_MHZ] == d[HGFX_DISPLAY_REFRESH_MHZ]);

    assert(hgfx_get_display_modes(ctx, id + 1u, modes, 4u * HGFX_MODE_WORDS) ==
           HGFX_ERR_INVALID_ARG);
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_BORDERLESS, id + 1u, 0u, 0u, 0u) ==
           HGFX_ERR_INVALID_ARG);
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_EXCLUSIVE, id, out_w, out_h,
                                     modes[HGFX_MODE_REFRESH_MHZ]) == HGFX_ERR_UNSUPPORTED);

    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_BORDERLESS, id, 0u, 0u, 0u) == HGFX_OK);
    expect_resize(ctx, camera, out_w, out_h);
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_WINDOWED, id, out_w / 2u, out_h / 2u, 0u) ==
           HGFX_OK);
    expect_resize(ctx, camera, out_w / 2u, out_h / 2u);

    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    assert(hgfx_destroy_buffer(camera) == HGFX_OK);
    assert(hgfx_destroy(ctx) == HGFX_OK);
    printf("Wayland display listing and placement on weston passed\n");
    return 0;
}
