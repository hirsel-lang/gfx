#import <Foundation/Foundation.h>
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

/*
 * macOS Metal 3 smoke test:
 *   1. Verifies compile & link against libhgfx.a + Apple frameworks.
 *   2. Verifies 17-opcode command-stream round-trip.
 *   3. If a Metal device exists on the runner (MTLCreateSystemDefaultDevice != nil),
 *      runs headless Metal offscreen Quad8 vs CPU rasterizer + A6 late-latch proof.
 *      If the CI runner has no Metal GPU, reports that explicitly and exits 0.
 */

static int g_cmd_count = 0;
static uint16_t g_seen_opcodes[32];

static int32_t record_opcode_visitor(void *user, const HgfxCmdDecoded *cmd) {
    (void)user;
    if (g_cmd_count < 32) g_seen_opcodes[g_cmd_count] = cmd->opcode;
    g_cmd_count++;
    return HGFX_OK;
}

static void test_cmd_decoder(void) {
    OracleCmdBuf cb;
    cmd_init(&cb, 4096);
    cmd_barrier(&cb, HGFX_BARRIER_COMPUTE_TO_DRAW);
    cmd_u16(&cb, HGFX_OP_COPY_BUFFER); cmd_u16(&cb, 40u);
    cmd_u32(&cb, 1u); cmd_u32(&cb, 2u); cmd_u64(&cb, 0u); cmd_u64(&cb, 0u); cmd_u64(&cb, 64u); cmd_u32(&cb, 0u);
    cmd_fill_zero(&cb, 3u, 0u, 64u);
    cmd_bind_compute(&cb, 1u);
    uint32_t pc[4] = {1, 2, 3, 4};
    cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0u, pc, 16u);
    cmd_dispatch(&cb, 1u, 1u, 1u);
    cmd_u16(&cb, HGFX_OP_DISPATCH_INDIRECT); cmd_u16(&cb, 16u); cmd_u32(&cb, 4u); cmd_u64(&cb, 0u);
    float clr[4] = {0.1f, 0.2f, 0.3f, 1.0f};
    cmd_begin_render(&cb, 1u, HGFX_TEX_ID_NONE, 2u,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                     clr, 1.0f, 64u, 64u);
    cmd_set_viewport_scissor(&cb, 64u, 64u);
    cmd_bind_graphics(&cb, 2u);
    cmd_bind_index(&cb, 5u, 0u, HGFX_INDEX_U16);
    cmd_u16(&cb, HGFX_OP_DRAW_INDEXED); cmd_u16(&cb, 24u);
    cmd_u32(&cb, 6u); cmd_u32(&cb, 1u); cmd_u32(&cb, 0u); cmd_u32(&cb, 0u); cmd_u32(&cb, 0u);
    cmd_draw_indexed_indirect(&cb, 6u, 0u, 1u, 20u);
    cmd_draw_indexed_indirect_count(&cb, 6u, 0u, 7u, 16u, 0u, 20u);
    cmd_end_render(&cb);
    cmd_u16(&cb, HGFX_OP_TIMESTAMP); cmd_u16(&cb, 8u); cmd_u32(&cb, 0u);
    cmd_copy_tex_to_buf(&cb, 1u, 8u, 0u, 64u, 64u);
    cmd_draw_sdf_decals(&cb, 4u, 9u, 10u, 11u, 0u, 5u, 0u, 8u, -2.0f, -1.5f, 0u);

    g_cmd_count = 0;
    assert(hgfx_cmd_decode(cb.buf, cb.len, record_opcode_visitor, NULL) == HGFX_OK);
    assert(g_cmd_count == 18);
    for (uint16_t i = 0; i < 18u; ++i) assert(g_seen_opcodes[i] == (uint16_t)(i + 1u));
    cmd_free(&cb);
    printf("[darwin] Command-stream decoder round-trip: PASS (18 opcodes)\n");
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *metallib_path = (argc > 1) ? argv[1] : "shaders/out/hgfx_shaders.metallib";
        printf("=== hirsel.ai/gfx Darwin Metal 3 Smoke Suite ===\n");
        test_cmd_decoder();

        id<MTLDevice> probe = MTLCreateSystemDefaultDevice();
        if (!probe) {
            printf("[darwin] No Metal GPU device available on this runner (virtualized CI); "
                   "compile/link + FFI-3 + command-stream checks PASSED.\n");
            return 0;
        }
        printf("[darwin] Metal device found: %s (unified=%d)\n",
               [[probe name] UTF8String], (int)[probe hasUnifiedMemory]);
        [probe release];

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
            HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 32u,
            (uint32_t)strlen(vs_name), (uint32_t)strlen(fs_name)
        };
        HgfxPipeline *pso_vox = hgfx_create_graphics_pipeline(
            ctx, (const uint8_t *)vs_name, strlen(vs_name),
            (const uint8_t *)fs_name, strlen(fs_name), g1x_desc, 8u);
        assert(pso_vox != NULL);

        const uint32_t W = 64u, H = 64u;
        HgfxBuffer *buf_idx  = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_quad = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_blk  = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_cull = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_vis  = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_ind  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_INDIRECT | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_cam  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_UNIFORM | HGFX_USAGE_HOST_RING);
        HgfxBuffer *buf_rb   = hgfx_create_buffer(ctx, W * H * 4u, HGFX_USAGE_READBACK);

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
        OracleVoxelPush vpush = { id_vis, id_quad, id_cam, 0u, { sun_dir[0], sun_dir[1], sun_dir[2] }, ambient };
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
        oracle_rasterize_quads(quads, 3u, zero_origin, vp, sun_dir, ambient, clear_col, W, H, cpu_px);

        uint32_t mismatches = 0u;
        for (uint32_t i = 0; i < W * H * 4u; ++i) {
            if (abs((int)gpu_px[i] - (int)cpu_px[i]) > 2) mismatches++;
        }
        printf("[darwin] Metal offscreen Quad8 vs CPU oracle mismatches=%u\n", mismatches);
        assert(mismatches == 0u);

        free(gpu_px); free(cpu_px); cmd_free(&cb);
        hgfx_destroy_texture(tex_c); hgfx_destroy_texture(tex_d);
        hgfx_destroy_buffer(buf_idx); hgfx_destroy_buffer(buf_quad); hgfx_destroy_buffer(buf_blk);
        hgfx_destroy_buffer(buf_cull); hgfx_destroy_buffer(buf_vis); hgfx_destroy_buffer(buf_ind);
        hgfx_destroy_buffer(buf_cam); hgfx_destroy_buffer(buf_rb);
        hgfx_destroy_pipeline(pso_cull); hgfx_destroy_pipeline(pso_vox);
        hgfx_destroy(ctx);
        printf("ALL DARWIN METAL SMOKE TESTS PASSED.\n");
    }
    return 0;
}
