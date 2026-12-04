/* wasm32 entry for the shared command decoder (c/hgfx_cmd.c).
 *
 * The browser host (web/hgfx_webgpu.js) copies a frame's command bytes to
 * hgfx_cmd_buffer() and calls hgfx_cmd_run(len). The shared decoder checks
 * every packet exactly as the native backends do, and this visitor calls one
 * import per opcode with scalar arguments. A nonzero import result stops
 * decoding and is returned, as a native visitor's error is. 64-bit offsets
 * and sizes pass as f64: values up to 2^53 are exact, and larger ones stay
 * larger than any WebGPU buffer, so the host's range checks still refuse them.
 */
#include "hgfx_cmd.h"

#define HGFX_IMPORT(name) __attribute__((import_module("hgfx"), import_name(#name)))

HGFX_IMPORT(barrier) int32_t js_barrier(uint32_t flags);
HGFX_IMPORT(copy_buffer) int32_t js_copy_buffer(uint32_t src, uint32_t dst, double src_off,
                                                double dst_off, double size);
HGFX_IMPORT(fill_zero) int32_t js_fill_zero(uint32_t dst, double off, double size);
HGFX_IMPORT(bind_compute) int32_t js_bind_compute(uint32_t pso);
HGFX_IMPORT(bind_graphics) int32_t js_bind_graphics(uint32_t pso);
HGFX_IMPORT(push_const) int32_t js_push_const(uint32_t stage_mask, uint32_t offset, uint32_t len,
                                              const uint8_t *data);
HGFX_IMPORT(dispatch) int32_t js_dispatch(uint32_t x, uint32_t y, uint32_t z);
HGFX_IMPORT(dispatch_indirect) int32_t js_dispatch_indirect(uint32_t buf, double off);
HGFX_IMPORT(begin_render) int32_t js_begin_render(uint32_t color, uint32_t resolve, uint32_t depth,
                                                  uint32_t flags, float r, float g, float b,
                                                  float a, float clear_depth, uint32_t w,
                                                  uint32_t h);
HGFX_IMPORT(dynamic_state) int32_t js_dynamic_state(uint32_t mask, float vp_x, float vp_y,
                                                    float vp_w, float vp_h, int32_t sc_x,
                                                    int32_t sc_y, uint32_t sc_w, uint32_t sc_h,
                                                    uint32_t cull_front, float depth_bias,
                                                    float min_depth, float max_depth);
HGFX_IMPORT(bind_index) int32_t js_bind_index(uint32_t buf, double off, uint32_t type);
HGFX_IMPORT(draw_indexed) int32_t js_draw_indexed(uint32_t count, uint32_t instances,
                                                  uint32_t first, int32_t vertex_offset,
                                                  uint32_t first_instance);
HGFX_IMPORT(draw_indexed_indirect) int32_t js_draw_indexed_indirect(uint32_t buf, double off,
                                                                    uint32_t count,
                                                                    uint32_t stride);
HGFX_IMPORT(draw_indexed_indirect_count) int32_t js_draw_indexed_indirect_count(
    uint32_t draw_buf, double draw_off, uint32_t count_buf, uint32_t max_count, double count_off,
    uint32_t stride);
HGFX_IMPORT(end_render) int32_t js_end_render(void);
HGFX_IMPORT(timestamp) int32_t js_timestamp(uint32_t slot);
HGFX_IMPORT(copy_texture_to_buffer) int32_t js_copy_texture_to_buffer(uint32_t tex, uint32_t buf,
                                                                      uint32_t mip_layer,
                                                                      double off, uint32_t w,
                                                                      uint32_t h);
HGFX_IMPORT(draw_sdf_decals) int32_t js_draw_sdf_decals(uint32_t pso, uint32_t decals,
                                                        uint32_t atlas, uint32_t camera,
                                                        uint32_t camera_off, uint32_t index,
                                                        uint32_t first, uint32_t count,
                                                        float bias_const, float bias_slope,
                                                        uint32_t sampler);

static int32_t visit(void *user, const HgfxCmdDecoded *c) {
    (void)user;
    switch (c->opcode) {
    case HGFX_OP_BARRIER: return js_barrier(c->u.barrier.flags);
    case HGFX_OP_COPY_BUFFER: {
        const HgfxCmdCopyBuffer *p = &c->u.copy_buffer;
        return js_copy_buffer(p->src_buf_id, p->dst_buf_id, (double)p->src_off,
                              (double)p->dst_off, (double)p->size);
    }
    case HGFX_OP_FILL_ZERO:
        return js_fill_zero(c->u.fill_zero.dst_buf_id, (double)c->u.fill_zero.dst_off,
                            (double)c->u.fill_zero.size);
    case HGFX_OP_BIND_COMPUTE: return js_bind_compute(c->u.bind_pipeline.pso_id);
    case HGFX_OP_BIND_GRAPHICS: return js_bind_graphics(c->u.bind_pipeline.pso_id);
    case HGFX_OP_PUSH_CONST:
        return js_push_const(c->u.push_const.stage_mask, c->u.push_const.offset,
                             c->u.push_const.data_len, c->u.push_const.data);
    case HGFX_OP_DISPATCH:
        return js_dispatch(c->u.dispatch.group_x, c->u.dispatch.group_y, c->u.dispatch.group_z);
    case HGFX_OP_DISPATCH_INDIRECT:
        return js_dispatch_indirect(c->u.dispatch_indirect.buf_id,
                                    (double)c->u.dispatch_indirect.offset);
    case HGFX_OP_BEGIN_RENDER: {
        const HgfxCmdBeginRender *p = &c->u.begin_render;
        return js_begin_render(p->color_tex_id, p->resolve_tex_id, p->depth_tex_id,
                               p->load_store_flags, p->clear_rgba[0], p->clear_rgba[1],
                               p->clear_rgba[2], p->clear_rgba[3], p->clear_depth, p->render_w,
                               p->render_h);
    }
    case HGFX_OP_SET_DYNAMIC_STATE: {
        const HgfxCmdDynamicState *p = &c->u.dynamic_state;
        return js_dynamic_state(p->state_mask, p->vp_x, p->vp_y, p->vp_w, p->vp_h, p->sc_x,
                                p->sc_y, p->sc_w, p->sc_h, p->cull_front_flags,
                                p->depth_bias_const, p->min_depth, p->max_depth);
    }
    case HGFX_OP_BIND_INDEX:
        return js_bind_index(c->u.bind_index.buf_id, (double)c->u.bind_index.offset,
                             c->u.bind_index.index_type);
    case HGFX_OP_DRAW_INDEXED: {
        const HgfxCmdDrawIndexed *p = &c->u.draw_indexed;
        return js_draw_indexed(p->index_count, p->instance_count, p->first_index,
                               p->vertex_offset, p->first_instance);
    }
    case HGFX_OP_DRAW_INDEXED_INDIRECT: {
        const HgfxCmdDrawIndexedIndirect *p = &c->u.draw_indexed_indirect;
        return js_draw_indexed_indirect(p->buf_id, (double)p->offset, p->draw_count, p->stride);
    }
    case HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT: {
        const HgfxCmdDrawIndexedIndirectCount *p = &c->u.draw_indexed_indirect_count;
        return js_draw_indexed_indirect_count(p->draw_buf_id, (double)p->draw_offset,
                                              p->count_buf_id, p->max_draw_count,
                                              (double)p->count_offset, p->stride);
    }
    case HGFX_OP_END_RENDER: return js_end_render();
    case HGFX_OP_TIMESTAMP: return js_timestamp(c->u.timestamp.query_slot);
    case HGFX_OP_COPY_TEXTURE_TO_BUFFER: {
        const HgfxCmdCopyTextureToBuffer *p = &c->u.copy_texture_to_buffer;
        return js_copy_texture_to_buffer(p->src_tex_id, p->dst_buf_id, p->mip_layer,
                                         (double)p->dst_off, p->width, p->height);
    }
    case HGFX_OP_DRAW_SDF_DECALS: {
        const HgfxCmdDrawSdfDecals *p = &c->u.draw_sdf_decals;
        return js_draw_sdf_decals(p->pso_id, p->decal_buf_id, p->atlas_tex_id, p->camera_ubo_id,
                                  p->camera_ubo_off, p->index_buf_id, p->first_decal,
                                  p->decal_count, p->depth_bias_const, p->depth_bias_slope,
                                  p->sampler_id);
    }
    default: return HGFX_ERR_INVALID_CMD;
    }
}

extern unsigned char __heap_base;

/* Command bytes start at the first page boundary after the static data. The
 * host grows linear memory to fit a frame before writing. */
__attribute__((export_name("hgfx_cmd_buffer")))
uint8_t *hgfx_cmd_buffer(void) {
    uintptr_t base = (uintptr_t)&__heap_base;
    return (uint8_t *)((base + 65535u) & ~(uintptr_t)65535u);
}

__attribute__((export_name("hgfx_cmd_run")))
int32_t hgfx_cmd_run(uint32_t len) {
    return hgfx_cmd_decode(hgfx_cmd_buffer(), len, visit, 0);
}
