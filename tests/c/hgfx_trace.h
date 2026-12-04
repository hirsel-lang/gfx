/*
 * Call trace for replaying a native Gfx test on another backend.
 *
 * Force-include this header (cc -include tests/c/hgfx_trace.h) into a test
 * that calls the public API. Each hgfx_* call still runs natively; the trace
 * records its arguments, payload bytes, the native return value and every
 * readback's bytes as JSON lines in $HGFX_TRACE. Shader blobs are named by
 * the stem of the matching .spv file in $HGFX_TRACE_SHADERS, which is also
 * the record name in shaders/out/wgsl/manifest.json. tests/web replays the
 * trace in a browser and compares each readback with the native bytes.
 */
#ifndef HGFX_TRACE_H
#define HGFX_TRACE_H

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx.h"
#include "hgfx_internal.h"

static FILE *hgfx_trace_out;
static void *hgfx_trace_handles[8192];
static uint32_t hgfx_trace_count;

static FILE *hgfx_trace_file(void) {
    if (!hgfx_trace_out) {
        const char *path = getenv("HGFX_TRACE");
        if (!path) { fprintf(stderr, "hgfx_trace: set HGFX_TRACE\n"); exit(2); }
        hgfx_trace_out = fopen(path, "w");
        if (!hgfx_trace_out) { perror(path); exit(2); }
    }
    return hgfx_trace_out;
}

/* Handles are numbered in creation order; 0 is NULL. */
static uint32_t hgfx_trace_new(void *p) {
    if (!p) return 0;
    if (hgfx_trace_count + 1 >= sizeof(hgfx_trace_handles) / sizeof(hgfx_trace_handles[0])) {
        fprintf(stderr, "hgfx_trace: too many handles\n"); exit(2);
    }
    hgfx_trace_handles[++hgfx_trace_count] = p;
    return hgfx_trace_count;
}

static uint32_t hgfx_trace_ref(void *p) {
    if (!p) return 0;
    for (uint32_t i = hgfx_trace_count; i > 0; i--) if (hgfx_trace_handles[i] == p) return i;
    fprintf(stderr, "hgfx_trace: unknown handle %p\n", p); exit(2);
}

static void hgfx_trace_hex(const char *key, const void *data, uint64_t len) {
    FILE *f = hgfx_trace_file();
    const uint8_t *b = (const uint8_t *)data;
    fprintf(f, ",\"%s\":\"", key);
    for (uint64_t i = 0; i < len; i++) fprintf(f, "%02x", b ? b[i] : 0u);
    fputc('"', f);
}

static void hgfx_trace_u32s(const char *key, const uint32_t *v, uint64_t n) {
    FILE *f = hgfx_trace_file();
    fprintf(f, ",\"%s\":[", key);
    for (uint64_t i = 0; i < n; i++) fprintf(f, "%s%u", i ? "," : "", v[i]);
    fputc(']', f);
}

static void hgfx_trace_end(int64_t ret) { fprintf(hgfx_trace_file(), ",\"ret\":%lld}\n", (long long)ret); fflush(hgfx_trace_out); }

static void hgfx_trace_shader(const char *key, const uint8_t *blob, uint64_t len) {
    const char *dir = getenv("HGFX_TRACE_SHADERS");
    DIR *d = dir ? opendir(dir) : NULL;
    if (!d) { fprintf(stderr, "hgfx_trace: set HGFX_TRACE_SHADERS to the .spv directory\n"); exit(2); }
    struct dirent *e;
    char path[1024];
    while ((e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name);
        if (n < 5 || strcmp(e->d_name + n - 4, ".spv") != 0) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        FILE *s = fopen(path, "rb");
        if (!s) continue;
        uint8_t *buf = (uint8_t *)malloc(len + 1);
        size_t got = fread(buf, 1, len + 1, s);
        fclose(s);
        int same = got == len && memcmp(buf, blob, len) == 0;
        free(buf);
        if (same) {
            fprintf(hgfx_trace_file(), ",\"%s\":\"%.*s\"", key, (int)(n - 4), e->d_name);
            closedir(d);
            return;
        }
    }
    closedir(d);
    fprintf(stderr, "hgfx_trace: shader blob of %llu bytes matches no .spv in %s\n", (unsigned long long)len, dir);
    exit(2);
}

#define HGFX_TRACE_OP(name) fprintf(hgfx_trace_file(), "{\"op\":\"%s\"", name)

static void *hgfx_trace_create(uint32_t w, uint32_t h, uint32_t flags, const uint8_t *t, uint64_t tl,
                               const uint8_t *c, uint64_t cl) {
    void *r = hgfx_create(w, h, flags, t, tl, c, cl);
    HGFX_TRACE_OP("create");
    fprintf(hgfx_trace_file(), ",\"width\":%u,\"height\":%u,\"flags\":%u", w, h, flags);
    hgfx_trace_end(hgfx_trace_new(r));
    return r;
}

static int32_t hgfx_trace_destroy(void *ctx) {
    HGFX_TRACE_OP("destroy");
    fprintf(hgfx_trace_file(), ",\"h\":%u", hgfx_trace_ref(ctx));
    int32_t r = hgfx_destroy(ctx);
    hgfx_trace_end(r);
    return r;
}

static int32_t hgfx_trace_surface_info(void *ctx, uint32_t *out, uint64_t n) {
    int32_t r = hgfx_get_surface_info(ctx, out, n);
    HGFX_TRACE_OP("surface_info");
    hgfx_trace_end(r);
    return r;
}

static void *hgfx_trace_compute(void *ctx, const uint8_t *s, uint64_t sl, const uint32_t *spec, uint64_t spec_len,
                                uint32_t push) {
    void *r = hgfx_create_compute_pipeline(ctx, s, sl, spec, spec_len, push);
    HGFX_TRACE_OP("create_compute_pipeline");
    hgfx_trace_shader("entry", s, sl);
    hgfx_trace_u32s("spec", spec, spec_len);
    fprintf(hgfx_trace_file(), ",\"push\":%u,\"id\":%u", push, r ? hgfx_pipeline_id(r) : 0u);
    hgfx_trace_end(hgfx_trace_new(r));
    return r;
}

static void *hgfx_trace_graphics(void *ctx, const uint8_t *vs, uint64_t vl, const uint8_t *fs, uint64_t fl,
                                 const uint32_t *desc, uint64_t dl) {
    void *r = hgfx_create_graphics_pipeline(ctx, vs, vl, fs, fl, desc, dl);
    HGFX_TRACE_OP("create_graphics_pipeline");
    hgfx_trace_shader("vs", vs, vl);
    hgfx_trace_shader("fs", fs, fl);
    hgfx_trace_u32s("desc", desc, dl);
    fprintf(hgfx_trace_file(), ",\"id\":%u", r ? hgfx_pipeline_id(r) : 0u);
    hgfx_trace_end(hgfx_trace_new(r));
    return r;
}

static int32_t hgfx_trace_destroy_handle(const char *op, void *h, int32_t (*fn)(void *)) {
    HGFX_TRACE_OP(op);
    fprintf(hgfx_trace_file(), ",\"h\":%u", hgfx_trace_ref(h));
    int32_t r = fn(h);
    hgfx_trace_end(r);
    return r;
}

static void *hgfx_trace_buffer(void *ctx, uint64_t size, uint32_t usage) {
    void *r = hgfx_create_buffer(ctx, size, usage);
    HGFX_TRACE_OP("create_buffer");
    fprintf(hgfx_trace_file(), ",\"size\":%llu,\"usage\":%u,\"id\":%u", (unsigned long long)size, usage,
            r ? hgfx_buffer_bindless_id(ctx, r) : 0u);
    hgfx_trace_end(hgfx_trace_new(r));
    return r;
}

static int32_t hgfx_trace_upload(void *ctx, void *dst, uint64_t off, const void *src, uint64_t bytes, int32_t r) {
    (void)ctx;
    HGFX_TRACE_OP("upload");
    fprintf(hgfx_trace_file(), ",\"dst\":%u,\"off\":%llu", hgfx_trace_ref(dst), (unsigned long long)off);
    hgfx_trace_hex("data", src, bytes);
    hgfx_trace_end(r);
    return r;
}
static int32_t hgfx_trace_upload_u8(void *ctx, void *dst, uint64_t off, const uint8_t *src, uint64_t len) {
    return hgfx_trace_upload(ctx, dst, off, src, len, hgfx_upload_u8(ctx, dst, off, src, len));
}
static int32_t hgfx_trace_upload_u32(void *ctx, void *dst, uint64_t off, const uint32_t *src, uint64_t n) {
    return hgfx_trace_upload(ctx, dst, off, src, n * 4u, hgfx_upload_u32(ctx, dst, off, src, n));
}
static int32_t hgfx_trace_upload_f32(void *ctx, void *dst, uint64_t off, const float *src, uint64_t n) {
    return hgfx_trace_upload(ctx, dst, off, src, n * 4u, hgfx_upload_f32(ctx, dst, off, src, n));
}

static void hgfx_trace_readback(const char *op, void *buf, uint64_t off, const void *dst, uint64_t len, int32_t r) {
    HGFX_TRACE_OP(op);
    fprintf(hgfx_trace_file(), ",\"src\":%u,\"off\":%llu,\"len\":%llu", hgfx_trace_ref(buf),
            (unsigned long long)off, (unsigned long long)len);
    hgfx_trace_hex("expect", r == HGFX_OK ? dst : NULL, len);
    hgfx_trace_end(r);
}
static int32_t hgfx_trace_download(void *ctx, void *src, uint64_t off, uint8_t *dst, uint64_t len) {
    int32_t r = hgfx_download_u8(ctx, src, off, dst, len);
    hgfx_trace_readback("download", src, off, dst, len, r);
    return r;
}
static int32_t hgfx_trace_internal_readback(HgfxContext *ctx, HgfxBuffer *buf, uint64_t off, void *dst, uint64_t len) {
    int32_t r = hgfx_internal_readback_buffer(ctx, buf, off, dst, len);
    hgfx_trace_readback("readback", buf, off, dst, len, r);
    return r;
}

static void *hgfx_trace_texture(void *ctx, const uint32_t *desc, uint64_t n) {
    void *r = hgfx_create_texture(ctx, desc, n);
    HGFX_TRACE_OP("create_texture");
    hgfx_trace_u32s("desc", desc, n);
    fprintf(hgfx_trace_file(), ",\"id\":%u", r ? hgfx_texture_bindless_id(ctx, r, 0u) : 0u);
    hgfx_trace_end(hgfx_trace_new(r));
    return r;
}

static int32_t hgfx_trace_upload_texture(void *ctx, void *dst, uint32_t mip, uint32_t layer, const uint8_t *src,
                                         uint64_t len) {
    int32_t r = hgfx_upload_texture_u8(ctx, dst, mip, layer, src, len);
    HGFX_TRACE_OP("upload_texture");
    fprintf(hgfx_trace_file(), ",\"dst\":%u,\"mip\":%u,\"layer\":%u", hgfx_trace_ref(dst), mip, layer);
    hgfx_trace_hex("data", src, len);
    hgfx_trace_end(r);
    return r;
}

static int32_t hgfx_trace_frame_begin(void *ctx, uint64_t *t, uint64_t n) {
    int32_t r = hgfx_frame_begin(ctx, t, n);
    HGFX_TRACE_OP("frame_begin");
    hgfx_trace_end(r);
    return r;
}

static int32_t hgfx_trace_frame_encode(void *ctx, const uint8_t *cmd, uint64_t len) {
    int32_t r = hgfx_frame_encode(ctx, cmd, len);
    HGFX_TRACE_OP("frame_encode");
    hgfx_trace_hex("cmd", cmd, len);
    hgfx_trace_end(r);
    return r;
}

static int32_t hgfx_trace_latch(void *ctx, void *cam, uint64_t off, const float *v, uint64_t n) {
    int32_t r = hgfx_frame_latch_and_submit(ctx, cam, off, v, n);
    HGFX_TRACE_OP("latch_and_submit");
    fprintf(hgfx_trace_file(), ",\"camera\":%u,\"off\":%llu", hgfx_trace_ref(cam), (unsigned long long)off);
    hgfx_trace_hex("data", v, n * 4u);
    hgfx_trace_end(r);
    return r;
}

static int32_t hgfx_trace_wait_idle(void *ctx) {
    int32_t r = hgfx_wait_idle(ctx);
    HGFX_TRACE_OP("wait_idle");
    hgfx_trace_end(r);
    return r;
}

#define hgfx_create hgfx_trace_create
#define hgfx_destroy hgfx_trace_destroy
#define hgfx_get_surface_info hgfx_trace_surface_info
#define hgfx_create_compute_pipeline hgfx_trace_compute
#define hgfx_create_graphics_pipeline hgfx_trace_graphics
#define hgfx_destroy_pipeline(p) hgfx_trace_destroy_handle("destroy_pipeline", (p), hgfx_destroy_pipeline)
#define hgfx_create_buffer hgfx_trace_buffer
#define hgfx_destroy_buffer(b) hgfx_trace_destroy_handle("destroy_buffer", (b), hgfx_destroy_buffer)
#define hgfx_upload_u8 hgfx_trace_upload_u8
#define hgfx_upload_u32 hgfx_trace_upload_u32
#define hgfx_upload_f32 hgfx_trace_upload_f32
#define hgfx_download_u8 hgfx_trace_download
#define hgfx_internal_readback_buffer hgfx_trace_internal_readback
#define hgfx_create_texture hgfx_trace_texture
#define hgfx_destroy_texture(t) hgfx_trace_destroy_handle("destroy_texture", (t), hgfx_destroy_texture)
#define hgfx_upload_texture_u8 hgfx_trace_upload_texture
#define hgfx_frame_begin hgfx_trace_frame_begin
#define hgfx_frame_encode hgfx_trace_frame_encode
#define hgfx_frame_latch_and_submit hgfx_trace_latch
#define hgfx_wait_idle hgfx_trace_wait_idle

#endif /* HGFX_TRACE_H */
