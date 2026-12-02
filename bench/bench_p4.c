#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx.h"
#include "hgfx_cmd.h"
#include "hgfx_internal.h"
#include "hgfx_pacer.h"
#include "../tests/c/test_cpu_oracle.h"

/*
 * P4 Voxel Submission Benchmark (Linux Vulkan 1.3):
 * Compares the three Linux submission variants on the same multi-chunk Quad8 scene:
 *   1. P4 paged single instanced draw (`vkCmdDrawIndexedIndirect`, 1 draw call)
 *   2. Indirect-count (`vkCmdDrawIndexedIndirectCount`, 1 count-indirect call)
 *   3. CPU draw loop (N individual `vkCmdDrawIndexedIndirect` calls)
 *
 * Only variant 1 (P4 paged single instanced draw) is the shipped voxel render path;
 * variants 2 and 3 live exclusively in this benchmark for comparative measurement.
 */

typedef struct {
    uint32_t index_count;
    uint32_t instance_count;
    uint32_t first_index;
    int32_t  vertex_offset;
    uint32_t first_instance;
} IndirectArgs20;

typedef struct {
    uint32_t quad_offset;
    uint32_t quad_count;
    int32_t  chunk_x;
    int32_t  chunk_y;
    int32_t  chunk_z;
    uint32_t face_dir;
    uint32_t pad0;
    uint32_t pad1;
} BenchVisibleBlock;

int main(int argc, char **argv) {
    const char *shader_dir = (argc > 1) ? argv[1] : "shaders/out";
    uint32_t total_blocks  = (argc > 2) ? (uint32_t)atoi(argv[2]) : 2048u;
    uint32_t iters         = (argc > 3) ? (uint32_t)atoi(argv[3]) : 8u;
    const uint32_t quads_per_block = 32u; /* average half-full 64-quad page */
    const uint32_t W = 256u, H = 256u;

    HgfxContext *ctx = hgfx_create(W, H, HGFX_FLAG_HEADLESS,
                                   (const uint8_t *)"bench_p4", 8u, NULL, 0u);
    assert(ctx != NULL);

    uint32_t sinfo[6] = {0};
    hgfx_get_surface_info(ctx, sinfo, 6u);
    int has_indirect_count = (sinfo[5] & HGFX_CAP_DRAW_INDIRECT_COUNT) != 0u;

    char path[512];
    size_t vs_len = 0, fs_len = 0;
    snprintf(path, sizeof(path), "%s/voxel_vs.spv", shader_dir);
    uint8_t *vs_spv = oracle_read_file(path, &vs_len);
    snprintf(path, sizeof(path), "%s/voxel_fs_opaque.spv", shader_dir);
    uint8_t *fs_spv = oracle_read_file(path, &fs_len);
    assert(vs_spv && fs_spv);

    uint32_t gdesc[8] = {
        1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_FORMAT_D32_FLOAT, 1u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 40u, 0u, 0u
    };
    HgfxPipeline *pso = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_spv, fs_len, gdesc, 8u);
    assert(pso != NULL);
    free(vs_spv); free(fs_spv);

    uint32_t total_quads = total_blocks * quads_per_block;
    HgfxBuffer *buf_idx  = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_quad = hgfx_create_buffer(ctx, (uint64_t)total_quads * 8u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_vis  = hgfx_create_buffer(ctx, (uint64_t)total_blocks * 32u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_ind_p4 = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_STORAGE | HGFX_USAGE_INDIRECT | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_ind_many = hgfx_create_buffer(ctx, (uint64_t)total_blocks * 20u + 64u, HGFX_USAGE_STORAGE | HGFX_USAGE_INDIRECT | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_cnt  = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_STORAGE | HGFX_USAGE_INDIRECT | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_cam  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_UNIFORM | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_pal  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    assert(buf_pal != NULL);
    assert(hgfx_upload_u32(ctx, buf_pal, 0u, oracle_palette, ORACLE_PALETTE_LEN) == HGFX_OK);
    assert(buf_idx && buf_quad && buf_vis && buf_ind_p4 && buf_ind_many && buf_cnt && buf_cam);

    uint16_t quad_indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    hgfx_upload_u8(ctx, buf_idx, 0u, (const uint8_t *)quad_indices, sizeof(quad_indices));

    /* Populate synthetic multi-chunk scene */
    OracleQuad8 *quads = (OracleQuad8 *)malloc((size_t)total_quads * sizeof(OracleQuad8));
    BenchVisibleBlock *vblks = (BenchVisibleBlock *)calloc(total_blocks, sizeof(BenchVisibleBlock));
    IndirectArgs20 *many_args = (IndirectArgs20 *)calloc(total_blocks, sizeof(IndirectArgs20));
    uint32_t grid = (uint32_t)ceil(sqrt((double)total_blocks));
    for (uint32_t b = 0; b < total_blocks; ++b) {
        vblks[b].quad_offset = b * quads_per_block;
        vblks[b].quad_count  = quads_per_block;
        vblks[b].chunk_x     = (int32_t)((b % grid) * 4u);
        vblks[b].chunk_y     = (int32_t)((b / grid) * 4u);
        vblks[b].chunk_z     = (int32_t)(b % 8u);
        vblks[b].face_dir    = 4u;

        many_args[b].index_count    = 6u;
        many_args[b].instance_count = quads_per_block;
        many_args[b].first_index    = 0u;
        many_args[b].vertex_offset  = 0;
        many_args[b].first_instance = b * 64u;

        for (uint32_t q = 0; q < quads_per_block; ++q) {
            uint32_t idx = b * quads_per_block + q;
            quads[idx] = oracle_pack_quad8(
                q & 3u, (q >> 2) & 3u, (q >> 4) & 1u, 1u, 1u, 4u,
                3u, 3u, 3u, 3u, (b + q) & 7u, 14u);
        }
    }
    IndirectArgs20 p4_arg = { 6u, total_blocks * 64u, 0u, 0, 0u };
    hgfx_upload_u8(ctx, buf_quad, 0u, (const uint8_t *)quads, (uint64_t)total_quads * 8u);
    hgfx_upload_u8(ctx, buf_vis, 0u, (const uint8_t *)vblks, (uint64_t)total_blocks * 32u);
    hgfx_upload_u8(ctx, buf_ind_p4, 0u, (const uint8_t *)&p4_arg, sizeof(p4_arg));
    hgfx_upload_u8(ctx, buf_ind_many, 0u, (const uint8_t *)many_args, (uint64_t)total_blocks * 20u);
    hgfx_upload_u32(ctx, buf_cnt, 0u, &total_blocks, 1u);
    free(quads); free(vblks); free(many_args);

    uint32_t td_c[7] = { W, H, 1u, 1u, HGFX_FORMAT_RGBA8_UNORM, HGFX_TEX_RT, 1u };
    uint32_t td_d[7] = { W, H, 1u, 1u, HGFX_FORMAT_D32_FLOAT,   HGFX_TEX_DEPTH, 1u };
    HgfxTexture *tex_c = hgfx_create_texture(ctx, td_c, 7u);
    HgfxTexture *tex_d = hgfx_create_texture(ctx, td_d, 7u);

    uint32_t id_idx  = hgfx_buffer_bindless_id(ctx, buf_idx);
    uint32_t id_quad = hgfx_buffer_bindless_id(ctx, buf_quad);
    uint32_t id_vis  = hgfx_buffer_bindless_id(ctx, buf_vis);
    uint32_t id_ip4  = hgfx_buffer_bindless_id(ctx, buf_ind_p4);
    uint32_t id_imny = hgfx_buffer_bindless_id(ctx, buf_ind_many);
    uint32_t id_cnt  = hgfx_buffer_bindless_id(ctx, buf_cnt);
    uint32_t id_cam  = hgfx_buffer_bindless_id(ctx, buf_cam);
    uint32_t id_c    = hgfx_texture_bindless_id(ctx, tex_c, 0u);
    uint32_t id_d    = hgfx_texture_bindless_id(ctx, tex_d, 0u);

    float vp[16];
    oracle_mat4_ortho(0.0f, (float)(grid * 4u), 0.0f, (float)(grid * 4u), -10.0f, 40.0f, vp);
    float clr[4] = { 0.05f, 0.05f, 0.08f, 1.0f };
    OracleVoxelPush vpush = { id_vis, id_quad, id_cam, 0u, { 0.3f, 0.7f, 0.65f }, 0.35f,
                              hgfx_buffer_bindless_id(ctx, buf_pal), 1.0f };

    OracleCmdBuf cb;
    cmd_init(&cb, (size_t)total_blocks * 32u + 4096u);

    printf("P4 Benchmark: blocks=%u quads=%u viewport=%ux%u iters=%u indirect_count_cap=%d\n",
           total_blocks, total_quads, W, H, iters, has_indirect_count);

    for (int mode = 0; mode < 3; ++mode) {
        if (mode == 1 && !has_indirect_count) {
            printf("  variant=indirect_count: SKIPPED (device lacks drawIndirectCount)\n");
            continue;
        }
        const char *name = (mode == 0) ? "p4_paged_single_draw"
                         : (mode == 1) ? "indirect_count"
                                       : "cpu_draw_loop";
        uint64_t enc_sum = 0, total_sum = 0;
        size_t cmd_bytes_len = 0;

        for (uint32_t it = 0; it < iters + 1u; ++it) {
            uint64_t timing[7] = {0};
            assert(hgfx_frame_begin(ctx, timing, 7u) == HGFX_OK);
            cmd_reset(&cb);
            cmd_begin_render(&cb, id_c, HGFX_TEX_ID_NONE, id_d,
                             hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE, HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                             clr, 1.0f, (uint16_t)W, (uint16_t)H);
            cmd_set_viewport_scissor(&cb, W, H);
            cmd_bind_graphics(&cb, 1u);
            cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
            cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
            if (mode == 0) {
                cmd_draw_indexed_indirect(&cb, id_ip4, 0u, 1u, 20u);
            } else if (mode == 1) {
                cmd_draw_indexed_indirect_count(&cb, id_imny, 0u, id_cnt, total_blocks, 0u, 20u);
            } else {
                for (uint32_t b = 0; b < total_blocks; ++b) {
                    cmd_draw_indexed_indirect(&cb, id_imny, (uint64_t)b * 20u, 1u, 20u);
                }
            }
            cmd_end_render(&cb);
            cmd_bytes_len = cb.len;

            uint64_t t0 = hgfx_mono_ns();
            assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
            uint64_t t1 = hgfx_mono_ns();
            assert(hgfx_frame_latch_and_submit(ctx, buf_cam, 0u, vp, 16u) == HGFX_OK);
            assert(hgfx_wait_idle(ctx) == HGFX_OK);
            uint64_t t2 = hgfx_mono_ns();

            if (it > 0u) { /* skip warmup iteration 0 */
                enc_sum   += (t1 - t0);
                total_sum += (t2 - t0);
            }
        }
        double enc_us   = (double)enc_sum   / (double)iters / 1000.0;
        double frame_ms = (double)total_sum / (double)iters / 1e6;
        uint32_t draws  = (mode == 2) ? total_blocks : 1u;
        printf("  variant=%-21s draws=%-5u cmd_bytes=%-6zu encode_us=%7.1f frame_ms=%6.2f\n",
               name, draws, cmd_bytes_len, enc_us, frame_ms);
    }

    cmd_free(&cb);
    hgfx_destroy_texture(tex_c); hgfx_destroy_texture(tex_d);
    hgfx_destroy_buffer(buf_idx); hgfx_destroy_buffer(buf_quad); hgfx_destroy_buffer(buf_vis);
    hgfx_destroy_buffer(buf_ind_p4); hgfx_destroy_buffer(buf_ind_many); hgfx_destroy_buffer(buf_cnt);
    hgfx_destroy_buffer(buf_cam);
    hgfx_destroy_buffer(buf_pal);
    hgfx_destroy_pipeline(pso);
    hgfx_destroy(ctx);
    return 0;
}
