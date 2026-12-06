/*
 * Display listing and window placement through the public API on the Metal backend (the CI
 * darwin job runs it). A headless context must list the fixed display and modes that
 * c/hgfx_display.c declares; a window must list the runner's screens and resize to each
 * placement. Exclusive mode captures the display, which a hosted runner may refuse: the test
 * prints the result, and checks the resize only when the capture was granted.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "hgfx.h"
#include "hgfx_display_layout.h"

#define MAX_DISPLAYS 8u
#define MAX_MODES 256u

/* Drains the input queue; returns whether it held a resize, and the last one's size. */
static int take_resize(void *ctx, uint32_t *w, uint32_t *h) {
    HgfxInputEvent events[32];
    int32_t count = hgfx_poll_input(ctx, (uint8_t *)events, sizeof(events), NULL, 0u);
    assert(count >= 0);
    int found = 0;
    for (int32_t i = 0; i < count; ++i) {
        if (events[i].kind != HGFX_EVENT_RESIZE) continue;
        *w = events[i].code;
        *h = events[i].value;
        found = 1;
    }
    return found;
}

static void expect_resize(void *ctx, uint32_t w, uint32_t h) {
    uint32_t got_w = 0u, got_h = 0u;
    if (!take_resize(ctx, &got_w, &got_h) || got_w != w || got_h != h) {
        fprintf(stderr, "expected a resize to %ux%u, got %ux%u\n", w, h, got_w, got_h);
        exit(1);
    }
}

static void headless(void) {
    void *ctx = hgfx_create(32u, 24u, HGFX_FLAG_HEADLESS, NULL, 0u, NULL, 0u);
    assert(ctx != NULL);
    uint32_t d[HGFX_DISPLAY_WORDS];
    assert(hgfx_get_displays(ctx, d, HGFX_DISPLAY_WORDS) == 1);
    assert(d[HGFX_DISPLAY_ID] == 7u && (int32_t)d[HGFX_DISPLAY_X] == -1920 &&
           d[HGFX_DISPLAY_Y] == 120u);
    assert(d[HGFX_DISPLAY_PIXEL_W] == 3200u && d[HGFX_DISPLAY_PIXEL_H] == 1800u &&
           d[HGFX_DISPLAY_SCALE_X120] == 240u && d[HGFX_DISPLAY_PRIMARY] == 1u);

    /* Room for three of the five modes: three are written, the sentinel survives, and the
     * full count comes back. */
    uint32_t m[3u * HGFX_MODE_WORDS + 1u];
    m[3u * HGFX_MODE_WORDS] = 0xdeadbeefu;
    assert(hgfx_get_display_modes(ctx, 7u, m, 3u * HGFX_MODE_WORDS) == 5);
    const uint32_t expected[9] = { 3200u, 1800u, 59940u, 3840u, 2160u, 60000u,
                                   2560u, 1440u, 144000u };
    for (unsigned i = 0u; i < 9u; ++i) assert(m[i] == expected[i]);
    assert(m[3u * HGFX_MODE_WORDS] == 0xdeadbeefu);

    uint32_t info[6];
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_EXCLUSIVE, 7u, 2560u, 1440u, 59940u) ==
           HGFX_ERR_INVALID_ARG);
    uint32_t w = 0u, h = 0u;
    assert(!take_resize(ctx, &w, &h));
    assert(hgfx_get_surface_info(ctx, info, 6u) == HGFX_OK);
    assert(info[0] == 32u && info[1] == 24u && info[2] == 120u);
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_WINDOWED, 7u, 800u, 600u, 0u) == HGFX_OK);
    expect_resize(ctx, 1600u, 1200u);
    assert(hgfx_get_surface_info(ctx, info, 6u) == HGFX_OK);
    assert(info[0] == 1600u && info[1] == 1200u && info[2] == 240u);
    assert(hgfx_destroy(ctx) == HGFX_OK);
    printf("headless display records and placement passed\n");
}

static uint64_t area(const uint32_t *mode) {
    return (uint64_t)mode[HGFX_MODE_PIXEL_W] * mode[HGFX_MODE_PIXEL_H];
}

static void windowed(void) {
    void *ctx = hgfx_create(320u, 200u, 0u, NULL, 0u, NULL, 0u);
    assert(ctx != NULL);
    uint32_t d[MAX_DISPLAYS * HGFX_DISPLAY_WORDS];
    int32_t n = hgfx_get_displays(ctx, d, MAX_DISPLAYS * HGFX_DISPLAY_WORDS);
    assert(n >= 1 && (uint32_t)n <= MAX_DISPLAYS);
    const uint32_t *main_display = NULL;
    unsigned primaries = 0u;
    for (int32_t i = 0; i < n; ++i) {
        const uint32_t *r = d + (uint32_t)i * HGFX_DISPLAY_WORDS;
        printf("display %u at %d,%d: %ux%u points, %ux%u pixels, scale %u/120, %u mHz%s%s\n",
               r[HGFX_DISPLAY_ID], (int32_t)r[HGFX_DISPLAY_X], (int32_t)r[HGFX_DISPLAY_Y],
               r[HGFX_DISPLAY_LOGICAL_W], r[HGFX_DISPLAY_LOGICAL_H], r[HGFX_DISPLAY_PIXEL_W],
               r[HGFX_DISPLAY_PIXEL_H], r[HGFX_DISPLAY_SCALE_X120], r[HGFX_DISPLAY_REFRESH_MHZ],
               r[HGFX_DISPLAY_PRIMARY] ? ", primary" : "", r[HGFX_DISPLAY_CURRENT] ? ", current" : "");
        if (r[HGFX_DISPLAY_PRIMARY]) {
            ++primaries;
            main_display = r;
        }
    }
    assert(primaries == 1u);
    uint32_t id = main_display[HGFX_DISPLAY_ID], scale = main_display[HGFX_DISPLAY_SCALE_X120];

    static uint32_t m[MAX_MODES * HGFX_MODE_WORDS];
    int32_t k = hgfx_get_display_modes(ctx, id, m, MAX_MODES * HGFX_MODE_WORDS);
    assert(k >= 1 && (uint32_t)k <= MAX_MODES);
    for (int32_t i = 0; i < k; ++i) {
        const uint32_t *a = m + (uint32_t)i * HGFX_MODE_WORDS;
        printf("mode %ux%u at %u mHz\n", a[0], a[1], a[2]);
        /* After the native mode the list is largest first, and no mode repeats. */
        if (i >= 2) assert(area(a - HGFX_MODE_WORDS) >= area(a));
        for (int32_t j = 0; j < i; ++j) {
            const uint32_t *b = m + (uint32_t)j * HGFX_MODE_WORDS;
            assert(a[0] != b[0] || a[1] != b[1] || a[2] != b[2]);
        }
    }

    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_BORDERLESS, id ^ 0x80000000u, 0u, 0u, 0u) ==
           HGFX_ERR_INVALID_ARG);
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_BORDERLESS, id, 0u, 0u, 0u) == HGFX_OK);
    expect_resize(ctx, main_display[HGFX_DISPLAY_PIXEL_W], main_display[HGFX_DISPLAY_PIXEL_H]);
    assert(hgfx_set_window_placement(ctx, HGFX_PLACE_WINDOWED, id, 640u, 400u, 0u) == HGFX_OK);
    expect_resize(ctx, (640u * scale + 60u) / 120u, (400u * scale + 60u) / 120u);

    const uint32_t *mode = m;
    int32_t rc = hgfx_set_window_placement(ctx, HGFX_PLACE_EXCLUSIVE, id, mode[0], mode[1],
                                           mode[2]);
    printf("exclusive %ux%u at %u mHz: %d\n", mode[0], mode[1], mode[2], rc);
    assert(rc == HGFX_OK || rc == HGFX_ERR_UNSUPPORTED);
    uint32_t w = 0u, h = 0u;
    if (rc == HGFX_OK) {
        assert(take_resize(ctx, &w, &h));
        printf("exclusive surface %ux%u\n", w, h);
        assert(w == mode[0] && h == mode[1]);
        assert(hgfx_set_window_placement(ctx, HGFX_PLACE_WINDOWED, id, 640u, 400u, 0u) ==
               HGFX_OK);
        expect_resize(ctx, (640u * scale + 60u) / 120u, (400u * scale + 60u) / 120u);
    } else {
        assert(!take_resize(ctx, &w, &h));
    }
    assert(hgfx_destroy(ctx) == HGFX_OK);
    printf("window display listing and placement passed\n");
}

int main(void) {
    headless();
    windowed();
    return 0;
}
