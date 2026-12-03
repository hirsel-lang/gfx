#define _POSIX_C_SOURCE 200809L
#include "hgfx.h"
#include "hgfx_cmd.h"
#include "hgfx_internal.h"
#include "test_cpu_oracle.h"

#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-server.h>

extern const struct wl_interface xdg_wm_base_interface;

/*
 * Minimal in-process Wayland compositor supporting wl_compositor, wl_shm (via
 * wl_display_init_shm), and xdg_wm_base so Mesa lavapipe WSI can create a real
 * Wayland VkSwapchainKHR and run multi-frame vkAcquireNextImageKHR /
 * vkQueuePresentKHR under VK_LAYER_KHRONOS_validation + SyncVal.
 */
struct WlFixture {
    struct wl_display  *display;
    struct wl_resource *window_surface;
    struct wl_resource *pending_buffer;
    struct wl_resource *attached_buffer;
    struct wl_resource *frame_cb;
    uint32_t            commit_count;
    int                 stop_fd;
};

static int wl_dispatch(const void *impl, void *target, uint32_t opcode,
                       const struct wl_message *message, union wl_argument *args);

static struct wl_resource *wl_make_res(struct WlFixture *f, struct wl_client *client,
                                       const struct wl_interface *iface,
                                       uint32_t version, uint32_t id) {
    struct wl_resource *res = wl_resource_create(client, iface, (int)version, id);
    assert(res);
    wl_resource_set_dispatcher(res, wl_dispatch, iface, f, NULL);
    return res;
}

static int wl_dispatch(const void *impl, void *target, uint32_t opcode,
                       const struct wl_message *message, union wl_argument *args) {
    (void)opcode;
    const struct wl_interface *iface = impl;
    struct wl_resource *res = target;
    struct WlFixture *f = wl_resource_get_user_data(res);
    const char *req = message->name;

    if (iface == &wl_surface_interface && strcmp(req, "frame") == 0) {
        struct wl_resource *cb = wl_make_res(f, wl_resource_get_client(res),
                                             &wl_callback_interface, 1u, args[0].n);
        if (f->frame_cb) {
            wl_callback_send_done(f->frame_cb, f->commit_count);
            wl_resource_destroy(f->frame_cb);
        }
        f->frame_cb = cb;
        return 0;
    }

    if (message->signature[0] == 'n') {
        const struct wl_interface *child = message->types[0];
        uint32_t ver = (uint32_t)wl_resource_get_version(res);
        if (ver > (uint32_t)child->version) ver = (uint32_t)child->version;
        struct wl_resource *obj = wl_make_res(f, wl_resource_get_client(res), child, ver, args[0].n);
        if (child == &wl_surface_interface && !f->window_surface) {
            f->window_surface = obj;
        }
        return 0;
    }

    if (strcmp(req, "destroy") == 0 || strcmp(req, "release") == 0) {
        if (res == f->window_surface) f->window_surface = NULL;
        if (res == f->frame_cb) f->frame_cb = NULL;
        wl_resource_destroy(res);
        return 0;
    }

    if (iface == &wl_surface_interface && strcmp(req, "attach") == 0) {
        f->pending_buffer = (struct wl_resource *)args[0].o;
        return 0;
    }

    if (iface == &wl_surface_interface && strcmp(req, "commit") == 0) {
        f->commit_count++;
        if (f->pending_buffer) {
            if (f->attached_buffer && f->attached_buffer != f->pending_buffer) {
                wl_buffer_send_release(f->attached_buffer);
            }
            f->attached_buffer = f->pending_buffer;
            f->pending_buffer = NULL;
            /* Release immediately too so FIFO/MAILBOX swapchain acquire never stalls in test */
            wl_buffer_send_release(f->attached_buffer);
            f->attached_buffer = NULL;
        }
        if (f->frame_cb) {
            wl_callback_send_done(f->frame_cb, f->commit_count * 16u);
            wl_resource_destroy(f->frame_cb);
            f->frame_cb = NULL;
        }
        wl_display_flush_clients(f->display);
        return 0;
    }

    return 0;
}

struct WlGlobalDesc {
    struct WlFixture          *fixture;
    const struct wl_interface *iface;
    uint32_t                   version;
};

static void wl_bind_global(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    struct WlGlobalDesc *g = data;
    (void)wl_make_res(g->fixture, client, g->iface, version, id);
}

static int wl_stop_ready(int fd, uint32_t mask, void *data) {
    (void)mask;
    struct WlFixture *f = data;
    char byte = 0;
    ssize_t n = read(fd, &byte, 1);
    (void)n;
    wl_display_terminate(f->display);
    return 0;
}

static void *wl_compositor_thread(void *arg) {
    wl_display_run((struct wl_display *)arg);
    return NULL;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s SHADER_DIR\n", argv[0]);
        return 2;
    }
    const char *shader_dir = argv[1];
    char path[512];

    int wire[2], stop_pipe[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, wire) == 0);
    assert(pipe(stop_pipe) == 0);

    struct WlFixture fix;
    memset(&fix, 0, sizeof(fix));
    fix.display = wl_display_create();
    fix.stop_fd = stop_pipe[0];
    assert(fix.display && wl_display_init_shm(fix.display) == 0);

    struct WlGlobalDesc globals[] = {
        { &fix, &wl_compositor_interface, 4u },
        { &fix, &xdg_wm_base_interface, 2u },
    };
    for (size_t i = 0; i < sizeof(globals) / sizeof(globals[0]); ++i) {
        assert(wl_global_create(fix.display, globals[i].iface, (int)globals[i].version,
                                &globals[i], wl_bind_global));
    }
    struct wl_event_source *stop_src = wl_event_loop_add_fd(
        wl_display_get_event_loop(fix.display), stop_pipe[0],
        WL_EVENT_READABLE, wl_stop_ready, &fix);
    assert(stop_src && wl_client_create(fix.display, wire[1]));

    pthread_t thread;
    assert(pthread_create(&thread, NULL, wl_compositor_thread, fix.display) == 0);

    char sock_env[24];
    snprintf(sock_env, sizeof(sock_env), "%d", wire[0]);
    assert(setenv("WAYLAND_SOCKET", sock_env, 1) == 0);

    const uint32_t W = 64u, H = 64u;
    HgfxContext *ctx = hgfx_create(W, H, HGFX_FLAG_VALIDATION,
                                   (const uint8_t *)"syncval_repro", 13u, NULL, 0u);
    assert(ctx != NULL);

    uint32_t sinfo[6] = {0};
    assert(hgfx_get_surface_info(ctx, sinfo, 6u) == HGFX_OK);
    assert(sinfo[4] == HGFX_BACKEND_VULKAN);
    assert((sinfo[5] & HGFX_CAP_HEADLESS) == 0u);

    size_t cull_len = 0, vs_len = 0, fs_len = 0;
    snprintf(path, sizeof(path), "%s/voxel_cull.spv", shader_dir);
    uint8_t *cull_spv = oracle_read_file(path, &cull_len);
    snprintf(path, sizeof(path), "%s/voxel_vs.spv", shader_dir);
    uint8_t *vs_spv = oracle_read_file(path, &vs_len);
    snprintf(path, sizeof(path), "%s/voxel_fs_opaque.spv", shader_dir);
    uint8_t *fs_spv = oracle_read_file(path, &fs_len);
    assert(cull_spv && vs_spv && fs_spv);

    uint32_t c_spec[1] = { 1u };
    HgfxPipeline *pso_cull = hgfx_create_compute_pipeline(ctx, cull_spv, cull_len, c_spec, 1u, 32u);
    /* Wayland lavapipe swapchain picks BGRA8_SRGB or BGRA8_UNORM; match swapchain format (BGRA8_SRGB). */
    uint32_t g1x_desc[8] = {
        2u, HGFX_FORMAT_BGRA8_SRGB, HGFX_FORMAT_D32_FLOAT, 1u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 40u, 0u, 0u
    };
    HgfxPipeline *pso_1x = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_spv, fs_len, g1x_desc, 8u);
    uint32_t g4x_desc[8] = {
        3u, HGFX_FORMAT_BGRA8_SRGB, HGFX_FORMAT_D32_FLOAT, 4u,
        HGFX_PSO_DEPTH_TEST | HGFX_PSO_DEPTH_WRITE, 40u, 0u, 0u
    };
    HgfxPipeline *pso_4x = hgfx_create_graphics_pipeline(ctx, vs_spv, vs_len, fs_spv, fs_len, g4x_desc, 8u);
    assert(pso_cull && pso_1x && pso_4x);
    free(cull_spv); free(vs_spv); free(fs_spv);

    HgfxBuffer *buf_idx  = hgfx_create_buffer(ctx, 64u, HGFX_USAGE_INDEX | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_quad = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_blk  = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_cull = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_vis  = hgfx_create_buffer(ctx, 4096u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_ind  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_INDIRECT | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_cam  = hgfx_create_buffer(ctx, 512u, HGFX_USAGE_STORAGE | HGFX_USAGE_UNIFORM | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_pal  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *buf_dev  = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_DEVICE_ONLY);
    HgfxBuffer *buf_copy = hgfx_create_buffer(ctx, 256u, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    assert(buf_idx && buf_quad && buf_blk && buf_cull && buf_vis && buf_ind && buf_cam && buf_pal && buf_dev && buf_copy);

    uint16_t quad_indices[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    assert(hgfx_upload_u8(ctx, buf_idx, 0u, (const uint8_t *)quad_indices, sizeof(quad_indices)) == HGFX_OK);
    assert(hgfx_upload_u32(ctx, buf_pal, 0u, oracle_palette, ORACLE_PALETTE_LEN) == HGFX_OK);

    OracleQuad8 quad = oracle_pack_quad8(1u, 1u, 3u, 4u, 4u, 4u, 3u, 3u, 3u, 3u, 1u, 15u);
    assert(hgfx_upload_u32(ctx, buf_quad, 0u, (const uint32_t *)&quad, 2u) == HGFX_OK);

    OracleBlockDesc blk;
    memset(&blk, 0, sizeof(blk));
    blk.aabb_max[0] = 8.0f; blk.aabb_max[1] = 8.0f; blk.aabb_max[2] = 8.0f;
    blk.quad_count_and_dir = 1u | (6u << 8);
    assert(hgfx_upload_u8(ctx, buf_blk, 0u, (const uint8_t *)&blk, sizeof(blk)) == HGFX_OK);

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

    uint32_t td_d1x[7] = { W, H, 1u, 1u, HGFX_FORMAT_D32_FLOAT, HGFX_TEX_DEPTH, 1u };
    uint32_t td_c4x[7] = { W, H, 1u, 1u, HGFX_FORMAT_BGRA8_SRGB, HGFX_TEX_RT | HGFX_TEX_MSAA_4X, 4u };
    uint32_t td_d4x[7] = { W, H, 1u, 1u, HGFX_FORMAT_D32_FLOAT, HGFX_TEX_DEPTH | HGFX_TEX_MSAA_4X, 4u };
    HgfxTexture *tex_d1x = hgfx_create_texture(ctx, td_d1x, 7u);
    HgfxTexture *tex_c4x = hgfx_create_texture(ctx, td_c4x, 7u);
    HgfxTexture *tex_d4x = hgfx_create_texture(ctx, td_d4x, 7u);
    assert(tex_d1x && tex_c4x && tex_d4x);

    uint32_t id_idx  = hgfx_buffer_bindless_id(ctx, buf_idx);
    uint32_t id_quad = hgfx_buffer_bindless_id(ctx, buf_quad);
    uint32_t id_blk  = hgfx_buffer_bindless_id(ctx, buf_blk);
    uint32_t id_cull = hgfx_buffer_bindless_id(ctx, buf_cull);
    uint32_t id_vis  = hgfx_buffer_bindless_id(ctx, buf_vis);
    uint32_t id_ind  = hgfx_buffer_bindless_id(ctx, buf_ind);
    uint32_t id_cam  = hgfx_buffer_bindless_id(ctx, buf_cam);
    uint32_t id_pal  = hgfx_buffer_bindless_id(ctx, buf_pal);
    uint32_t id_dev  = hgfx_buffer_bindless_id(ctx, buf_dev);
    uint32_t id_copy = hgfx_buffer_bindless_id(ctx, buf_copy);
    uint32_t id_d1x  = hgfx_texture_bindless_id(ctx, tex_d1x, 0u);
    uint32_t id_c4x  = hgfx_texture_bindless_id(ctx, tex_c4x, 0u);
    uint32_t id_d4x  = hgfx_texture_bindless_id(ctx, tex_d4x, 0u);

    float vp[16];
    oracle_mat4_ortho(0.0f, 8.0f, 0.0f, 8.0f, 0.0f, 10.0f, vp);
    float clear_col[4] = { 0.05f, 0.08f, 0.12f, 1.0f };
    OracleCullPush cp = { id_blk, id_cull, id_vis, id_ind, 1u, {0, 0, 0} };

    OracleCmdBuf cb;
    cmd_init(&cb, 8192);

    /* Run 8 consecutive frames in flight WITHOUT hgfx_wait_idle between frames:
     * - frames 0..3: 1x direct to swapchain + intra-frame second fill_zero/cull/draw_indirect
     *   + second LOAD_LOAD overlay pass to swapchain + timestamps + DEVICE_ONLY staged copy;
     * - frame 4: present-mode swapchain recreation;
     * - frames 4..7: 4x MSAA resolve to swapchain + second LOAD_LOAD pass to swapchain. */
    for (uint32_t frame = 0; frame < 8u; ++frame) {
        if (frame == 4u) {
            assert(hgfx_set_present_mode(ctx, HGFX_PRESENT_FIFO_VSYNC) == HGFX_OK);
        }
        uint32_t staged_word[4] = { frame, frame + 1u, frame + 2u, frame + 3u };
        assert(hgfx_upload_u32(ctx, buf_dev, 0u, staged_word, 4u) == HGFX_OK);

        uint64_t timing[7] = {0};
        int32_t brc = hgfx_frame_begin(ctx, timing, 7u);
        assert(brc == HGFX_OK);

        cmd_reset(&cb);
        cmd_u16(&cb, HGFX_OP_TIMESTAMP); cmd_u16(&cb, 8u); cmd_u32(&cb, 0u);

        cmd_u16(&cb, HGFX_OP_COPY_BUFFER); cmd_u16(&cb, 40u);
        cmd_u32(&cb, id_dev); cmd_u32(&cb, id_copy); cmd_u32(&cb, 0u);
        cmd_u64(&cb, 0u); cmd_u64(&cb, 0u); cmd_u64(&cb, 16u);

        cmd_fill_zero(&cb, id_ind, 0u, 20u);
        cmd_barrier(&cb, HGFX_BARRIER_TRANSFER_TO_SHADER);
        cmd_bind_compute(&cb, 1u);
        cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0u, &cp, sizeof(cp));
        cmd_dispatch(&cb, 1u, 1u, 1u);
        cmd_barrier(&cb, HGFX_BARRIER_COMPUTE_TO_DRAW);

        uint32_t cam_off = (frame & 1u) * 64u;
        OracleVoxelPush vpush = { id_vis, id_quad, id_cam, cam_off, { 0.3f, 0.7f, 0.65f }, 0.35f, id_pal, 1.0f };

        if (frame < 4u) {
            cmd_begin_render(&cb, HGFX_TEX_ID_SWAPCHAIN, HGFX_TEX_ID_NONE, id_d1x,
                             hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_STORE,
                                                    HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                             clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
            cmd_set_viewport_scissor(&cb, W, H);
            cmd_bind_graphics(&cb, 2u);
        } else {
            cmd_begin_render(&cb, id_c4x, HGFX_TEX_ID_SWAPCHAIN, id_d4x,
                             hgfx_pack_render_flags(HGFX_LOAD_CLEAR, HGFX_STORE_RESOLVE,
                                                    HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 4u),
                             clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
            cmd_set_viewport_scissor(&cb, W, H);
            cmd_bind_graphics(&cb, 3u);
        }
        cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
        cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
        cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
        cmd_end_render(&cb);

        /* Intra-frame reuse of the same indirect buffer + second LOAD_LOAD pass on swapchain */
        cmd_fill_zero(&cb, id_ind, 0u, 20u);
        cmd_barrier(&cb, HGFX_BARRIER_TRANSFER_TO_SHADER);
        cmd_bind_compute(&cb, 1u);
        cmd_push_const(&cb, HGFX_STAGE_COMPUTE, 0u, &cp, sizeof(cp));
        cmd_dispatch(&cb, 1u, 1u, 1u);
        cmd_barrier(&cb, HGFX_BARRIER_COMPUTE_TO_DRAW);

        cmd_begin_render(&cb, HGFX_TEX_ID_SWAPCHAIN, HGFX_TEX_ID_NONE, id_d1x,
                         hgfx_pack_render_flags(HGFX_LOAD_LOAD, HGFX_STORE_STORE,
                                                HGFX_LOAD_CLEAR, HGFX_STORE_DONT_CARE, 1u),
                         clear_col, 1.0f, (uint16_t)W, (uint16_t)H);
        cmd_set_viewport_scissor(&cb, W, H);
        cmd_bind_graphics(&cb, 2u);
        cmd_push_const(&cb, HGFX_STAGE_VERTEX | HGFX_STAGE_FRAGMENT, 0u, &vpush, sizeof(vpush));
        cmd_bind_index(&cb, id_idx, 0u, HGFX_INDEX_U16);
        cmd_draw_indexed_indirect(&cb, id_ind, 0u, 1u, 20u);
        cmd_end_render(&cb);

        cmd_u16(&cb, HGFX_OP_TIMESTAMP); cmd_u16(&cb, 8u); cmd_u32(&cb, 1u);

        assert(hgfx_frame_encode(ctx, cb.buf, cb.len) == HGFX_OK);
        assert(hgfx_frame_latch_and_submit(ctx, buf_cam, cam_off, vp, 16u) == HGFX_OK);
    }

    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    uint32_t val_errs = hgfx_internal_validation_error_count(ctx);
    printf("multi-frame Wayland swapchain + indirect draw validation_errors=%u\n", val_errs);

    cmd_free(&cb);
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
    hgfx_destroy_buffer(buf_pal);
    hgfx_destroy_buffer(buf_dev);
    hgfx_destroy_buffer(buf_copy);
    hgfx_destroy_pipeline(pso_cull);
    hgfx_destroy_pipeline(pso_1x);
    hgfx_destroy_pipeline(pso_4x);
    hgfx_destroy(ctx);

    char stop_byte = 1;
    assert(write(stop_pipe[1], &stop_byte, 1) == 1);
    assert(pthread_join(thread, NULL) == 0);
    wl_event_source_remove(stop_src);
    wl_display_destroy_clients(fix.display);
    wl_display_destroy(fix.display);
    close(stop_pipe[0]);
    close(stop_pipe[1]);

    assert(val_errs == 0u);
    puts("PASS: 8 frames in flight on Wayland swapchain + indirect draw with 0 Vulkan SyncVal errors");
    return 0;
}
