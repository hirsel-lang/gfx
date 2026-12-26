#include "hgfx_cmd.h"
#include <string.h>

static inline uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

static inline int32_t rd_i32(const uint8_t *p) {
    uint32_t v = rd_u32(p);
    int32_t out;
    memcpy(&out, &v, sizeof(out));
    return out;
}

static inline uint64_t rd_u64(const uint8_t *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

static inline float rd_f32(const uint8_t *p) {
    uint32_t v = rd_u32(p);
    float out;
    memcpy(&out, &v, sizeof(out));
    return out;
}

int32_t hgfx_cmd_decode(
    const uint8_t *cmd_bytes,
    uint64_t cmd_len,
    HgfxCmdVisitor visitor,
    void *user)
{
    if (cmd_len == 0) {
        return HGFX_OK;
    }
    if (cmd_bytes == NULL || visitor == NULL) {
        return HGFX_ERR_INVALID_CMD;
    }
    if ((cmd_len & 7u) != 0) {
        return HGFX_ERR_INVALID_CMD;
    }

    uint64_t pos = 0;
    while (pos < cmd_len) {
        if (cmd_len - pos < 8u) {
            return HGFX_ERR_INVALID_CMD;
        }
        const uint8_t *p = cmd_bytes + pos;
        uint16_t op = rd_u16(p);
        uint16_t sz = rd_u16(p + 2);
        if (sz < 8u || (sz & 7u) != 0 || (uint64_t)sz > cmd_len - pos) {
            return HGFX_ERR_INVALID_CMD;
        }

        HgfxCmdDecoded cmd;
        cmd.opcode = op;
        cmd.byte_size = sz;

        switch (op) {
        case HGFX_OP_BARRIER:
            if (sz != 24u) return HGFX_ERR_INVALID_CMD;
            cmd.u.barrier.flags      = rd_u32(p + 4);
            cmd.u.barrier.src_stage  = rd_u32(p + 8);
            cmd.u.barrier.dst_stage  = rd_u32(p + 12);
            cmd.u.barrier.src_access = rd_u32(p + 16);
            cmd.u.barrier.dst_access = rd_u32(p + 20);
            break;

        case HGFX_OP_COPY_BUFFER:
            if (sz != 40u) return HGFX_ERR_INVALID_CMD;
            cmd.u.copy_buffer.src_buf_id = rd_u32(p + 4);
            cmd.u.copy_buffer.dst_buf_id = rd_u32(p + 8);
            cmd.u.copy_buffer.src_off    = rd_u64(p + 16);
            cmd.u.copy_buffer.dst_off    = rd_u64(p + 24);
            cmd.u.copy_buffer.size       = rd_u64(p + 32);
            break;

        case HGFX_OP_FILL_ZERO:
            if (sz != 24u) return HGFX_ERR_INVALID_CMD;
            cmd.u.fill_zero.dst_buf_id = rd_u32(p + 4);
            cmd.u.fill_zero.dst_off    = rd_u64(p + 8);
            cmd.u.fill_zero.size       = rd_u64(p + 16);
            break;

        case HGFX_OP_BIND_COMPUTE:
        case HGFX_OP_BIND_GRAPHICS:
            if (sz != 8u) return HGFX_ERR_INVALID_CMD;
            cmd.u.bind_pipeline.pso_id = rd_u32(p + 4);
            break;

        case HGFX_OP_PUSH_CONST: {
            uint16_t stage_mask = rd_u16(p + 4);
            uint8_t  offset     = p[6];
            uint8_t  data_len   = p[7];
            uint16_t expected   = (uint16_t)(8u + ((uint16_t)(data_len + 7u) & (uint16_t)~7u));
            if (data_len > 128u || (uint32_t)offset + (uint32_t)data_len > 128u || sz != expected) {
                return HGFX_ERR_INVALID_CMD;
            }
            cmd.u.push_const.stage_mask = stage_mask;
            cmd.u.push_const.offset     = offset;
            cmd.u.push_const.data_len   = data_len;
            if (data_len > 0) {
                memcpy(cmd.u.push_const.data, p + 8, data_len);
            }
            memset(cmd.u.push_const.data + data_len, 0, sizeof(cmd.u.push_const.data) - data_len);
            break;
        }

        case HGFX_OP_DISPATCH:
            if (sz != 16u) return HGFX_ERR_INVALID_CMD;
            cmd.u.dispatch.group_x = rd_u32(p + 4);
            cmd.u.dispatch.group_y = rd_u32(p + 8);
            cmd.u.dispatch.group_z = rd_u32(p + 12);
            break;

        case HGFX_OP_DISPATCH_INDIRECT:
            if (sz != 16u) return HGFX_ERR_INVALID_CMD;
            cmd.u.dispatch_indirect.buf_id = rd_u32(p + 4);
            cmd.u.dispatch_indirect.offset = rd_u64(p + 8);
            break;

        case HGFX_OP_BEGIN_RENDER:
            if (sz != 48u) return HGFX_ERR_INVALID_CMD;
            cmd.u.begin_render.color_tex_id     = rd_u32(p + 4);
            cmd.u.begin_render.resolve_tex_id   = rd_u32(p + 8);
            cmd.u.begin_render.depth_tex_id     = rd_u32(p + 12);
            cmd.u.begin_render.load_store_flags = rd_u32(p + 16);
            cmd.u.begin_render.clear_rgba[0]    = rd_f32(p + 20);
            cmd.u.begin_render.clear_rgba[1]    = rd_f32(p + 24);
            cmd.u.begin_render.clear_rgba[2]    = rd_f32(p + 28);
            cmd.u.begin_render.clear_rgba[3]    = rd_f32(p + 32);
            cmd.u.begin_render.clear_depth      = rd_f32(p + 36);
            cmd.u.begin_render.render_w         = rd_u16(p + 40);
            cmd.u.begin_render.render_h         = rd_u16(p + 42);
            break;

        case HGFX_OP_SET_DYNAMIC_STATE:
            if (sz != 48u && sz != 56u) return HGFX_ERR_INVALID_CMD;
            cmd.u.dynamic_state.state_mask       = rd_u32(p + 4);
            cmd.u.dynamic_state.vp_x             = rd_f32(p + 8);
            cmd.u.dynamic_state.vp_y             = rd_f32(p + 12);
            cmd.u.dynamic_state.vp_w             = rd_f32(p + 16);
            cmd.u.dynamic_state.vp_h             = rd_f32(p + 20);
            cmd.u.dynamic_state.sc_x             = rd_i32(p + 24);
            cmd.u.dynamic_state.sc_y             = rd_i32(p + 28);
            cmd.u.dynamic_state.sc_w             = rd_u32(p + 32);
            cmd.u.dynamic_state.sc_h             = rd_u32(p + 36);
            cmd.u.dynamic_state.cull_front_flags = rd_u32(p + 40);
            cmd.u.dynamic_state.depth_bias_const = rd_f32(p + 44);
            cmd.u.dynamic_state.min_depth        = 0.0f;
            cmd.u.dynamic_state.max_depth        = 1.0f;
            if (sz == 56u) {
                float min_depth = rd_f32(p + 48);
                float max_depth = rd_f32(p + 52);
                /* These ordered comparisons also reject both NaNs and infinities. */
                if (!(cmd.u.dynamic_state.state_mask & HGFX_DYN_VIEWPORT) ||
                    !(0.0f <= min_depth && min_depth <= max_depth && max_depth <= 1.0f)) {
                    return HGFX_ERR_INVALID_CMD;
                }
                cmd.u.dynamic_state.min_depth = min_depth;
                cmd.u.dynamic_state.max_depth = max_depth;
            }
            break;

        case HGFX_OP_BIND_INDEX:
            if (sz != 24u) return HGFX_ERR_INVALID_CMD;
            cmd.u.bind_index.buf_id     = rd_u32(p + 4);
            cmd.u.bind_index.offset     = rd_u64(p + 8);
            cmd.u.bind_index.index_type = rd_u32(p + 16);
            if (cmd.u.bind_index.index_type > HGFX_INDEX_U32) {
                return HGFX_ERR_INVALID_CMD;
            }
            break;

        case HGFX_OP_DRAW_INDEXED:
            if (sz != 24u) return HGFX_ERR_INVALID_CMD;
            cmd.u.draw_indexed.index_count    = rd_u32(p + 4);
            cmd.u.draw_indexed.instance_count = rd_u32(p + 8);
            cmd.u.draw_indexed.first_index    = rd_u32(p + 12);
            cmd.u.draw_indexed.vertex_offset  = rd_i32(p + 16);
            cmd.u.draw_indexed.first_instance = rd_u32(p + 20);
            break;

        case HGFX_OP_DRAW_INDEXED_INDIRECT:
            if (sz != 24u) return HGFX_ERR_INVALID_CMD;
            cmd.u.draw_indexed_indirect.buf_id     = rd_u32(p + 4);
            cmd.u.draw_indexed_indirect.offset     = rd_u64(p + 8);
            cmd.u.draw_indexed_indirect.draw_count = rd_u32(p + 16);
            cmd.u.draw_indexed_indirect.stride     = rd_u32(p + 20);
            break;

        case HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT:
            if (sz != 40u) return HGFX_ERR_INVALID_CMD;
            cmd.u.draw_indexed_indirect_count.draw_buf_id    = rd_u32(p + 4);
            cmd.u.draw_indexed_indirect_count.draw_offset    = rd_u64(p + 8);
            cmd.u.draw_indexed_indirect_count.count_buf_id   = rd_u32(p + 16);
            cmd.u.draw_indexed_indirect_count.max_draw_count = rd_u32(p + 20);
            cmd.u.draw_indexed_indirect_count.count_offset   = rd_u64(p + 24);
            cmd.u.draw_indexed_indirect_count.stride         = rd_u32(p + 32);
            break;

        case HGFX_OP_END_RENDER:
            if (sz != 8u) return HGFX_ERR_INVALID_CMD;
            break;

        case HGFX_OP_TIMESTAMP:
            if (sz != 8u) return HGFX_ERR_INVALID_CMD;
            cmd.u.timestamp.query_slot = rd_u32(p + 4);
            break;

        case HGFX_OP_COPY_TEXTURE_TO_BUFFER:
            if (sz != 32u) return HGFX_ERR_INVALID_CMD;
            cmd.u.copy_texture_to_buffer.src_tex_id = rd_u32(p + 4);
            cmd.u.copy_texture_to_buffer.dst_buf_id = rd_u32(p + 8);
            cmd.u.copy_texture_to_buffer.mip_layer  = rd_u32(p + 12);
            cmd.u.copy_texture_to_buffer.dst_off    = rd_u64(p + 16);
            cmd.u.copy_texture_to_buffer.width      = rd_u32(p + 24);
            cmd.u.copy_texture_to_buffer.height     = rd_u32(p + 28);
            break;

        case HGFX_OP_DRAW_SDF_DECALS:
            if (sz != 48u) return HGFX_ERR_INVALID_CMD;
            cmd.u.draw_sdf_decals.pso_id           = rd_u32(p + 4);
            cmd.u.draw_sdf_decals.decal_buf_id     = rd_u32(p + 8);
            cmd.u.draw_sdf_decals.atlas_tex_id     = rd_u32(p + 12);
            cmd.u.draw_sdf_decals.camera_ubo_id    = rd_u32(p + 16);
            cmd.u.draw_sdf_decals.camera_ubo_off   = rd_u32(p + 20);
            cmd.u.draw_sdf_decals.index_buf_id     = rd_u32(p + 24);
            cmd.u.draw_sdf_decals.first_decal      = rd_u32(p + 28);
            cmd.u.draw_sdf_decals.decal_count      = rd_u32(p + 32);
            cmd.u.draw_sdf_decals.depth_bias_const = rd_f32(p + 36);
            cmd.u.draw_sdf_decals.depth_bias_slope = rd_f32(p + 40);
            cmd.u.draw_sdf_decals.sampler_id       = rd_u32(p + 44);
            break;

        default:
            return HGFX_ERR_INVALID_CMD;
        }

        int32_t rc = visitor(user, &cmd);
        if (rc != HGFX_OK) {
            return rc;
        }
        pos += sz;
    }

    return HGFX_OK;
}
