/*
 * Display and mode records, placement checks, and the headless backend's fixed display, shared
 * by the Vulkan and Metal backends. The record layout is c/hgfx_display_layout.h, which
 * restates gfx.hirsel's layout constants; a gfx law checks the two agree.
 */
#include <stdlib.h>

#include "hgfx_display_layout.h"
#include "hgfx_internal.h"

/* The headless backend's one display, and its modes in no particular order with one repeat, so
 * the headless laws in tests/headless/readback.hirsel see the ordering and the de-duplication. */
static const HgfxDisplay g_headless_display = {
    .id = 7u, .x = -1920, .y = 120,
    .logical_w = 1600u, .logical_h = 900u, .pixel_w = 3200u, .pixel_h = 1800u,
    .scale_x120 = 240u, .refresh_mhz = 59940u, .primary = 1u, .current = 0u,
};

static const HgfxDisplayMode g_headless_modes[] = {
    { 1920u, 1080u,  60000u, 0u },
    { 3840u, 2160u,  60000u, 0u },
    { 3200u, 1800u,  59940u, 1u },
    { 2560u, 1440u, 144000u, 0u },
    { 1920u, 1080u,  60000u, 0u },
    { 2560u, 1440u,  60000u, 0u },
};

#define HEADLESS_MODE_COUNT ((uint32_t)(sizeof(g_headless_modes) / sizeof(g_headless_modes[0])))

static int mode_before(const void *pa, const void *pb) {
    const HgfxDisplayMode *a = pa, *b = pb;
    if (a->native != b->native) return a->native ? -1 : 1;
    uint64_t area_a = (uint64_t)a->pixel_w * a->pixel_h, area_b = (uint64_t)b->pixel_w * b->pixel_h;
    if (area_a != area_b) return area_a > area_b ? -1 : 1;
    if (a->pixel_w != b->pixel_w) return a->pixel_w > b->pixel_w ? -1 : 1;
    if (a->refresh_mhz != b->refresh_mhz) return a->refresh_mhz > b->refresh_mhz ? -1 : 1;
    return 0;
}

uint32_t hgfx_display_modes_order(HgfxDisplayMode *modes, uint32_t count) {
    if (count == 0u) return 0u;
    qsort(modes, count, sizeof(*modes), mode_before);
    uint32_t kept = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        if (hgfx_display_mode_listed(modes, kept, modes[i].pixel_w, modes[i].pixel_h,
                                     modes[i].refresh_mhz)) continue;
        modes[kept++] = modes[i];
    }
    return kept;
}

int hgfx_display_mode_listed(const HgfxDisplayMode *modes, uint32_t count,
                             uint32_t pixel_w, uint32_t pixel_h, uint32_t refresh_mhz) {
    for (uint32_t i = 0u; i < count; ++i) {
        if (modes[i].pixel_w == pixel_w && modes[i].pixel_h == pixel_h &&
            modes[i].refresh_mhz == refresh_mhz) return 1;
    }
    return 0;
}

int32_t hgfx_placement_check(uint32_t kind, uint32_t width, uint32_t height) {
    if (kind > HGFX_PLACE_EXCLUSIVE) return HGFX_ERR_INVALID_ARG;
    if (kind == HGFX_PLACE_WINDOWED && (width == 0u || height == 0u)) return HGFX_ERR_INVALID_ARG;
    return HGFX_OK;
}

static int32_t write_displays(const HgfxDisplay *d, int32_t count, uint32_t *out, uint64_t out_len) {
    if (count < 0) return count;
    uint64_t room = out ? out_len / HGFX_DISPLAY_WORDS : 0u;
    for (uint64_t i = 0u; i < (uint64_t)count && i < room; ++i) {
        uint32_t *r = out + i * HGFX_DISPLAY_WORDS;
        r[HGFX_DISPLAY_ID] = d[i].id;
        r[HGFX_DISPLAY_X] = (uint32_t)d[i].x;
        r[HGFX_DISPLAY_Y] = (uint32_t)d[i].y;
        r[HGFX_DISPLAY_LOGICAL_W] = d[i].logical_w;
        r[HGFX_DISPLAY_LOGICAL_H] = d[i].logical_h;
        r[HGFX_DISPLAY_PIXEL_W] = d[i].pixel_w;
        r[HGFX_DISPLAY_PIXEL_H] = d[i].pixel_h;
        r[HGFX_DISPLAY_SCALE_X120] = d[i].scale_x120;
        r[HGFX_DISPLAY_REFRESH_MHZ] = d[i].refresh_mhz;
        r[HGFX_DISPLAY_PRIMARY] = d[i].primary ? 1u : 0u;
        r[HGFX_DISPLAY_CURRENT] = d[i].current ? 1u : 0u;
    }
    return count;
}

static int32_t write_modes(HgfxDisplayMode *m, int32_t count, uint32_t *out, uint64_t out_len) {
    if (count < 0) return count;
    uint32_t n = hgfx_display_modes_order(m, (uint32_t)count);
    uint64_t room = out ? out_len / HGFX_MODE_WORDS : 0u;
    for (uint64_t i = 0u; i < n && i < room; ++i) {
        uint32_t *r = out + i * HGFX_MODE_WORDS;
        r[HGFX_MODE_PIXEL_W] = m[i].pixel_w;
        r[HGFX_MODE_PIXEL_H] = m[i].pixel_h;
        r[HGFX_MODE_REFRESH_MHZ] = m[i].refresh_mhz;
    }
    return (int32_t)n;
}

int32_t hgfx_display_get_displays(HgfxWindow *win, uint32_t *out, uint64_t out_len) {
    if (!win) return write_displays(&g_headless_display, 1, out, out_len);
    HgfxDisplay *d = NULL;
    int32_t count = hgfx_win_get_displays(win, &d);
    int32_t rc = write_displays(d, count, out, out_len);
    free(d);
    return rc;
}

int32_t hgfx_display_get_modes(HgfxWindow *win, uint32_t display_id,
                               uint32_t *out, uint64_t out_len) {
    if (!win) {
        if (display_id != g_headless_display.id) return HGFX_ERR_INVALID_ARG;
        HgfxDisplayMode m[HEADLESS_MODE_COUNT];
        for (uint32_t i = 0u; i < HEADLESS_MODE_COUNT; ++i) m[i] = g_headless_modes[i];
        return write_modes(m, (int32_t)HEADLESS_MODE_COUNT, out, out_len);
    }
    HgfxDisplayMode *m = NULL;
    int32_t count = hgfx_win_get_display_modes(win, display_id, &m);
    int32_t rc = write_modes(m, count, out, out_len);
    free(m);
    return rc;
}

static uint32_t pixel_extent(uint32_t logical, uint32_t scale_x120) {
    uint64_t px = ((uint64_t)logical * scale_x120 + 60u) / 120u;
    return px > UINT32_MAX ? UINT32_MAX : (uint32_t)px;
}

int32_t hgfx_display_place(HgfxWindow *win, HgfxInputState *input, uint32_t kind,
                           uint32_t display_id, uint32_t width, uint32_t height,
                           uint32_t refresh_mhz, uint32_t *pixel_w, uint32_t *pixel_h,
                           uint32_t *scale_x120) {
    int32_t rc = hgfx_placement_check(kind, width, height);
    if (rc != HGFX_OK) return rc;
    if (win) return hgfx_win_place(win, kind, display_id, width, height, refresh_mhz);

    const HgfxDisplay *d = &g_headless_display;
    if (display_id != d->id) return HGFX_ERR_INVALID_ARG;
    uint32_t pw = d->pixel_w, ph = d->pixel_h;
    if (kind == HGFX_PLACE_WINDOWED) {
        pw = pixel_extent(width, d->scale_x120);
        ph = pixel_extent(height, d->scale_x120);
    } else if (kind == HGFX_PLACE_EXCLUSIVE) {
        if (!hgfx_display_mode_listed(g_headless_modes, HEADLESS_MODE_COUNT, width, height,
                                      refresh_mhz)) return HGFX_ERR_INVALID_ARG;
        pw = width;
        ph = height;
    }
    *pixel_w = pw;
    *pixel_h = ph;
    *scale_x120 = d->scale_x120;
    HgfxInputEvent ev = {0};
    ev.kind = HGFX_EVENT_RESIZE;
    ev.code = pw;
    ev.value = ph;
    ev.time_ms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
    hgfx_input_push_event(input, &ev);
    return HGFX_OK;
}
