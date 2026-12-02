#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "hgfx.h"
#include "hgfx_cmd.h"
#include "hgfx_internal.h"
#include "test_cpu_oracle.h"

enum { W = 64, H = 64 };

typedef struct RenderPush {
    uint32_t texture_id;
    float value;
    float clip_z;
    uint32_t shape;
} RenderPush;

static void draw_triangle(OracleCmdBuf *cb, RenderPush pc) {
    cmd_push_const(cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0, &pc, sizeof(pc));
    cmd_draw_indexed(cb, 3, 1, 0, 0, 0);
}

static void set_region(OracleCmdBuf *cb, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                       const float depth_range[2]) {
    cmd_u16(cb, HGFX_OP_SET_DYNAMIC_STATE);
    cmd_u16(cb, depth_range ? 56u : 48u);
    cmd_u32(cb, HGFX_DYN_VIEWPORT | HGFX_DYN_SCISSOR | HGFX_DYN_CULL_MODE);
    cmd_f32(cb, 0); cmd_f32(cb, 0); cmd_f32(cb, W); cmd_f32(cb, H);
    cmd_u32(cb, x); cmd_u32(cb, y); cmd_u32(cb, w); cmd_u32(cb, h);
    cmd_u32(cb, 0); cmd_f32(cb, 0);
    if (depth_range) {
        cmd_f32(cb, depth_range[0]);
        cmd_f32(cb, depth_range[1]);
    }
}

static void submit_readback(HgfxContext *ctx, OracleCmdBuf *cb, uint32_t output_id,
                            HgfxBuffer *readback, float pixels[H][W]) {
    cmd_end_render(cb);
    cmd_copy_tex_to_buf(cb, output_id, hgfx_buffer_bindless_id(ctx, readback), 0, W, H);
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    int rc = hgfx_frame_encode(ctx, cb->buf, cb->len);
    if (rc != HGFX_OK) fprintf(stderr, "frame encode returned %d\n", rc);
    assert(rc == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    assert(hgfx_download_u8(ctx, readback, 0, (uint8_t *)pixels, W * H * sizeof(float)) == HGFX_OK);
    assert(hgfx_internal_validation_error_count(ctx) == 0);
    cmd_reset(cb);
}

static HgfxPipeline *make_pipeline(HgfxContext *ctx, const char *shader_dir, const char *fragment,
                                   uint32_t depth_fmt, uint32_t samples) {
    char path[512];
    size_t vs_size, fs_size;
    snprintf(path, sizeof(path), "%s/render_targets_vs.spv", shader_dir);
    uint8_t *vs = oracle_read_file(path, &vs_size);
    snprintf(path, sizeof(path), "%s/%s.spv", shader_dir, fragment);
    uint8_t *fs = oracle_read_file(path, &fs_size);
    assert(vs && fs);
    uint32_t flags = depth_fmt ? HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE : 0;
    uint32_t desc[] = { 0, HGFX_FORMAT_R32_FLOAT, depth_fmt, samples, flags, sizeof(RenderPush), 0, 0 };
    HgfxPipeline *pipeline = hgfx_create_graphics_pipeline(ctx, vs, vs_size, fs, fs_size, desc, 8);
    assert(pipeline);
    free(vs);
    free(fs);
    return pipeline;
}

static HgfxTexture *make_target(HgfxContext *ctx, uint32_t format, uint32_t usage, uint32_t samples) {
    uint32_t desc[] = { W, H, 1, 1, format, usage, samples };
    HgfxTexture *target = hgfx_create_texture(ctx, desc, 7);
    assert(target);
    return target;
}

static void test_publish(HgfxContext *ctx, uint32_t producer, uint32_t sampled, uint32_t output,
                         uint32_t index, HgfxBuffer *readback, HgfxPipeline *fill, HgfxPipeline *read,
                         uint32_t samples) {
    const uint32_t resolve = (samples == 1) ? HGFX_TEX_ID_NONE : sampled;
    const uint32_t store = (samples == 1) ? HGFX_STORE_STORE : HGFX_STORE_RESOLVE;
    const float clear[4] = {0};
    float pixels[H][W];
    OracleCmdBuf cb;
    cmd_init(&cb, 4096);
    for (unsigned frame = 0; frame < 2; ++frame) {
        cmd_begin_render(&cb, producer, resolve, HGFX_TEX_ID_NONE,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, store, 0, 0, samples), clear, 1, W, H);
        cmd_bind_graphics(&cb, hgfx_pipeline_id(fill));
        cmd_bind_index(&cb, index, 0, HGFX_INDEX_U32);
        for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
            set_region(&cb, (quadrant & 1u) * (W / 2), (quadrant >> 1u) * (H / 2), W / 2, H / 2, NULL);
            draw_triangle(&cb, (RenderPush){ .value = (float)((quadrant ^ (3u * frame)) + 1u) / 8.0f });
        }
        cmd_end_render(&cb);
        cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_SAMPLED);
        cmd_begin_render(&cb, output, HGFX_TEX_ID_NONE, HGFX_TEX_ID_NONE,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, 0, 0, 1), clear, 1, W, H);
        cmd_bind_graphics(&cb, hgfx_pipeline_id(read));
        cmd_set_viewport_scissor(&cb, W, H);
        draw_triangle(&cb, (RenderPush){ .texture_id = sampled });
        submit_readback(ctx, &cb, output, readback, pixels);
        for (unsigned y = 0; y < H; ++y) {
            for (unsigned x = 0; x < W; ++x) {
                /* At a scissor seam, a multisampled pixel can contain samples from both sides. */
                if (samples > 1 && (x == W / 2 - 1 || x == W / 2 || y == H / 2 - 1 || y == H / 2)) {
                    continue;
                }
                unsigned quadrant = (x >= W / 2) + 2u * (y >= H / 2);
                float expected = (float)((quadrant ^ (3u * frame)) + 1u) / 8.0f;
                if (pixels[y][x] != expected) {
                    fprintf(stderr, "%ux producer, frame %u, pixel (%u, %u): got %g, expected %g\n",
                            samples, frame, x, y, pixels[y][x], expected);
                    abort();
                }
            }
        }
    }
    printf("R32 %ux producer, two frames and four swapped quadrants passed\n", samples);
    cmd_free(&cb);
}

static void test_depth_bands(HgfxContext *ctx, uint32_t output, uint32_t depth, uint32_t index,
                             HgfxBuffer *readback, HgfxPipeline *pipeline) {
    const float clear[4] = {0};
    const float bands[2][2] = {{0, 0.4f}, {0.6f, 1}};
    const RenderPush triangles[2] = {
        { .value = 0.25f, .clip_z = 0.8f, .shape = 1 },
        { .value = 0.75f, .clip_z = 0.2f, .shape = 2 },
    };
    float pixels[H][W];
    OracleCmdBuf cb;
    cmd_init(&cb, 4096);
    for (unsigned order = 0; order < 2; ++order) {
        cmd_begin_render(&cb, output, HGFX_TEX_ID_NONE, depth,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE,
                                                HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1),
                         clear, 1, W, H);
        cmd_bind_graphics(&cb, hgfx_pipeline_id(pipeline));
        cmd_bind_index(&cb, index, 0, HGFX_INDEX_U32);
        for (unsigned draw = 0; draw < 2; ++draw) {
            unsigned tri = draw ^ order;
            set_region(&cb, 0, 0, W, H, bands[tri]);
            draw_triangle(&cb, triangles[tri]);
        }
        submit_readback(ctx, &cb, output, readback, pixels);
        assert(pixels[60][5] == 0.25f);    /* Near triangle only. */
        assert(pixels[60][58] == 0.75f);   /* Far triangle only. */
        assert(pixels[36][32] == 0.25f);   /* Intersection. The near band wins even with larger clip Z. */
        assert(pixels[2][32] == 0);        /* Clear color. */
    }
    puts("disjoint depth bands passed in both draw orders");
    cmd_free(&cb);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    HgfxContext *ctx = hgfx_create(W, H, HGFX_FLAG_HEADLESS | HGFX_FLAG_VALIDATION, NULL, 0, NULL, 0);
    assert(ctx);
    HgfxTexture *sampled = make_target(ctx, HGFX_FORMAT_R32_FLOAT, HGFX_TEX_RT | HGFX_TEX_SAMPLED, 1);
    HgfxTexture *output = make_target(ctx, HGFX_FORMAT_R32_FLOAT, HGFX_TEX_RT | HGFX_TEX_TRANSFER_SRC, 1);
    HgfxTexture *msaa = make_target(ctx, HGFX_FORMAT_R32_FLOAT, HGFX_TEX_RT | HGFX_TEX_MEMORYLESS, 4);
    HgfxTexture *depth = make_target(ctx, HGFX_FORMAT_D32_FLOAT, HGFX_TEX_DEPTH, 1);
    HgfxBuffer *idx = hgfx_create_buffer(ctx, 3 * sizeof(uint32_t), HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
    HgfxBuffer *rb = hgfx_create_buffer(ctx, W * H * sizeof(float), HGFX_USAGE_READBACK);
    assert(idx && rb);
    const uint32_t indices[] = {0, 1, 2};
    assert(hgfx_upload_u32(ctx, idx, 0, indices, 3) == HGFX_OK);
    HgfxPipeline *fill = make_pipeline(ctx, argv[1], "fill_target_fs", 0, 1);
    HgfxPipeline *fill_msaa = make_pipeline(ctx, argv[1], "fill_target_fs", 0, 4);
    HgfxPipeline *read = make_pipeline(ctx, argv[1], "read_target_fs", 0, 1);
    HgfxPipeline *depth_test = make_pipeline(ctx, argv[1], "fill_target_fs", HGFX_FORMAT_D32_FLOAT, 1);
    const uint32_t source = hgfx_texture_bindless_id(ctx, sampled, 0);
    const uint32_t dest = hgfx_texture_bindless_id(ctx, output, 0);
    const uint32_t index = hgfx_buffer_bindless_id(ctx, idx);
    test_publish(ctx, source, source, dest, index, rb, fill, read, 1);
    test_publish(ctx, hgfx_texture_bindless_id(ctx, msaa, 0), source, dest, index, rb, fill_msaa, read, 4);
    test_depth_bands(ctx, dest, hgfx_texture_bindless_id(ctx, depth, 0), index, rb, depth_test);
    hgfx_destroy_pipeline(depth_test);
    hgfx_destroy_pipeline(read);
    hgfx_destroy_pipeline(fill_msaa);
    hgfx_destroy_pipeline(fill);
    hgfx_destroy_buffer(rb);
    hgfx_destroy_buffer(idx);
    hgfx_destroy_texture(depth);
    hgfx_destroy_texture(msaa);
    hgfx_destroy_texture(output);
    hgfx_destroy_texture(sampled);
    hgfx_destroy(ctx);
    puts("render target tests passed with zero Vulkan validation errors");
}
