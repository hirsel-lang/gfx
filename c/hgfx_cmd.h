#ifndef HGFX_CMD_H
#define HGFX_CMD_H

#include <stdint.h>
#include "hgfx.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wire format for the single-loan Hirsel -> C command stream (`hgfx_frame_encode`).
 *
 * Every packet starts with a 4-byte little-endian header:
 *   uint16_t opcode;
 *   uint16_t byte_size;  // total bytes including header; always a multiple of 8, >= 8
 *
 * All multi-byte fields are little-endian.
 */

enum {
    HGFX_BARRIER_COMPUTE_TO_DRAW    = 1u << 0,
    HGFX_BARRIER_TRANSFER_TO_SHADER = 1u << 1,
    HGFX_BARRIER_RENDER_TO_TRANSFER = 1u << 2,
    HGFX_BARRIER_COMPUTE_TO_COMPUTE = 1u << 3,
    HGFX_BARRIER_RENDER_TO_SAMPLED  = 1u << 4,
};

enum {
    HGFX_LOAD_DONT_CARE  = 0u,
    HGFX_LOAD_LOAD       = 1u,
    HGFX_LOAD_CLEAR      = 2u,
    HGFX_STORE_DONT_CARE = 0u,
    HGFX_STORE_STORE     = 1u,
    HGFX_STORE_RESOLVE   = 2u, /* A5: resolve MSAA attachment into resolve_tex_id */
};

/* Pack load/store/sample flags for HGFX_OP_BEGIN_RENDER */
static inline uint32_t hgfx_pack_render_flags(
    uint32_t color_load, uint32_t color_store,
    uint32_t depth_load, uint32_t depth_store,
    uint32_t sample_count)
{
    return (color_load & 3u)
        | ((color_store & 3u) << 2)
        | ((depth_load & 3u) << 4)
        | ((depth_store & 3u) << 6)
        | ((sample_count & 0xFu) << 8);
}

enum {
    HGFX_DYN_VIEWPORT   = 1u << 0,
    HGFX_DYN_SCISSOR    = 1u << 1,
    HGFX_DYN_CULL_MODE  = 1u << 2,
    HGFX_DYN_DEPTH_BIAS = 1u << 3,
};

enum {
    HGFX_STAGE_COMPUTE  = 1u << 0,
    HGFX_STAGE_VERTEX   = 1u << 1,
    HGFX_STAGE_FRAGMENT = 1u << 2,
};

enum {
    HGFX_INDEX_U16 = 0u,
    HGFX_INDEX_U32 = 1u,
};

typedef struct HgfxCmdBarrier {
    uint32_t flags;
    uint32_t src_stage;
    uint32_t dst_stage;
    uint32_t src_access;
    uint32_t dst_access;
} HgfxCmdBarrier;

typedef struct HgfxCmdCopyBuffer {
    uint32_t src_buf_id;
    uint32_t dst_buf_id;
    uint64_t src_off;
    uint64_t dst_off;
    uint64_t size;
} HgfxCmdCopyBuffer;

typedef struct HgfxCmdFillZero {
    uint32_t dst_buf_id;
    uint64_t dst_off;
    uint64_t size;
} HgfxCmdFillZero;

typedef struct HgfxCmdBindPipeline {
    uint32_t pso_id;
} HgfxCmdBindPipeline;

typedef struct HgfxCmdPushConst {
    uint16_t stage_mask;
    uint8_t  offset;
    uint8_t  data_len;
    uint8_t  data[128];
} HgfxCmdPushConst;

typedef struct HgfxCmdDispatch {
    uint32_t group_x;
    uint32_t group_y;
    uint32_t group_z;
} HgfxCmdDispatch;

typedef struct HgfxCmdDispatchIndirect {
    uint32_t buf_id;
    uint64_t offset;
} HgfxCmdDispatchIndirect;

typedef struct HgfxCmdBeginRender {
    uint32_t color_tex_id;
    uint32_t resolve_tex_id;
    uint32_t depth_tex_id;
    uint32_t load_store_flags;
    float    clear_rgba[4];
    float    clear_depth;
    uint16_t render_w;
    uint16_t render_h;
} HgfxCmdBeginRender;

/* The wire format has one color attachment. Resolve discards its MSAA source. */
static inline uint32_t hgfx_stored_color_id(const HgfxCmdBeginRender *br) {
    uint32_t store = (br->load_store_flags >> 2) & 3u;
    if (store == HGFX_STORE_STORE) return br->color_tex_id;
    if (store == HGFX_STORE_RESOLVE) return br->resolve_tex_id;
    return HGFX_TEX_ID_NONE;
}

static inline int hgfx_color_can_publish(uint32_t usage_flags) {
    return (usage_flags & (HGFX_TEX_SAMPLED | HGFX_TEX_MEMORYLESS)) == HGFX_TEX_SAMPLED;
}

typedef struct HgfxCmdDynamicState {
    uint32_t state_mask;
    float    vp_x, vp_y, vp_w, vp_h;
    int32_t  sc_x, sc_y;
    uint32_t sc_w, sc_h;
    uint32_t cull_front_flags; /* bit0..1: cull(0=none,1=front,2=back), bit2: cw */
    float    depth_bias_const;
    float    min_depth, max_depth;
} HgfxCmdDynamicState;

typedef struct HgfxCmdBindIndex {
    uint32_t buf_id;
    uint64_t offset;
    uint32_t index_type;
} HgfxCmdBindIndex;

typedef struct HgfxCmdDrawIndexed {
    uint32_t index_count;
    uint32_t instance_count;
    uint32_t first_index;
    int32_t  vertex_offset;
    uint32_t first_instance;
} HgfxCmdDrawIndexed;

typedef struct HgfxCmdDrawIndexedIndirect {
    uint32_t buf_id;
    uint64_t offset;
    uint32_t draw_count;
    uint32_t stride;
} HgfxCmdDrawIndexedIndirect;

typedef struct HgfxCmdDrawIndexedIndirectCount {
    uint32_t draw_buf_id;
    uint64_t draw_offset;
    uint32_t count_buf_id;
    uint32_t max_draw_count;
    uint64_t count_offset;
    uint32_t stride;
} HgfxCmdDrawIndexedIndirectCount;

typedef struct HgfxCmdTimestamp {
    uint32_t query_slot;
} HgfxCmdTimestamp;

typedef struct HgfxCmdCopyTextureToBuffer {
    uint32_t src_tex_id;
    uint32_t dst_buf_id;
    uint32_t mip_layer; /* low16 = mip, high16 = layer */
    uint64_t dst_off;
    uint32_t width;
    uint32_t height;
} HgfxCmdCopyTextureToBuffer;

typedef struct HgfxCmdDrawSdfDecals {
    uint32_t pso_id;
    uint32_t decal_buf_id;
    uint32_t atlas_tex_id;
    uint32_t camera_ubo_id;
    uint32_t camera_ubo_off;
    uint32_t index_buf_id;
    uint32_t first_decal;
    uint32_t decal_count;
    float    depth_bias_const;
    float    depth_bias_slope;
    uint32_t sampler_id;
} HgfxCmdDrawSdfDecals;

typedef struct HgfxCmdDecoded {
    uint16_t opcode;
    uint16_t byte_size;
    union {
        HgfxCmdBarrier                  barrier;
        HgfxCmdCopyBuffer               copy_buffer;
        HgfxCmdFillZero                 fill_zero;
        HgfxCmdBindPipeline             bind_pipeline;
        HgfxCmdPushConst                push_const;
        HgfxCmdDispatch                 dispatch;
        HgfxCmdDispatchIndirect         dispatch_indirect;
        HgfxCmdBeginRender              begin_render;
        HgfxCmdDynamicState             dynamic_state;
        HgfxCmdBindIndex                bind_index;
        HgfxCmdDrawIndexed              draw_indexed;
        HgfxCmdDrawIndexedIndirect      draw_indexed_indirect;
        HgfxCmdDrawIndexedIndirectCount draw_indexed_indirect_count;
        HgfxCmdTimestamp                timestamp;
        HgfxCmdCopyTextureToBuffer      copy_texture_to_buffer;
        HgfxCmdDrawSdfDecals            draw_sdf_decals;
    } u;
} HgfxCmdDecoded;

typedef int32_t (*HgfxCmdVisitor)(void *user, const HgfxCmdDecoded *cmd);

/* Linear zero-allocation bounds-checked decoder shared by Vulkan, Metal, and tests. */
int32_t hgfx_cmd_decode(
    const uint8_t *cmd_bytes,
    uint64_t cmd_len,
    HgfxCmdVisitor visitor,
    void *user);

#ifdef __cplusplus
}
#endif

#endif /* HGFX_CMD_H */
