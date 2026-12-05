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
 * Linux Vulkan 1.3 headless smoke tests (Mesa lavapipe + VK_LAYER_KHRONOS_validation + SyncVal):
 *   1. Lifecycle + surface info + zero validation/SyncVal errors.
 *   2. P4 compute cull + Quad8 forward rasterization vs independent C99 CPU rasterizer oracle.
 *   3. 4x MSAA forward render + resolve + alpha-to-coverage cutout pass with zero validation errors.
 *   4. A6 late-latch proof: view_proj overwritten at latch time shifts the rendered quad.
 *   5. Command-stream decoder round-trip (all 17 opcodes + malformed rejection + optional Hirsel binary check).
 */

static int g_cmd_count = 0;
static uint16_t g_seen_opcodes[32];

static int32_t record_opcode_visitor(void *user, const HgfxCmdDecoded *cmd) {
    (void)user;
    if (g_cmd_count < 32) {
        g_seen_opcodes[g_cmd_count] = cmd->opcode;
    }
    g_cmd_count++;
    return HGFX_OK;
}

static void test_cmd_decoder_round_trip(void) {
    printf("[test 5] Command-stream decoder round-trip (all 18 opcodes)...\n");
    OracleCmdBuf cb;
    cmd_init(&cb, 4096);

    /* 1. BARRIER */
    cmd_barrier(&cb, HGFX_BARRIER_COMPUTE_TO_DRAW);
    /* 2. COPY_BUFFER */
    cmd_u16(&cb, HGFX_OP_COPY_BUFFER); cmd_u16(&cb, 40u);
    cmd_u32(&cb, 1u); cmd_u32(&cb, 2u); cmd_u64(&cb, 64u); cmd_u64(&cb, 128u); cmd_u64(&cb, 256u); cmd_u32(&cb, 0u);
    /* 3. FILL_ZERO */
    cmd_fill_zero(&cb, 3u, 0u, 64u);
    /* 4. BIND_COMPUTE */
    cmd_bind_compute(&cb, 1u);
    /* 5. PUSH_CONST */
    uint32_t pc[4] = { 10u, 20u, 30u, 40u };
    cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0u, pc, 16u);
    /* 6. DISPATCH */
    cmd_dispatch(&cb, 4u, 2u, 1u);
    /* 7. DISPATCH_INDIRECT */
    cmd_u16(&cb, HGFX_OP_DISPATCH_INDIRECT); cmd_u16(&cb, 16u); cmd_u32(&cb, 4u); cmd_u64(&cb, 32u);
    /* 8. BEGIN_RENDER */
    float clr[4] = { 0.1f, 0.2f, 0.3f, 1.0f };
    cmd_begin_render(&cb, 1u, HGFX_TEX_ID_NONE, 2u,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                     clr, 1.0f, 64u, 64u);
    /* 9. SET_DYNAMIC_STATE */
    cmd_set_viewport_scissor(&cb, 64u, 64u);
    /* 10. BIND_GRAPHICS */
    cmd_bind_graphics(&cb, 2u);
    /* 11. BIND_INDEX */
    cmd_bind_index(&cb, 5u, 0u, HGFX_INDEX_U16);
    /* 12. DRAW_INDEXED */
    cmd_u16(&cb, HGFX_OP_DRAW_INDEXED); cmd_u16(&cb, 24u);
    cmd_u32(&cb, 6u); cmd_u32(&cb, 1u); cmd_u32(&cb, 0u); cmd_u32(&cb, 0u); cmd_u32(&cb, 0u);
    /* 13. DRAW_INDEXED_INDIRECT */
    cmd_draw_indexed_indirect(&cb, 6u, 0u, 1u, 20u);
    /* 14. DRAW_INDEXED_INDIRECT_COUNT */
    cmd_draw_indexed_indirect_count(&cb, 6u, 0u, 7u, 16u, 0u, 20u);
    /* 15. END_RENDER */
    cmd_end_render(&cb);
    /* 16. TIMESTAMP */
    cmd_u16(&cb, HGFX_OP_TIMESTAMP); cmd_u16(&cb, 8u); cmd_u32(&cb, 3u);
    /* 17. COPY_TEXTURE_TO_BUFFER */
    cmd_copy_tex_to_buf(&cb, 1u, 8u, 0u, 64u, 64u);
    /* 18. DRAW_SDF_DECALS */
    cmd_draw_sdf_decals(&cb, 4u, 9u, 10u, 11u, 0u, 5u, 0u, 8u, -2.0f, -1.5f, 0u);

    g_cmd_count = 0;
    int32_t rc = hgfx_cmd_decode(cb.buf, cb.len, record_opcode_visitor, NULL);
    assert(rc == HGFX_OK);
    assert(g_cmd_count == 18);
    for (uint16_t i = 0; i < 18u; ++i) {
        assert(g_seen_opcodes[i] == (uint16_t)(i + 1u));
    }

    /* Truncated stream must be rejected */
    assert(hgfx_cmd_decode(cb.buf, cb.len - 4u, record_opcode_visitor, NULL) == HGFX_ERR_INVALID_CMD);

    /* Unknown opcode must be rejected */
    uint8_t bad[8] = { 99, 0, 8, 0, 0, 0, 0, 0 };
    assert(hgfx_cmd_decode(bad, sizeof(bad), record_opcode_visitor, NULL) == HGFX_ERR_INVALID_CMD);

    cmd_free(&cb);
    printf("  PASS\n");
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: %s SHADER_DIR UI_FRAME_DIR\n", argv[0]);
        return 2;
    }
    const char *shader_dir = argv[1];
    const char *ui_dir = argv[2];
    char path[512];

    printf("=== hirsel.ai/gfx Linux Vulkan 1.3 Headless Smoke Suite ===\n");

    /* 1. Context creation with validation + SyncVal */
    printf("[test 1] Headless Vulkan 1.3 create + validation + surface info...\n");
    HgfxContext *ctx = hgfx_create(64u, 64u, HGFX_FLAG_HEADLESS | HGFX_FLAG_VALIDATION,
                                   (const uint8_t *)"hgfx_smoke", 10u, NULL, 0u);
    assert(ctx != NULL);

    uint32_t sinfo[6] = {0};
    assert(hgfx_get_surface_info(ctx, sinfo, 6u) == HGFX_OK);
    assert(sinfo[0] == 64u && sinfo[1] == 64u);
    assert(sinfo[4] == HGFX_BACKEND_VULKAN);
    assert((sinfo[5] & HGFX_CAP_HEADLESS) != 0u);
    printf("  surface: %ux%u backend=%u caps=0x%x\n", sinfo[0], sinfo[1], sinfo[4], sinfo[5]);

    /* Load SPIR-V shaders compiled by pinned slangc */
    size_t cull_len = 0, vs_len = 0, fs_len = 0, fs_cut_len = 0, dvs_len = 0, dfs_len = 0;
    snprintf(path, sizeof(path), "%s/voxel_cull.spv", shader_dir);
    uint8_t *cull_spv = oracle_read_file(path, &cull_len);
    snprintf(path, sizeof(path), "%s/voxel_vs.spv", shader_dir);
    uint8_t *vs_spv = oracle_read_file(path, &vs_len);
    snprintf(path, sizeof(path), "%s/voxel_fs_opaque.spv", shader_dir);
    uint8_t *fs_spv = oracle_read_file(path, &fs_len);
    snprintf(path, sizeof(path), "%s/voxel_fs_cutout.spv", shader_dir);
    uint8_t *fs_cut_spv = oracle_read_file(path, &fs_cut_len);
    snprintf(path, sizeof(path), "%s/sdf_decal_vs.spv", shader_dir);
    uint8_t *dvs_spv = oracle_read_file(path, &dvs_len);
    snprintf(path, sizeof(path), "%s/sdf_decal_fs.spv", shader_dir);
    uint8_t *dfs_spv = oracle_read_file(path, &dfs_len);
    assert(cull_spv && vs_spv && fs_spv && fs_cut_spv && dvs_spv && dfs_spv);

    /* Create pipelines */
    uint32_t c_spec[1] = { 1u };
    HgfxPipeline *pso_cull = hgfx_create_compute_pipeline(ctx, cull_spv, cull_len, c_spec, 1u, 32u);
    assert(pso_cull != NULL);

    uint32_t g1x_desc[8] = {
        2u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 1u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 40u, 0u, 0u
    };
    HgfxPipeline *pso_vox_1x = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_spv, fs_len, g1x_desc, 8u);
    assert(pso_vox_1x != NULL);

    uint32_t g4x_desc[8] = {
        3u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 4u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE | HGFX_PSO_ALPHA_TO_COVERAGE, 40u, 0u, 0u
    };
    HgfxPipeline *pso_vox_4x = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_cut_spv, fs_cut_len, g4x_desc, 8u);
    assert(pso_vox_4x != NULL);

    uint32_t g4x_op_desc[8] = {
        4u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 4u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 40u, 0u, 0u
    };
    HgfxPipeline *pso_vox_4x_op = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_spv, fs_len, g4x_op_desc, 8u);
    assert(pso_vox_4x_op != NULL);

    /* SDF decal PSO: 4x MSAA, depth test ON, depth write OFF, alpha-to-coverage ON, slope-scaled depth bias ON */
    uint32_t decal_desc[8] = {
        5u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 4u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_ALPHA_TO_COVERAGE | HGFX_PSO_DEPTH_BIAS, 32u, 0u, 0u
    };
    HgfxPipeline *pso_decal = hgfx_create_graphics_pipeline(ctx, dvs_spv, dvs_len, dfs_spv, dfs_len, decal_desc, 8u);
    assert(pso_decal != NULL);

    free(cull_spv); free(vs_spv); free(fs_spv); free(fs_cut_spv); free(dvs_spv); free(dfs_spv);

    /* Create GPU buffers */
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
    assert(buf_idx && buf_quad && buf_blk && buf_cull && buf_vis && buf_ind && buf_cam && buf_rb && buf_pal);
    assert(hgfx_upload_u32(ctx, buf_pal, 0u, oracle_palette, ORACLE_PALETTE_LEN) == HGFX_OK);

    uint16_t quad_indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    assert(hgfx_upload_u8(ctx, buf_idx, 0u, (const uint8_t *)quad_indices, sizeof(quad_indices)) == HGFX_OK);

    /* Scene: 3 distinct Quad8 quads (mat 1 crimson, mat 2 green, mat 3 cobalt) at different depths */
    OracleQuad8 quads[3];
    quads[0] = oracle_pack_quad8(1u, 1u, 3u, 4u, 4u, 4u, 3u, 3u, 3u, 3u, 1u, 15u); /* +Z at z=4 (closer) */
    quads[1] = oracle_pack_quad8(3u, 3u, 5u, 4u, 4u, 4u, 3u, 2u, 1u, 3u, 2u, 12u); /* +Z at z=6 (farther, overlapping + AO gradient) */
    quads[2] = oracle_pack_quad8(0u, 0u, 1u, 2u, 2u, 4u, 2u, 2u, 2u, 2u, 3u, 10u); /* +Z at z=2 (closest, bottom-left) */
    assert(hgfx_upload_u32(ctx, buf_quad, 0u, (const uint32_t *)quads, 6u) == HGFX_OK);

    OracleBlockDesc blk;
    memset(&blk, 0, sizeof(blk));
    blk.aabb_min[0] = 0.0f; blk.aabb_min[1] = 0.0f; blk.aabb_min[2] = 0.0f;
    blk.quad_offset = 0u;
    blk.aabb_max[0] = 8.0f; blk.aabb_max[1] = 8.0f; blk.aabb_max[2] = 8.0f;
    blk.quad_count_and_dir = 3u | (6u << 8); /* 3 quads, mixed dir */
    blk.chunk_origin[0] = 0; blk.chunk_origin[1] = 0; blk.chunk_origin[2] = 0;
    assert(hgfx_upload_u8(ctx, buf_blk, 0u, (const uint8_t *)&blk, sizeof(blk)) == HGFX_OK);

    /* Wide frustum containing [0,8]^3 */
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
    assert(hgfx_upload_u8(ctx, buf_cull, 0u, (const uint8_t *)&cu, sizeof(cu)) == HGFX_OK);

    /* Create offscreen textures (1x color+depth and 4x MSAA color+depth + resolve target) */
    uint32_t td_color1x[7] = { W, H, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT | HGFX_TEX_TRANSFER_SRC, 1u };
    uint32_t td_depth1x[7] = { W, H, 1u, 1u, HGFX_FORMAT_D32_FLOAT,   HGFX_TEX_DEPTH, 1u };
    uint32_t td_color4x[7] = { W, H, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT | HGFX_TEX_MSAA_4X, 4u };
    uint32_t td_depth4x[7] = { W, H, 1u, 1u, HGFX_FORMAT_D32_FLOAT,   HGFX_TEX_DEPTH | HGFX_TEX_MSAA_4X, 4u };
    HgfxTexture *tex_c1x = hgfx_create_texture(ctx, td_color1x, 7u);
    HgfxTexture *tex_d1x = hgfx_create_texture(ctx, td_depth1x, 7u);
    HgfxTexture *tex_c4x = hgfx_create_texture(ctx, td_color4x, 7u);
    HgfxTexture *tex_d4x = hgfx_create_texture(ctx, td_depth4x, 7u);
    assert(tex_c1x && tex_d1x && tex_c4x && tex_d4x);

    uint32_t id_idx  = hgfx_buffer_bindless_id(ctx, buf_idx);
    uint32_t id_quad = hgfx_buffer_bindless_id(ctx, buf_quad);
    uint32_t id_blk  = hgfx_buffer_bindless_id(ctx, buf_blk);
    uint32_t id_cull = hgfx_buffer_bindless_id(ctx, buf_cull);
    uint32_t id_vis  = hgfx_buffer_bindless_id(ctx, buf_vis);
    uint32_t id_ind  = hgfx_buffer_bindless_id(ctx, buf_ind);
    uint32_t id_cam  = hgfx_buffer_bindless_id(ctx, buf_cam);
    uint32_t id_rb   = hgfx_buffer_bindless_id(ctx, buf_rb);
    uint32_t id_pal  = hgfx_buffer_bindless_id(ctx, buf_pal);
    uint32_t id_c1x  = hgfx_texture_bindless_id(ctx, tex_c1x, 0u);
    uint32_t id_d1x  = hgfx_texture_bindless_id(ctx, tex_d1x, 0u);
    uint32_t id_c4x  = hgfx_texture_bindless_id(ctx, tex_c4x, 0u);
    uint32_t id_d4x  = hgfx_texture_bindless_id(ctx, tex_d4x, 0u);

    /* Test 2: P4 compute cull + Quad8 render vs CPU software rasterizer oracle */
    printf("[test 2] P4 Quad8 scene vs independent C99 CPU rasterizer oracle...\n");
    float vp_a[16];
    oracle_mat4_ortho(0.0f, 8.0f, 0.0f, 8.0f, 0.0f, 10.0f, vp_a);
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

    cmd_begin_render(&cb, id_c1x, HGFX_TEX_ID_NONE, id_d1x,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                     clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
    cmd_set_viewport_scissor(&cb, W, H);
    cmd_bind_graphics(&cb, 2u);
    OracleVoxelPush vpush = { id_vis, id_quad, id_cam, 0u, { sun_dir[0], sun_dir[1], sun_dir[2] }, ambient, id_pal, 1.0f };
    cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
    cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
    cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
    cmd_end_render(&cb);
    cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
    cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);

    assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_a, 16u) == HGFX_OK);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);

    uint8_t *gpu_px = (uint8_t *)malloc(W * H * 4u);
    uint8_t *cpu_px = (uint8_t *)malloc(W * H * 4u);
    assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);

    int32_t zero_origin[3] = { 0, 0, 0 };
    oracle_rasterize_quads(quads, 3u, zero_origin, vp_a, sun_dir, ambient, oracle_palette, 1.0f, clear_col, W, H, cpu_px);

    uint32_t max_diff = 0u;
    uint32_t mismatched = 0u;
    uint32_t lit_pixels = 0u;
    for (uint32_t i = 0; i < W * H; ++i) {
        if (cpu_px[i * 4 + 0] != cpu_px[0] || cpu_px[i * 4 + 1] != cpu_px[1] || cpu_px[i * 4 + 2] != cpu_px[2]) {
            lit_pixels++;
        }
        for (uint32_t c = 0; c < 4u; ++c) {
            int d = abs((int)gpu_px[i * 4 + c] - (int)cpu_px[i * 4 + c]);
            if ((uint32_t)d > max_diff) max_diff = (uint32_t)d;
            if (d > 2) mismatched++;
        }
    }
    printf("  lit_pixels=%u/%u max_channel_diff=%u mismatched_channels=%u\n",
           lit_pixels, W * H, max_diff, mismatched);
    assert(lit_pixels > 500u);
    assert(mismatched == 0u);
    printf("  PASS\n");

    /* Test 3: 4x MSAA forward render + resolve + alpha-to-coverage cutout */
    printf("[test 3] A5 4x MSAA forward resolve + alpha-to-coverage cutout...\n");
    assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
    cmd_reset(&cb);
    cmd_begin_render(&cb, id_c4x, id_c1x, id_d4x,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_RESOLVE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 4u),
                     clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
    cmd_set_viewport_scissor(&cb, W, H);
    cmd_bind_graphics(&cb, 3u);
    cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
    cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
    cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
    cmd_end_render(&cb);
    cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
    cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);

    assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_a, 16u) == HGFX_OK);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);

    assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);
    uint32_t msaa_lit = 0u;
    for (uint32_t i = 0; i < W * H; ++i) {
        if (abs((int)gpu_px[i * 4 + 0] - (int)gpu_px[0]) > 4) msaa_lit++;
    }
    printf("  4x MSAA resolved lit_pixels=%u\n", msaa_lit);
    assert(msaa_lit > 500u);
    printf("  PASS\n");

    /* Test 4: A6 Late-Latch Proof (write Matrix A before encode, Matrix B at latch) */
    printf("[test 4] A6 late-latch view_proj proof...\n");
    float vp_left[16], vp_right[16];
    /* Left-shifted camera places [1..5] on right; Right-shifted camera places [1..5] on left */
    oracle_mat4_ortho(0.0f, 16.0f, 0.0f, 8.0f, 0.0f, 10.0f, vp_left);   /* quad lands in x in [0..32) */
    oracle_mat4_ortho(-8.0f, 8.0f, 0.0f, 8.0f, 0.0f, 10.0f, vp_right);  /* quad lands in x in [32..64) */

    /* Write Matrix A (vp_left) BEFORE encode */
    assert(hgfx_upload_f32(ctx, buf_cam, 0u, vp_left, 16u) == HGFX_OK);
    assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
    cmd_reset(&cb);
    cmd_begin_render(&cb, id_c1x, HGFX_TEX_ID_NONE, id_d1x,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                     clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
    cmd_set_viewport_scissor(&cb, W, H);
    cmd_bind_graphics(&cb, 2u);
    cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
    cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
    cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
    cmd_end_render(&cb);
    cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
    cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);

    assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
    /* Overwrite with Matrix B (vp_right) at latch time AFTER encode */
    assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_right, 16u) == HGFX_OK);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);

    assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);
    oracle_rasterize_quads(quads, 3u, zero_origin, vp_right, sun_dir, ambient, oracle_palette, 1.0f, clear_col, W, H, cpu_px);

    uint32_t latch_mismatches = 0u;
    uint32_t left_lit = 0u, right_lit = 0u;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint32_t i = y * W + x;
            for (uint32_t c = 0; c < 4u; ++c) {
                if (abs((int)gpu_px[i * 4 + c] - (int)cpu_px[i * 4 + c]) > 2) latch_mismatches++;
            }
            if (abs((int)gpu_px[i * 4 + 0] - (int)gpu_px[0]) > 4) {
                if (x < W / 2u) left_lit++; else right_lit++;
            }
        }
    }
    printf("  left_lit=%u right_lit=%u latch_mismatches=%u\n", left_lit, right_lit, latch_mismatches);
    assert(left_lit == 0u && right_lit > 200u);
    assert(latch_mismatches == 0u);
    printf("  PASS\n");

    /* Test 5: Command-stream decoder round-trip (all 18 opcodes) */
    test_cmd_decoder_round_trip();

    /* Test 6: SDF decal law (4x MSAA alpha-to-coverage, slope-scaled depth bias, no discard,
     * drawn after opaque Quad8 in the same render pass so depth stays memoryless).
     * Catches wrong atlas UV, wrong depth-bias sign, and missing decal-over-surface ordering. */
    printf("[test 6] SDF decal pass on Quad8 scene vs CPU rasterizer oracle...\n");
    const uint32_t ATLAS_SZ = 64u;
    uint8_t *sdf_atlas = (uint8_t *)malloc(ATLAS_SZ * ATLAS_SZ);
    oracle_generate_sdf_atlas(sdf_atlas, ATLAS_SZ);

    uint32_t td_atlas[7] = { ATLAS_SZ, ATLAS_SZ, 1u, 1u, HGFX_FORMAT_R8_UNORM, HGFX_TEX_SAMPLED, 1u };
    HgfxTexture *tex_atlas = hgfx_create_texture(ctx, td_atlas, 7u);
    assert(tex_atlas != NULL);
    assert(hgfx_upload_texture_u8(ctx, tex_atlas, 0u, 0u, sdf_atlas, ATLAS_SZ * ATLAS_SZ) == HGFX_OK);
    uint32_t id_atlas = hgfx_texture_bindless_id(ctx, tex_atlas, 0u);

    HgfxBuffer *buf_decals = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    assert(buf_decals != NULL);
    uint32_t id_decals = hgfx_buffer_bindless_id(ctx, buf_decals);

    /* Three face-aligned decals (normal_offset = 0.0f so depth bias sign is directly exercised):
     *   0: Disk SDF (quadrant [0..0.5, 0..0.5]) coplanar on Quad 0 (+Z at z=4.0), bright yellow
     *   1: Box SDF  (quadrant [0.5..1, 0.5..1]) coplanar on Quad 1 (+Z at z=6.0), bright cyan
     *   2: Occluded disk SDF behind Quad 0 (z=5.0), magenta — must NOT bleed over Quad 0 */
    OracleSdfDecal decals[3];
    memset(decals, 0, sizeof(decals));
    /* Decal 0 on Quad 0 [1..5]x[1..5] at z=4 */
    decals[0].origin[0] = 1.0f; decals[0].origin[1] = 1.0f; decals[0].origin[2] = 4.0f;
    decals[0].normal_offset = 0.0f;
    decals[0].edge_u[0] = 4.0f; decals[0].edge_v[1] = 4.0f;
    decals[0].color_rgba = 0xFF20F0F8u; /* R=248, G=240, B=32, A=255 */
    decals[0].edge_threshold = 0.5f;
    decals[0].uv_rect[0] = 0.0f; decals[0].uv_rect[1] = 0.0f; decals[0].uv_rect[2] = 0.5f; decals[0].uv_rect[3] = 0.5f;
    decals[0].edge_softness = 0.02f;

    /* Decal 1 on Quad 1 [3..7]x[3..7] at z=6 (visible region x in [5..7] or y in [5..7]) */
    decals[1].origin[0] = 3.0f; decals[1].origin[1] = 3.0f; decals[1].origin[2] = 6.0f;
    decals[1].normal_offset = 0.0f;
    decals[1].edge_u[0] = 4.0f; decals[1].edge_v[1] = 4.0f;
    decals[1].color_rgba = 0xFFF8E820u; /* R=32, G=232, B=248, A=255 */
    decals[1].edge_threshold = 0.5f;
    decals[1].uv_rect[0] = 0.5f; decals[1].uv_rect[1] = 0.5f; decals[1].uv_rect[2] = 1.0f; decals[1].uv_rect[3] = 1.0f;
    decals[1].edge_softness = 0.02f;

    /* Decal 2 occluded behind Quad 0 (z=5.0 > z=4.0) */
    decals[2].origin[0] = 1.5f; decals[2].origin[1] = 1.5f; decals[2].origin[2] = 5.0f;
    decals[2].normal_offset = 0.0f;
    decals[2].edge_u[0] = 3.0f; decals[2].edge_v[1] = 3.0f;
    decals[2].color_rgba = 0xFFF020F0u; /* magenta */
    decals[2].edge_threshold = 0.5f;
    decals[2].uv_rect[0] = 0.0f; decals[2].uv_rect[1] = 0.0f; decals[2].uv_rect[2] = 0.5f; decals[2].uv_rect[3] = 0.5f;
    decals[2].edge_softness = 0.02f;

    assert(hgfx_upload_u8(ctx, buf_decals, 0u, (const uint8_t *)decals, sizeof(decals)) == HGFX_OK);

    /* Render pass: opaque Quad8 first, then HGFX_OP_DRAW_SDF_DECALS in the SAME 4x MSAA pass */
    assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
    cmd_reset(&cb);
    cmd_begin_render(&cb, id_c4x, id_c1x, id_d4x,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_RESOLVE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 4u),
                     clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
    cmd_set_viewport_scissor(&cb, W, H);
    cmd_bind_graphics(&cb, 4u); /* opaque 4x MSAA voxel PSO */
    cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
    cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
    cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
    /* SDF decal pass drawn after opaque pass, depth stays memoryless, negative bias for LEQ depth */
    cmd_draw_sdf_decals(&cb, 5u, id_decals, id_atlas, id_cam, 0u, id_idx, 0u, 3u, -4.0f, -1.5f, 0u);
    cmd_end_render(&cb);
    cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
    cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);

    assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_a, 16u) == HGFX_OK);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);

    uint8_t *cls_mask = (uint8_t *)malloc(W * H);
    oracle_rasterize_quads_and_sdf_decals(
        quads, 3u, zero_origin, decals, 3u, sdf_atlas, ATLAS_SZ, -4.0f,
        vp_a, sun_dir, ambient, oracle_palette, 1.0f, clear_col, W, H, cpu_px, cls_mask);

    uint32_t decal_interior_ok = 0u, surface_exterior_ok = 0u, interior_mismatches = 0u, edge_pixels = 0u;
    for (uint32_t i = 0; i < W * H; ++i) {
        if (cls_mask[i] == 2u) {
            edge_pixels++;
            continue; /* 4x MSAA subpixel dithering transition boundary */
        }
        int bad = 0;
        for (uint32_t c = 0; c < 3u; ++c) {
            if (abs((int)gpu_px[i * 4 + c] - (int)cpu_px[i * 4 + c]) > 3) bad = 1;
        }
        if (bad) {
            interior_mismatches++;
        } else if (cls_mask[i] == 1u) {
            decal_interior_ok++;
        } else {
            surface_exterior_ok++;
        }
    }
    printf("  decal_interior_ok=%u surface_exterior_ok=%u edge_pixels=%u mismatches=%u\n",
           decal_interior_ok, surface_exterior_ok, edge_pixels, interior_mismatches);
    assert(decal_interior_ok > 350u);   /* both yellow disk + cyan box decals rendered */
    assert(surface_exterior_ok > 3000u); /* underlying Quad8 surface & background intact */
    assert(interior_mismatches == 0u);   /* exact match to CPU SDF + depth-bias oracle */

    /* Negative control: flip depth-bias sign (+4.0f pushes coplanar decals behind LEQ surface) */
    assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
    cmd_reset(&cb);
    cmd_begin_render(&cb, id_c4x, id_c1x, id_d4x,
                     hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_RESOLVE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 4u),
                     clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
    cmd_set_viewport_scissor(&cb, W, H);
    cmd_bind_graphics(&cb, 4u);
    cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
    cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
    cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
    cmd_draw_sdf_decals(&cb, 5u, id_decals, id_atlas, id_cam, 0u, id_idx, 0u, 3u, +4.0f, +1.5f, 0u);
    cmd_end_render(&cb);
    cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
    cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);
    assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_a, 16u) == HGFX_OK);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);

    /* With wrong (+4.0) depth bias sign, coplanar decals must fail depth test and match plain Quad8 */
    oracle_rasterize_quads(quads, 3u, zero_origin, vp_a, sun_dir, ambient, oracle_palette, 1.0f, clear_col, W, H, cpu_px);
    uint32_t wrong_sign_leaks = 0u;
    for (uint32_t i = 0; i < W * H; ++i) {
        if (cls_mask[i] == 1u) {
            if (abs((int)gpu_px[i * 4 + 0] - (int)cpu_px[i * 4 + 0]) > 3 ||
                abs((int)gpu_px[i * 4 + 1] - (int)cpu_px[i * 4 + 1]) > 3 ||
                abs((int)gpu_px[i * 4 + 2] - (int)cpu_px[i * 4 + 2]) > 3) {
                wrong_sign_leaks++;
            }
        }
    }
    printf("  wrong_bias_sign_leaks=%u (expected 0)\n", wrong_sign_leaks);
    assert(wrong_sign_leaks == 0u);
    printf("  PASS\n");

    free(cls_mask);
    free(sdf_atlas);
    hgfx_destroy_texture(tex_atlas);
    hgfx_destroy_buffer(buf_decals);
    hgfx_destroy_pipeline(pso_vox_4x_op);
    hgfx_destroy_pipeline(pso_decal);

    /* Test 7: ui_im frame through shaders/ui_im.slang. tools/ui-frame.sh writes a real
     * hirsel.ai/ui_im frame (draw.pack_draw_list) and its bitmap atlas; the frame is drawn
     * command by command and every pixel is checked against the widget's hand-derived image
     * (tools/ui_frame/ui_frame.hirsel lists it). A wrong vertex stride moves or garbles the
     * quads; a wrong flags decode turns the SDF step at texel 8 into a ramp. */
    printf("[test 7] ui_im frame vertex layout through the UI shader...\n");
    {
        const uint32_t UW = 48u, UH = 16u;
        char ui_path[512];
        size_t frame_len = 0, atlas_len = 0;
        snprintf(ui_path, sizeof(ui_path), "%s/ui_frame.bin", ui_dir);
        uint8_t *frame = oracle_read_file(ui_path, &frame_len);
        snprintf(ui_path, sizeof(ui_path), "%s/bitmap_atlas.bin", ui_dir);
        uint8_t *atlas = oracle_read_file(ui_path, &atlas_len);
        assert(frame && atlas && atlas_len == 128u * 64u * 4u && frame_len >= 32u);
        uint32_t hdr[6];
        memcpy(hdr, frame, sizeof(hdr));
        const uint32_t nv = hdr[3], ni = hdr[4], nc = hdr[5];
        assert(frame_len == 32u + nv * 24u + ni * 4u + nc * 32u);
        const uint8_t *verts = frame + 32u;
        const uint8_t *idx = verts + nv * 24u;
        const uint8_t *cmds = idx + ni * 4u;

        size_t uvs_len = 0, ufs_len = 0;
        snprintf(path, sizeof(path), "%s/ui_vs.spv", shader_dir);
        uint8_t *uvs = oracle_read_file(path, &uvs_len);
        snprintf(path, sizeof(path), "%s/ui_fs.spv", shader_dir);
        uint8_t *ufs = oracle_read_file(path, &ufs_len);
        assert(uvs && ufs);
        uint32_t ui_desc[8] = { 6u, HGFX_FORMAT_RGBA8_UNORM, 0u, 1u, HGFX_PSO_BLEND_ENABLE, 20u, 0u, 0u };
        HgfxPipeline *pso_ui = hgfx_create_graphics_pipeline(ctx, uvs, uvs_len, ufs, ufs_len, ui_desc, 8u);
        assert(pso_ui != NULL);
        free(uvs); free(ufs);

        /* ui_im texture ids: 0 = white pixel, 1 = bitmap atlas, 2 = 16x1 distance ramp i*17 */
        uint8_t white[4] = { 255u, 255u, 255u, 255u };
        uint8_t ramp[16 * 4];
        for (uint32_t i = 0; i < 16u; ++i) {
            ramp[i * 4 + 0] = ramp[i * 4 + 1] = ramp[i * 4 + 2] = (uint8_t)(i * 17u);
            ramp[i * 4 + 3] = 255u;
        }
        uint32_t td_white[7] = { 1u, 1u, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_SAMPLED, 1u };
        uint32_t td_bitmap[7] = { 128u, 64u, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_SAMPLED, 1u };
        uint32_t td_ramp[7] = { 16u, 1u, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_SAMPLED, 1u };
        uint32_t td_ui_rt[7] = { UW, UH, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT | HGFX_TEX_TRANSFER_SRC, 1u };
        HgfxTexture *ui_tex[3] = {
            hgfx_create_texture(ctx, td_white, 7u),
            hgfx_create_texture(ctx, td_bitmap, 7u),
            hgfx_create_texture(ctx, td_ramp, 7u),
        };
        HgfxTexture *ui_rt = hgfx_create_texture(ctx, td_ui_rt, 7u);
        assert(ui_tex[0] && ui_tex[1] && ui_tex[2] && ui_rt);
        assert(hgfx_upload_texture_u8(ctx, ui_tex[0], 0u, 0u, white, sizeof(white)) == HGFX_OK);
        assert(hgfx_upload_texture_u8(ctx, ui_tex[1], 0u, 0u, atlas, atlas_len) == HGFX_OK);
        assert(hgfx_upload_texture_u8(ctx, ui_tex[2], 0u, 0u, ramp, sizeof(ramp)) == HGFX_OK);
        /* Nearest for the bitmap atlas, linear elsewhere (ramp texel centers land on pixel centers) */
        const uint32_t ui_sampler[3] = { 0u, 1u, 0u };

        HgfxBuffer *ui_vb = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *ui_ib = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
        HgfxBuffer *ui_rb = hgfx_create_buffer(ctx, UW * UH * 4u, HGFX_USAGE_READBACK);
        assert(ui_vb && ui_ib && ui_rb && nv * 24u <= 4096u && ni * 4u <= 4096u);
        assert(hgfx_upload_u8(ctx, ui_vb, 0u, verts, nv * 24u) == HGFX_OK);
        assert(hgfx_upload_u8(ctx, ui_ib, 0u, idx, ni * 4u) == HGFX_OK);

        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
        cmd_reset(&cb);
        cmd_begin_render(&cb, hgfx_texture_bindless_id(ctx, ui_rt, 0u), HGFX_TEX_ID_NONE, HGFX_TEX_ID_NONE,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_DONT_CARE, HGFX_STORE_DONT_CARE, 1u),
                         black, 1.0f, (uint16_t)UW, (uint16_t)UH);
        cmd_set_viewport_scissor(&cb, UW, UH);
        cmd_bind_graphics(&cb, 6u);
        cmd_bind_index(&cb, hgfx_buffer_bindless_id(ctx, ui_ib), 0u, HGFX_INDEX_U32);
        for (uint32_t c = 0; c < nc; ++c) {
            uint32_t rec[4];
            memcpy(rec, cmds + c * 32u, sizeof(rec));
            assert(rec[2] < 3u);
            struct { uint32_t vb, tex, sampler; float inv_w, inv_h; } upush = {
                hgfx_buffer_bindless_id(ctx, ui_vb), hgfx_texture_bindless_id(ctx, ui_tex[rec[2]], 0u),
                ui_sampler[rec[2]], 1.0f / (float)UW, 1.0f / (float)UH };
            cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &upush, sizeof(upush));
            cmd_draw_indexed(&cb, rec[1], 1u, rec[0], 0, 0u);
        }
        cmd_end_render(&cb);
        cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
        cmd_copy_tex_to_buf(&cb, hgfx_texture_bindless_id(ctx, ui_rt, 0u), hgfx_buffer_bindless_id(ctx, ui_rb), 0u, UW, UH);
        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_a, 16u) == HGFX_OK);
        assert(hgfx_wait_idle(ctx) == HGFX_OK);
        uint8_t ui_px[48 * 16 * 4];
        assert(hgfx_internal_readback_buffer(ctx, ui_rb, 0u, ui_px, sizeof(ui_px)) == HGFX_OK);

        /* Hand-derived image: red rect [1,7)x[1,7); '|' (font8x8 0x0018181800181818: columns
         * 3 and 4, rows 0-2 and 4-6) at (8, 4) in green; SDF quad [16,32)x[0,16) samples ramp
         * texel x-16 = (x-16)/15, px_range 64 gives w = 1/128, so texels 0-7 are clear and 8-15
         * are white. Everything else stays the black clear color. */
        uint32_t ui_bad = 0u;
        for (uint32_t y = 0; y < UH; ++y) {
            for (uint32_t x = 0; x < UW; ++x) {
                uint8_t want[3] = { 0u, 0u, 0u };
                if (x >= 1u && x < 7u && y >= 1u && y < 7u) {
                    want[0] = 200u; want[1] = 40u; want[2] = 20u;
                } else if (x >= 8u && x < 16u && y >= 4u && y < 12u) {
                    uint32_t gx = x - 8u, gy = y - 4u;
                    if ((gx == 3u || gx == 4u) && gy != 3u && gy != 7u) {
                        want[0] = 40u; want[1] = 220u; want[2] = 90u;
                    }
                } else if (x >= 24u && x < 32u) {
                    want[0] = want[1] = want[2] = 255u;
                }
                const uint8_t *got = ui_px + (y * UW + x) * 4u;
                for (uint32_t ch = 0; ch < 3u; ++ch) {
                    if (abs((int)got[ch] - (int)want[ch]) > 2) {
                        if (ui_bad < 8u) {
                            printf("  pixel (%u,%u) = (%u,%u,%u), want (%u,%u,%u)\n", x, y,
                                   got[0], got[1], got[2], want[0], want[1], want[2]);
                        }
                        ui_bad++;
                        break;
                    }
                }
            }
        }
        printf("  ui pixels off the hand-derived image: %u of %u\n", ui_bad, UW * UH);
        assert(ui_bad == 0u);
        printf("  PASS\n");

        /* Test 7b: ui_im rings (draw.ring, mode 3) on a transparent 192x48 target. tools/ui_frame
         * draws, one 42 px quad each, A: centre (24.5, 24.5), radii 10..20, white; B: centre
         * (72, 24.5), radii 10..20, white; C: centre (120.5, 24.5), radii 10..20, black to white;
         * D: circle_filled centre (168.5, 24.5), r 20, white. Pixel (x, y) has its centre at
         * (x + 0.5, y + 0.5), so the half-pixel centres put pixel centres exactly at the distances
         * below. Hand values from coverage = clamp(0.5 + 20 - d) * clamp(0.5 + d - 10), straight
         * alpha blending onto (0, 0, 0, 0) leaving rgb = alpha = 255 * coverage for white:
         *   A (39,24) d 15 -> 255; (44,24) d 20 -> 127.5; (34,24) d 10 -> 127.5;
         *     (24,4) d 20 straight up -> 127.5; (24,24) d 0 -> 0
         *   B (92,24) d 20.5 -> 0; (81,24) d 9.5 -> 0; (87,24) d 15.5 -> 255
         *   C (135,24) d 15 -> rgb 127.5 (midpoint of black and white), alpha 255
         *   D (168,24) d 0 -> 255 (inner factor 1 at inner radius 0) */
        printf("[test 7b] ui_im ring coverage and gradient through the UI shader...\n");
        {
            const uint32_t RW = 192u, RH = 48u;
            size_t ring_len = 0;
            snprintf(ui_path, sizeof(ui_path), "%s/ring_frame.bin", ui_dir);
            uint8_t *ring = oracle_read_file(ui_path, &ring_len);
            assert(ring && ring_len >= 32u);
            uint32_t rh[6];
            memcpy(rh, ring, sizeof(rh));
            const uint32_t rnv = rh[3], rni = rh[4], rnc = rh[5];
            assert(ring_len == 32u + rnv * 24u + rni * 4u + rnc * 32u && rnv == 16u && rnc == 1u);
            const uint8_t *rverts = ring + 32u;
            const uint8_t *ridx = rverts + rnv * 24u;
            const uint8_t *rcmds = ridx + rni * 4u;
            uint32_t rcmd[4];
            memcpy(rcmd, rcmds, sizeof(rcmd));
            assert(rcmd[2] == 0u && rcmd[3] == 3u);
            uint32_t td_ring_rt[7] = { RW, RH, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT | HGFX_TEX_TRANSFER_SRC, 1u };
            HgfxTexture *ring_rt = hgfx_create_texture(ctx, td_ring_rt, 7u);
            HgfxBuffer *ring_rb = hgfx_create_buffer(ctx, RW * RH * 4u, HGFX_USAGE_READBACK);
            assert(ring_rt && ring_rb);
            assert(hgfx_upload_u8(ctx, ui_vb, 0u, rverts, rnv * 24u) == HGFX_OK);
            assert(hgfx_upload_u8(ctx, ui_ib, 0u, ridx, rni * 4u) == HGFX_OK);
            const float clear0[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
            cmd_reset(&cb);
            cmd_begin_render(&cb, hgfx_texture_bindless_id(ctx, ring_rt, 0u), HGFX_TEX_ID_NONE, HGFX_TEX_ID_NONE,
                             hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_DONT_CARE, HGFX_STORE_DONT_CARE, 1u),
                             clear0, 1.0f, (uint16_t)RW, (uint16_t)RH);
            cmd_set_viewport_scissor(&cb, RW, RH);
            cmd_bind_graphics(&cb, 6u);
            cmd_bind_index(&cb, hgfx_buffer_bindless_id(ctx, ui_ib), 0u, HGFX_INDEX_U32);
            struct { uint32_t vb, tex, sampler; float inv_w, inv_h; } rpush = {
                hgfx_buffer_bindless_id(ctx, ui_vb), hgfx_texture_bindless_id(ctx, ui_tex[0], 0u),
                ui_sampler[0], 1.0f / (float)RW, 1.0f / (float)RH };
            cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &rpush, sizeof(rpush));
            cmd_draw_indexed(&cb, rcmd[1], 1u, rcmd[0], 0, 0u);
            cmd_end_render(&cb);
            cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
            cmd_copy_tex_to_buf(&cb, hgfx_texture_bindless_id(ctx, ring_rt, 0u), hgfx_buffer_bindless_id(ctx, ring_rb), 0u, RW, RH);
            assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
            assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_a, 16u) == HGFX_OK);
            assert(hgfx_wait_idle(ctx) == HGFX_OK);
            uint8_t ring_px[192 * 48 * 4];
            assert(hgfx_internal_readback_buffer(ctx, ring_rb, 0u, ring_px, sizeof(ring_px)) == HGFX_OK);
            /* x, y, wanted rgb and alpha in 8-bit steps times two (255 = 510, 127.5 = 255) */
            static const uint32_t probes[][4] = {
                { 39u, 24u, 510u, 510u }, { 44u, 24u, 255u, 255u }, { 34u, 24u, 255u, 255u },
                { 24u, 4u, 255u, 255u },  { 24u, 24u, 0u, 0u },
                { 92u, 24u, 0u, 0u },     { 81u, 24u, 0u, 0u },     { 87u, 24u, 510u, 510u },
                { 135u, 24u, 255u, 510u },
                { 168u, 24u, 510u, 510u },
            };
            uint32_t ring_bad = 0u;
            for (size_t k = 0; k < sizeof(probes) / sizeof(probes[0]); ++k) {
                const uint8_t *got = ring_px + (probes[k][1] * RW + probes[k][0]) * 4u;
                int ok = 1;
                for (uint32_t ch = 0; ch < 4u; ++ch) {
                    int want2 = (int)(ch < 3u ? probes[k][2] : probes[k][3]);
                    if (abs(2 * (int)got[ch] - want2) > 2) ok = 0;
                }
                printf("  ring pixel (%u,%u) = (%u,%u,%u,%u), want rgb %.1f alpha %.1f%s\n", probes[k][0],
                       probes[k][1], got[0], got[1], got[2], got[3], probes[k][2] / 2.0, probes[k][3] / 2.0,
                       ok ? "" : "  MISMATCH");
                if (!ok) ring_bad++;
            }
            assert(ring_bad == 0u);
            printf("  PASS\n");
            free(ring);
            hgfx_destroy_buffer(ring_rb);
            hgfx_destroy_texture(ring_rt);
        }

        free(frame); free(atlas);
        hgfx_destroy_buffer(ui_vb); hgfx_destroy_buffer(ui_ib); hgfx_destroy_buffer(ui_rb);
        for (uint32_t i = 0; i < 3u; ++i) hgfx_destroy_texture(ui_tex[i]);
        hgfx_destroy_texture(ui_rt);
        hgfx_destroy_pipeline(pso_ui);
    }

    /* Test 8: voxel size and palette. Two hand-packed Quad8 faces, drawn at voxel_size 0.5
     * with a caller palette, seen from above through a hand-written top-down projection
     * (world x -> column 16x, world z -> row 16z, depth 1 - y/10). Expected pixels come from
     * the Quad8 layout alone: +Y corners are (x+u, y+1, z+v) and -Y corners (x+u, y, z+h-v)
     * with u along x and v along z, all scaled by voxel_size.
     *   +Y: x1 y3 z2 w3 h2 mat 9  -> world x [0.5,2.0) z [1.0,2.0) -> cols [8,32)  rows [16,32)
     *       sun (0,1,0), ambient 0.35, sky 15, AO 3 -> light 1.0 -> palette[9] = (30,144,200)
     *   -Y: x5 y1 z0 w2 h3 mat 10 -> world x [2.5,3.5) z [0.0,1.5) -> cols [40,56) rows [0,24)
     *       ndotl 0 -> light 0.35 -> 0.35 * palette[10] (200,100,40) = (70,35,14) */
    printf("[test 8] voxel_size 0.5 + caller palette vs hand-derived ±Y quads...\n");
    {
        const uint32_t quads8[4] = {
            0x00110861u, 0x00F009FFu, /* +Y: x=1 y=3 z=2 w_m1=2 h_m1=1 dir=0 | AO 3333, mat 9, sky 15 */
            0x02208025u, 0x00F00AFFu, /* -Y: x=5 y=1 z=0 w_m1=1 h_m1=2 dir=1 | AO 3333, mat 10, sky 15 */
        };
        uint32_t pal16[16] = {0};
        pal16[9]  = 0xFFC8901Eu; /* (30, 144, 200) */
        pal16[10] = 0xFF2864C8u; /* (200, 100, 40) */
        const uint32_t vis_blk[8] = { 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u }; /* quad_offset, quad_count, chunk 0,0,0 */
        HgfxBuffer *v_quads = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *v_pal   = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *v_vis   = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        assert(v_quads && v_pal && v_vis);
        assert(hgfx_upload_u32(ctx, v_quads, 0u, quads8, 4u) == HGFX_OK);
        assert(hgfx_upload_u32(ctx, v_pal, 0u, pal16, 16u) == HGFX_OK);
        assert(hgfx_upload_u32(ctx, v_vis, 0u, vis_blk, 8u) == HGFX_OK);

        float vp_top[16] = {0};
        vp_top[0] = 0.5f;  vp_top[12] = -1.0f;  /* clip.x = x/2 - 1 */
        vp_top[9] = -0.5f; vp_top[13] = 1.0f;   /* clip.y = 1 - z/2 */
        vp_top[6] = -0.1f; vp_top[14] = 1.0f;   /* clip.z = 1 - y/10 */
        vp_top[15] = 1.0f;
        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        OracleVoxelPush tpush = { hgfx_buffer_bindless_id(ctx, v_vis), hgfx_buffer_bindless_id(ctx, v_quads),
                                  id_cam, 0u, { 0.0f, 1.0f, 0.0f }, 0.35f,
                                  hgfx_buffer_bindless_id(ctx, v_pal), 0.5f };
        assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
        cmd_reset(&cb);
        cmd_begin_render(&cb, id_c1x, HGFX_TEX_ID_NONE, id_d1x,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                         black, 1.0f, (uint16_t)W, (uint16_t)H);
        cmd_set_viewport_scissor(&cb, W, H);
        cmd_bind_graphics(&cb, 2u);
        cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &tpush, sizeof(tpush));
        cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
        cmd_draw_indexed(&cb, 6u, 64u, 0u, 0, 0u); /* one 64-quad page */
        cmd_end_render(&cb);
        cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
        cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);
        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_top, 16u) == HGFX_OK);
        assert(hgfx_wait_idle(ctx) == HGFX_OK);
        assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);

        uint32_t v_bad = 0u;
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                uint8_t want[3] = { 0u, 0u, 0u };
                if (x >= 8u && x < 32u && y >= 16u && y < 32u) {
                    want[0] = 30u; want[1] = 144u; want[2] = 200u;
                } else if (x >= 40u && x < 56u && y < 24u) {
                    want[0] = 70u; want[1] = 35u; want[2] = 14u;
                }
                const uint8_t *got = gpu_px + (y * W + x) * 4u;
                for (uint32_t ch = 0; ch < 3u; ++ch) {
                    if (abs((int)got[ch] - (int)want[ch]) > 2) {
                        if (v_bad < 8u) {
                            printf("  pixel (%u,%u) = (%u,%u,%u), want (%u,%u,%u)\n", x, y,
                                   got[0], got[1], got[2], want[0], want[1], want[2]);
                        }
                        v_bad++;
                        break;
                    }
                }
            }
        }
        printf("  voxel pixels off the hand-derived image: %u of %u\n", v_bad, W * H);
        assert(v_bad == 0u);
        printf("  PASS\n");
        hgfx_destroy_buffer(v_quads); hgfx_destroy_buffer(v_pal); hgfx_destroy_buffer(v_vis);
    }

    /* Test 9: instanced mesh through shaders/mesh_instanced.slang (docs/layouts.md#mesh). One
     * tilted quad, corners p(u,v) = (u, v, v), face normal (0, 1, -1)/sqrt2, drawn twice from
     * one indexed draw with the test 8 top-down projection, sun (0,1,0), ambient 0.2, so
     * light = 0.2 + 0.8 * n.y for the transformed face normal n.
     *   instance 0: scale (2, 1, 0.5), translate (0.5, 1, 0.25) -> x [0.5,2.5] z [0.25,0.75]
     *     -> cols [8,40) rows [4,12). The face becomes y = 2z, normal (0,1,-2)/sqrt5, n.y 0.4472
     *     -> light 0.5578 * (200,100,50) = (112,56,28). (Transforming n by M itself would give
     *     (0,2,-1)/sqrt5 and light 0.9155.)
     *   instance 1: mirror x, translate (3.5, 1, 1.5) -> x [2.5,3.5] z [1.5,2.5]
     *     -> cols [40,56) rows [24,40). Mirroring keeps the outward normal (0,1,-1)/sqrt2,
     *     n.y 0.7071 -> light 0.7657 * (40,180,240) = (31,138,184). (An unsigned cofactor
     *     would flip it to n.y < 0 and light 0.2.) */
    printf("[test 9] instanced mesh: per-instance affine + color, flat face normals...\n");
    {
        size_t mvs_len = 0, mfs_len = 0;
        snprintf(path, sizeof(path), "%s/mesh_vs.spv", shader_dir);
        uint8_t *mvs = oracle_read_file(path, &mvs_len);
        snprintf(path, sizeof(path), "%s/mesh_fs.spv", shader_dir);
        uint8_t *mfs = oracle_read_file(path, &mfs_len);
        assert(mvs && mfs);
        uint32_t mesh_desc[8] = {
            7u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 1u,
            HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 32u, 0u, 0u
        };
        HgfxPipeline *pso_mesh = hgfx_create_graphics_pipeline(ctx, mvs, mvs_len, mfs, mfs_len, mesh_desc, 8u);
        assert(pso_mesh != NULL);
        free(mvs); free(mfs);

        const float s = 0.70710678f;
        const float verts[24] = {
            0.0f, 0.0f, 0.0f, 0.0f, s, -s,
            1.0f, 0.0f, 0.0f, 0.0f, s, -s,
            1.0f, 1.0f, 1.0f, 0.0f, s, -s,
            0.0f, 1.0f, 1.0f, 0.0f, s, -s,
        };
        const uint16_t idx[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
        float inst[32] = {
            2.0f, 0.0f, 0.0f, 0.5f,   0.0f, 1.0f, 0.0f, 1.0f,   0.0f, 0.0f, 0.5f, 0.25f,
            0.0f, 0.0f, 0.0f, 0.0f,
            -1.0f, 0.0f, 0.0f, 3.5f,  0.0f, 1.0f, 0.0f, 1.0f,   0.0f, 0.0f, 1.0f, 1.5f,
            0.0f, 0.0f, 0.0f, 0.0f,
        };
        const uint32_t color0 = 0xFF3264C8u; /* (200, 100, 50) */
        const uint32_t color1 = 0xFFF0B428u; /* (40, 180, 240) */
        memcpy(&inst[12], &color0, 4u);
        memcpy(&inst[28], &color1, 4u);
        HgfxBuffer *m_vtx  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *m_inst = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
        HgfxBuffer *m_idx  = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
        assert(m_vtx && m_inst && m_idx);
        assert(hgfx_upload_f32(ctx, m_vtx, 0u, verts, 24u) == HGFX_OK);
        assert(hgfx_upload_f32(ctx, m_inst, 0u, inst, 32u) == HGFX_OK);
        assert(hgfx_upload_u8(ctx, m_idx, 0u, (const uint8_t *)idx, sizeof(idx)) == HGFX_OK);

        struct { uint32_t vtx, inst, cam, cam_off; float sun[3]; float ambient; } mpush = {
            hgfx_buffer_bindless_id(ctx, m_vtx), hgfx_buffer_bindless_id(ctx, m_inst), id_cam, 0u,
            { 0.0f, 1.0f, 0.0f }, 0.2f
        };
        float vp_top[16] = {0};
        vp_top[0] = 0.5f;  vp_top[12] = -1.0f;
        vp_top[9] = -0.5f; vp_top[13] = 1.0f;
        vp_top[6] = -0.1f; vp_top[14] = 1.0f;
        vp_top[15] = 1.0f;
        const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
        cmd_reset(&cb);
        cmd_begin_render(&cb, id_c1x, HGFX_TEX_ID_NONE, id_d1x,
                         hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                         black, 1.0f, (uint16_t)W, (uint16_t)H);
        cmd_set_viewport_scissor(&cb, W, H);
        cmd_bind_graphics(&cb, 7u);
        cmd_push_const(&cb, HGFX_STAGE_VERTEX, 0u, &mpush, sizeof(mpush));
        cmd_bind_index(&cb, hgfx_buffer_bindless_id(ctx, m_idx), 0u, HGFX_INDEX_U16);
        cmd_draw_indexed(&cb, 6u, 2u, 0u, 0, 0u);
        cmd_end_render(&cb);
        cmd_barrier(&cb, HGFX_BARRIER_RENDER_TO_TRANSFER);
        cmd_copy_tex_to_buf(&cb, id_c1x, id_rb, 0u, W, H);
        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp_top, 16u) == HGFX_OK);
        assert(hgfx_wait_idle(ctx) == HGFX_OK);
        assert(hgfx_internal_readback_buffer(ctx, buf_rb, 0u, gpu_px, W * H * 4u) == HGFX_OK);

        uint32_t m_bad = 0u;
        for (uint32_t y = 0; y < H; ++y) {
            for (uint32_t x = 0; x < W; ++x) {
                uint8_t want[3] = { 0u, 0u, 0u };
                if (x >= 8u && x < 40u && y >= 4u && y < 12u) {
                    want[0] = 112u; want[1] = 56u; want[2] = 28u;
                } else if (x >= 40u && x < 56u && y >= 24u && y < 40u) {
                    want[0] = 31u; want[1] = 138u; want[2] = 184u;
                }
                const uint8_t *got = gpu_px + (y * W + x) * 4u;
                for (uint32_t ch = 0; ch < 3u; ++ch) {
                    if (abs((int)got[ch] - (int)want[ch]) > 2) {
                        if (m_bad < 8u) {
                            printf("  pixel (%u,%u) = (%u,%u,%u), want (%u,%u,%u)\n", x, y,
                                   got[0], got[1], got[2], want[0], want[1], want[2]);
                        }
                        m_bad++;
                        break;
                    }
                }
            }
        }
        printf("  mesh pixels off the hand-derived image: %u of %u\n", m_bad, W * H);
        assert(m_bad == 0u);
        printf("  PASS\n");
        hgfx_destroy_buffer(m_vtx); hgfx_destroy_buffer(m_inst); hgfx_destroy_buffer(m_idx);
        hgfx_destroy_pipeline(pso_mesh);
    }

    /* Verify ZERO Vulkan validation / SyncVal errors across entire run */
    uint32_t val_errs = hgfx_internal_validation_error_count(ctx);
    printf("[validation] VK_LAYER_KHRONOS_validation + SyncVal errors = %u\n", val_errs);
    assert(val_errs == 0u);

    free(gpu_px);
    free(cpu_px);
    cmd_free(&cb);
    hgfx_destroy_texture(tex_c1x);
    hgfx_destroy_texture(tex_d1x);
    hgfx_destroy_texture(tex_c4x);
    hgfx_destroy_texture(tex_d4x);
    hgfx_destroy_buffer(buf_idx);
    hgfx_destroy_buffer(buf_quad);
    hgfx_destroy_buffer(buf_blk);
    hgfx_destroy_buffer(buf_cull);
    hgfx_destroy_buffer(buf_vis);
    hgfx_destroy_buffer(buf_ind);
    hgfx_destroy_buffer(buf_cam);
    hgfx_destroy_buffer(buf_rb);
    hgfx_destroy_buffer(buf_pal);
    hgfx_destroy_pipeline(pso_cull);
    hgfx_destroy_pipeline(pso_vox_1x);
    hgfx_destroy_pipeline(pso_vox_4x);
    hgfx_destroy(ctx);

    printf("ALL LINUX VULKAN SMOKE TESTS PASSED (0 validation errors).\n");
    return 0;
}
