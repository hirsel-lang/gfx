#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/IOLLEvent.h>
#import <Metal/Metal.h>
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx.h"
#include "hgfx_cmd.h"
#include "hgfx_internal.h"
#include "test_cpu_oracle.h"

static void post_modifier(CGKeyCode key, CGEventFlags flags) {
    CGEventRef cg = CGEventCreateKeyboardEvent(NULL, key, true);
    assert(cg != NULL);
    CGEventSetType(cg, kCGEventFlagsChanged);
    CGEventSetFlags(cg, flags);
    NSEvent *event = [NSEvent eventWithCGEvent:cg];
    CFRelease(cg);
    assert(event != nil && [event type] == NSEventTypeFlagsChanged);
    [NSApp postEvent:event atStart:NO];
}

static void test_modifier_events(void) {
    const struct {
        CGKeyCode left, right;
        CGEventFlags group, left_mask, right_mask;
    } modifiers[] = {
        {kVK_Shift, kVK_RightShift, kCGEventFlagMaskShift,
         NX_DEVICELSHIFTKEYMASK, NX_DEVICERSHIFTKEYMASK},
        {kVK_Control, kVK_RightControl, kCGEventFlagMaskControl,
         NX_DEVICELCTLKEYMASK, NX_DEVICERCTLKEYMASK},
        {kVK_Option, kVK_RightOption, kCGEventFlagMaskAlternate,
         NX_DEVICELALTKEYMASK, NX_DEVICERALTKEYMASK},
        {kVK_Command, kVK_RightCommand, kCGEventFlagMaskCommand,
         NX_DEVICELCMDKEYMASK, NX_DEVICERCMDKEYMASK},
    };
    HgfxContext *ctx = hgfx_create(64u, 64u, 0u, NULL, 0u, NULL, 0u);
    assert(ctx != NULL);
    HgfxInputEvent events[HGFX_MAX_EVENTS];
    int64_t mouse[6];
    assert(hgfx_poll_input(ctx, (uint8_t *)events, sizeof(events), mouse, 6u) >= 0);
    for (size_t i = 0; i < sizeof(modifiers) / sizeof(modifiers[0]); ++i) {
        CGKeyCode left = modifiers[i].left, right = modifiers[i].right;
        CGEventFlags group = modifiers[i].group;
        CGEventFlags left_mask = modifiers[i].left_mask, right_mask = modifiers[i].right_mask;
        post_modifier(left, group | left_mask);
        post_modifier(right, group | left_mask | right_mask);
        post_modifier(left, group | right_mask);
        post_modifier(right, 0);

        int32_t count = hgfx_poll_input(ctx, (uint8_t *)events, sizeof(events), mouse, 6u);
        assert(count >= 0);
        const CGKeyCode expected[] = { left, right, left, right };
        size_t seen = 0;
        for (int32_t j = 0; j < count; ++j) {
            HgfxInputEvent ev = events[j];
            if (ev.kind != HGFX_EVENT_KEY_DOWN && ev.kind != HGFX_EVENT_KEY_UP) continue;
            assert(seen < sizeof(expected) / sizeof(expected[0]));
            assert(ev.code == expected[seen] && ev.flags == 0);
            assert(ev.kind == (seen < 2 ? HGFX_EVENT_KEY_DOWN : HGFX_EVENT_KEY_UP));
            assert(ev.value == (seen < 2 ? 1u : 0u));
            ++seen;
        }
        assert(seen == sizeof(expected) / sizeof(expected[0]));
    }
    assert(hgfx_destroy(ctx) == HGFX_OK);
    printf("[darwin] Cocoa left/right modifier transitions passed\n");
}

/* A quad that winds clockwise on screen is a back face. With no dynamic state in the stream the
 * pipeline's own cull flag decides, over a viewport of the whole target. */
static void test_pipeline_cull_flags(HgfxContext *ctx) {
    enum { N = 8 };
    const float corners[4][2] = { {0, 0}, {N, 0}, {N, N}, {0, N} };
    uint8_t verts[4][24];
    memset(verts, 0, sizeof(verts));
    for (uint32_t i = 0; i < 4u; ++i) {
        const uint32_t white = 0xffffffffu;
        memcpy(verts[i], corners[i], 8u);
        memcpy(verts[i] + 16, &white, 4u);
    }
    const uint16_t order[6] = { 0, 1, 2, 0, 2, 3 };
    const uint8_t texel[4] = { 255, 255, 255, 255 };
    const uint32_t sampled[7] = { 1u, 1u, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_SAMPLED, 1u };
    const uint32_t color[7] = { N, N, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT | HGFX_TEX_TRANSFER_SRC, 1u };
    HgfxTexture *white = hgfx_create_texture(ctx, sampled, 7u);
    HgfxTexture *target = hgfx_create_texture(ctx, color, 7u);
    HgfxBuffer *vb = hgfx_create_buffer(ctx, sizeof(verts), HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *ib = hgfx_create_buffer(ctx, sizeof(order), HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
    HgfxBuffer *rb = hgfx_create_buffer(ctx, N * N * 4u, HGFX_USAGE_READBACK);
    assert(white && target && vb && ib && rb);
    assert(hgfx_upload_texture_u8(ctx, white, 0u, 0u, texel, 4u) == HGFX_OK);
    assert(hgfx_upload_u8(ctx, vb, 0u, (const uint8_t *)verts, sizeof(verts)) == HGFX_OK);
    assert(hgfx_upload_u8(ctx, ib, 0u, (const uint8_t *)order, sizeof(order)) == HGFX_OK);
    const uint32_t flags[2] = { HGFX_PSO_CULL_FRONT, HGFX_PSO_CULL_BACK };
    const uint8_t expected[2] = { 255u, 0u };
    for (uint32_t k = 0; k < 2u; ++k) {
        const uint32_t desc[8] = { 0u, HGFX_FORMAT_RGBA8_UNORM, 0u, 1u, flags[k], 20u, 5u, 5u };
        HgfxPipeline *pso = hgfx_create_graphics_pipeline(ctx, (const uint8_t *)"vs_ui", 5u,
            (const uint8_t *)"fs_ui", 5u, desc, 8u);
        assert(pso);
        struct { uint32_t vb, tex, sampler; float sx, sy; } push = {
            hgfx_buffer_bindless_id(ctx, vb), hgfx_texture_bindless_id(ctx, white, 0u), 1u, 1.0f / N, 1.0f / N,
        };
        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        assert(hgfx_frame_begin(ctx, NULL, 0u) == HGFX_OK);
        OracleCmdBuf cb;
        cmd_init(&cb, 1024u);
        cmd_begin_render(&cb, hgfx_texture_bindless_id(ctx, target, 0u), HGFX_TEX_ID_NONE, HGFX_TEX_ID_NONE,
            hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, 0u, 0u, 1u), black, 0.0f, N, N);
        cmd_bind_graphics(&cb, hgfx_pipeline_id(pso));
        cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &push, sizeof(push));
        cmd_bind_index(&cb, hgfx_buffer_bindless_id(ctx, ib), 0u, HGFX_INDEX_U16);
        cmd_draw_indexed(&cb, 6u, 1u, 0u, 0, 0u);
        cmd_end_render(&cb);
        cmd_copy_tex_to_buf(&cb, hgfx_texture_bindless_id(ctx, target, 0u), hgfx_buffer_bindless_id(ctx, rb), 0u, N, N);
        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, NULL, 0u, NULL, 0u) == HGFX_OK);
        uint8_t px[N * N * 4];
        assert(hgfx_internal_readback_buffer(ctx, rb, 0u, px, sizeof(px)) == HGFX_OK);
        for (uint32_t i = 0; i < N * N; ++i) {
            assert(px[i * 4u] == expected[k] && px[i * 4u + 3u] == 255u);
        }
        cmd_free(&cb);
        hgfx_destroy_pipeline(pso);
    }
    hgfx_destroy_texture(white); hgfx_destroy_texture(target);
    hgfx_destroy_buffer(vb); hgfx_destroy_buffer(ib); hgfx_destroy_buffer(rb);
    printf("[darwin] pipeline cull flags passed\n");
}

static void copy_words(OracleCmdBuf *cb, uint32_t src, uint32_t dst, uint32_t words) {
    cmd_u16(cb, HGFX_OP_COPY_BUFFER); cmd_u16(cb, 40);
    cmd_u32(cb, src); cmd_u32(cb, dst); cmd_u32(cb, 0);
    cmd_u64(cb, 0); cmd_u64(cb, 0); cmd_u64(cb, 4u * words);
}

/* The MSL in this library comes from tests/headless/compute.hirsel. */
static void test_generated_compute(HgfxContext *ctx) {
    enum { lanes = 64, words = 4096 * lanes };
    const char *tile = "exchange", *math = "strict_math";
    HgfxPipeline *exchange = hgfx_create_compute_pipeline(
        ctx, (const uint8_t *)tile, strlen(tile), NULL, 0, 4);
    HgfxPipeline *numbers = hgfx_create_compute_pipeline(
        ctx, (const uint8_t *)math, strlen(math), NULL, 0, 20);
    assert(exchange && numbers);
    HgfxBuffer *state = hgfx_create_buffer(ctx, words * 4, HGFX_USAGE_STORAGE | HGFX_USAGE_DEVICE_ONLY);
    HgfxBuffer *staging = hgfx_create_buffer(ctx, lanes * 4, HGFX_USAGE_HOST_RING);
    HgfxBuffer *history = hgfx_create_buffer(ctx, words * 4, HGFX_USAGE_READBACK);
    HgfxBuffer *results = hgfx_create_buffer(ctx, lanes * 12, HGFX_USAGE_STORAGE | HGFX_USAGE_READBACK);
    assert(state && staging && history && results);
    uint32_t seed[lanes];
    for (uint32_t i = 0; i < lanes; ++i) seed[i] = 7 * i + 13;
    assert(hgfx_upload_u32(ctx, staging, 0, seed, lanes) == HGFX_OK);
    uint32_t slot = hgfx_buffer_bindless_id(ctx, state);
    uint32_t args[] = {hgfx_buffer_bindless_id(ctx, results), 0x3f800001u, 0x3f800002u,
                       0x3fc00000u, 0x3f800000u};
    OracleCmdBuf cb;
    cmd_init(&cb, 384);
    for (unsigned step = 0; step < 3; ++step) {
        cmd_reset(&cb);
        assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
        if (step == 0) {
            copy_words(&cb, hgfx_buffer_bindless_id(ctx, staging), slot, lanes);
            cmd_fill_zero(&cb, slot, lanes * 4, (words - lanes) * 4);
            cmd_barrier(&cb, HGFX_BARRIER_TRANSFER_TO_SHADER);
        }
        cmd_bind_compute(&cb, hgfx_pipeline_id(exchange));
        cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0, &slot, sizeof(slot));
        for (unsigned mask = 1; mask < 8; ++mask) {
            cmd_dispatch(&cb, mask & 1 ? 0 : words / lanes, mask & 2 ? 0 : 1, mask & 4 ? 0 : 1);
        }
        cmd_dispatch(&cb, words / lanes, 1, 1);
        if (step == 2) {
            cmd_bind_compute(&cb, hgfx_pipeline_id(numbers));
            cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0, args, sizeof(args));
            cmd_dispatch(&cb, 1, 1, 1);
            copy_words(&cb, slot, hgfx_buffer_bindless_id(ctx, history), words);
        }
        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
        assert(hgfx_wait_idle(ctx) == HGFX_OK);
    }
    cmd_free(&cb);
    uint32_t *actual = malloc(words * sizeof(*actual));
    assert(actual && hgfx_download_u8(ctx, history, 0, (uint8_t *)actual, words * 4) == HGFX_OK);
    for (uint32_t i = 0; i < words; ++i) {
        uint32_t initial = i < lanes ? seed[i] : 0;
        assert(actual[i] == initial + 3 * (i + 80 * (63 - i % lanes) + 360));
    }
    free(actual);
    float values[3 * lanes];
    assert(hgfx_download_u8(ctx, results, 0, (uint8_t *)values, sizeof(values)) == HGFX_OK);
    for (unsigned i = 0; i < lanes; ++i) {
        assert(fabs(values[i] - log(1.5)) < 0x1p-21);
        assert(fabs(values[i + lanes] - tanh(1.0)) < 1.25e-6);
        assert(values[i + 2 * lanes] == 1.0f);
    }
    hgfx_destroy_buffer(results); hgfx_destroy_buffer(history);
    hgfx_destroy_buffer(staging); hgfx_destroy_buffer(state);
    hgfx_destroy_pipeline(numbers); hgfx_destroy_pipeline(exchange);
    printf("[darwin] generated exchange, Log, Tanh, strict and device-only state x3 passed\n");
}

/*
 * macOS Metal 3 smoke test:
 *   1. Verifies compile and link against the Metal and Cocoa source objects plus Apple frameworks.
 *   2. If a Metal device exists on the runner (MTLCreateSystemDefaultDevice != nil),
 *      runs headless Metal offscreen Quad8 vs CPU rasterizer + late-latch proof.
 *      If the CI runner has no Metal GPU, the test fails: a run without a device proves nothing.
 */

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *metallib_path = (argc > 1) ? argv[1] : "shaders/out/hgfx_shaders.metallib";
        printf("=== hirsel.ai/gfx Darwin Metal 3 Smoke Suite ===\n");

        id<MTLDevice> probe = MTLCreateSystemDefaultDevice();
        if (!probe) {
            fprintf(stderr, "[darwin] FAIL: no Metal GPU device on this runner; the device "
                    "tests did not run.\n");
            return 1;
        }
        printf("[darwin] Metal device found: %s (unified=%d)\n",
               [[probe name] UTF8String], (int)[probe hasUnifiedMemory]);
        [probe release];
        test_modifier_events();

        HgfxContext *ctx = hgfx_create(64u, 64u, HGFX_FLAG_HEADLESS,
                                       (const uint8_t *)"hgfx_metal_smoke", 16u, NULL, 0u);
        assert(ctx != NULL);

        uint32_t sinfo[6] = {0};
        assert(hgfx_get_surface_info(ctx, sinfo, 6u) == HGFX_OK);
        assert(sinfo[4] == HGFX_BACKEND_METAL);

        size_t lib_len = 0;
        uint8_t *lib_bytes = oracle_read_file(metallib_path, &lib_len);
        assert(lib_bytes != NULL && lib_len > 0);
        assert(hgfx_load_shader_library(ctx, lib_bytes, lib_len) == HGFX_OK);
        free(lib_bytes);

        uint32_t c_spec[1] = { 1u };
        const char *cull_name = "cs_voxel_cull";
        HgfxPipeline *pso_cull = hgfx_create_compute_pipeline(
            ctx, (const uint8_t *)cull_name, strlen(cull_name), c_spec, 1u, 32u);
        assert(pso_cull != NULL);

        const char *vs_name = "vs_voxel";
        const char *fs_name = "fs_voxel_opaque";
        uint32_t g1x_desc[8] = {
            2u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 1u,
            HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 40u,
            (uint32_t)strlen(vs_name), (uint32_t)strlen(fs_name)
        };
        HgfxPipeline *pso_vox = hgfx_create_graphics_pipeline(
            ctx, (const uint8_t *)vs_name, strlen(vs_name),
            (const uint8_t *)fs_name, strlen(fs_name), g1x_desc, 8u);
        assert(pso_vox != NULL);

        /* Instanced-mesh pipeline (shaders/mesh_instanced.slang, docs/layouts.md#mesh). */
        const char *mvs_name = "vs_mesh";
        const char *mfs_name = "fs_mesh";
        uint32_t mesh_desc[8] = {
            7u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 1u,
            HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 32u,
            (uint32_t)strlen(mvs_name), (uint32_t)strlen(mfs_name)
        };
        HgfxPipeline *pso_mesh = hgfx_create_graphics_pipeline(
            ctx, (const uint8_t *)mvs_name, strlen(mvs_name),
            (const uint8_t *)mfs_name, strlen(mfs_name), mesh_desc, 8u);
        assert(pso_mesh != NULL);
        printf("[darwin] Metal instanced-mesh pipeline created\n");

        const uint32_t W = 64u, H = 64u;
        HgfxBuffer *buf_idx  = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_quad = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_blk  = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_cull = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_vis  = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_ind  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_INDIRECT | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_cam  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_UNIFORM | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_rb   = hgfx_create_buffer(ctx, W * H * 4u, HGFX_USAGE_READBACK);
        HgfxBuffer *buf_pal  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        assert(buf_pal != NULL);
        hgfx_upload_u32(ctx, buf_pal, 0u, oracle_palette, ORACLE_PALETTE_LEN);

        uint16_t quad_indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
        hgfx_upload_u8(ctx, buf_idx, 0u, (const uint8_t *)quad_indices, sizeof(quad_indices));

        OracleQuad8 quads[3];
        quads[0] = oracle_pack_quad8(1u, 1u, 3u, 4u, 4u, 4u, 3u, 3u, 3u, 3u, 1u, 15u);
        quads[1] = oracle_pack_quad8(3u, 3u, 5u, 4u, 4u, 4u, 3u, 2u, 1u, 3u, 2u, 12u);
        quads[2] = oracle_pack_quad8(0u, 0u, 1u, 2u, 2u, 4u, 2u, 2u, 2u, 2u, 3u, 10u);
        hgfx_upload_u32(ctx, buf_quad, 0u, (const uint32_t *)quads, 6u);

        OracleBlockDesc blk;
        memset(&blk, 0, sizeof(blk));
        blk.aabb_max[0] = 8.0f; blk.aabb_max[1] = 8.0f; blk.aabb_max[2] = 8.0f;
        blk.quad_count_and_dir = 3u | (6u << 8);
        hgfx_upload_u8(ctx, buf_blk, 0u, (const uint8_t *)&blk, sizeof(blk));

        OracleCullUniforms cu;
        memset(&cu, 0, sizeof(cu));
        cu.planes[0][0] =  1; cu.planes[0][3] = 100.0f;
        cu.planes[1][0] = -1; cu.planes[1][3] = 100.0f;
        cu.planes[2][1] =  1; cu.planes[2][3] = 100.0f;
        cu.planes[3][1] = -1; cu.planes[3][3] = 100.0f;
        cu.planes[4][2] =  1; cu.planes[4][3] = 100.0f;
        cu.planes[5][2] = -1; cu.planes[5][3] = 100.0f;
        cu.cam_pos[0] = 4.0f; cu.cam_pos[1] = 4.0f; cu.cam_pos[2] = 20.0f;
        cu.block_count = 1u;
        hgfx_upload_u8(ctx, buf_cull, 0u, (const uint8_t *)&cu, sizeof(cu));

        uint32_t td_c[7] = { W, H, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT | HGFX_TEX_TRANSFER_SRC, 1u };
        uint32_t td_d[7] = { W, H, 1u, 1u, HGFX_FORMAT_D32_FLOAT,   HGFX_TEX_DEPTH, 1u };
        HgfxTexture *tex_c = hgfx_create_texture(ctx, td_c, 7u);
        HgfxTexture *tex_d = hgfx_create_texture(ctx, td_d, 7u);

        uint32_t id_idx  = hgfx_buffer_bindless_id(ctx, buf_idx);
        uint32_t id_quad = hgfx_buffer_bindless_id(ctx, buf_quad);
        uint32_t id_blk  = hgfx_buffer_bindless_id(ctx, buf_blk);
        uint32_t id_cull = hgfx_buffer_bindless_id(ctx, buf_cull);
        uint32_t id_vis  = hgfx_buffer_bindless_id(ctx, buf_vis);
        uint32_t id_ind  = hgfx_buffer_bindless_id(ctx, buf_ind);
        uint32_t id_cam  = hgfx_buffer_bindless_id(ctx, buf_cam);
        uint32_t id_rb   = hgfx_buffer_bindless_id(ctx, buf_rb);
        uint32_t id_c    = hgfx_texture_bindless_id(ctx, tex_c, 0u);
        uint32_t id_d    = hgfx_texture_bindless_id(ctx, tex_d, 0u);

        float vp[16];
        oracle_mat4_ortho(0.0f, 8.0f, 0.0f, 8.0f, 0.0f, 10.0f, vp);
        float clear_col[4] = { 0.05f, 0.08f, 0.12f, 1.0f };
        float sun_dir[3]   = { 0.3f, 0.7f, 0.65f };
        float ambient      = 0.35f;

        OracleCmdBuf cb;
        cmd_init(&cb, 8192);
        uint64_t timing[7] = {0};
        assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);

        cmd_fill_zero(&cb, id_ind, 0u, 20u);
        cmd_barrier(&cb, HGFX_BARRIER_TRANSFER_TO_SHADER);
        cmd_bind_compute(&cb, 1u);
        OracleCullPush cp = { id_blk, id_cull, id_vis, id_ind, 1u, {0, 0, 0} };
        cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0u, &cp, sizeof(cp));
        cmd_dispatch(&cb, 1u, 1u, 1u);
        cmd_barrier(&cb, HGFX_BARRIER_COMPUTE_TO_DRAW);
        cmd_begin_render(&cb, id_c, HGFX_TEX_ID_NONE, id_d,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                         clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
        cmd_set_viewport_scissor(&cb, W, H);
        cmd_bind_graphics(&cb, 2u);
        OracleVoxelPush vpush = { id_vis, id_quad, id_cam, 0u, { sun_dir[0], sun_dir[1], sun_dir[2] }, ambient,
                                  hgfx_buffer_bindless_id(ctx, buf_pal), 1.0f };
        cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
        cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
        cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
        cmd_end_render(&cb);
        cmd_copy_tex_to_buf(&cb, id_c, id_rb, 0u, W, H);

        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp, 16u) == HGFX_OK);
        assert(hgfx_wait_idle(ctx) == HGFX_OK);

        uint8_t *gpu_px = (uint8_t *)malloc(W * H * 4u);
        uint8_t *cpu_px = (uint8_t *)malloc(W * H * 4u);
        assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);
        int32_t zero_origin[3] = { 0, 0, 0 };
        oracle_rasterize_quads(quads, 3u, zero_origin, vp, sun_dir, ambient, oracle_palette, 1.0f, clear_col, W, H, cpu_px);

        uint32_t mismatches = 0u;
        for (uint32_t i = 0; i < W * H * 4u; ++i) {
            if (abs((int)gpu_px[i] - (int)cpu_px[i]) > 2) mismatches++;
        }
        printf("[darwin] Metal offscreen Quad8 vs CPU oracle mismatches=%u\n", mismatches);
        assert(mismatches == 0u);

        free(gpu_px); free(cpu_px); cmd_free(&cb);
        test_pipeline_cull_flags(ctx);
        test_generated_compute(ctx);
        hgfx_destroy_texture(tex_c); hgfx_destroy_texture(tex_d);
        hgfx_destroy_buffer(buf_idx); hgfx_destroy_buffer(buf_quad); hgfx_destroy_buffer(buf_blk);
        hgfx_destroy_buffer(buf_cull); hgfx_destroy_buffer(buf_vis); hgfx_destroy_buffer(buf_ind);
        hgfx_destroy_buffer(buf_cam); hgfx_destroy_buffer(buf_rb); hgfx_destroy_buffer(buf_pal);
        hgfx_destroy_pipeline(pso_cull); hgfx_destroy_pipeline(pso_vox); hgfx_destroy_pipeline(pso_mesh);
        hgfx_destroy(ctx);
        printf("ALL DARWIN METAL SMOKE TESTS PASSED.\n");
    }
    return 0;
}
