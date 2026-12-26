/*
 * Cross-language command-stream law: the Hirsel encoder (tools/cmd_stream.hirsel, written to a
 * file by tools/cmd-stream.sh) and the C decoder (c/hgfx_cmd.c) agree on every field of every
 * opcode. The expected values are the ones tools/cmd_stream.hirsel places by hand; each is
 * distinct and non-zero, and every u64 has a non-zero high word, so a field read at another
 * field's offset, or a u64 read across padding, cannot match. docs/layouts.md is the layout.
 *
 *   tools/cmd-stream.sh HIRSEL build/hirsel_cmd.bin
 *   cc -std=c11 -Ic tests/c/test_cmd_stream.c c/hgfx_cmd.c -o build/test_cmd_stream
 *   build/test_cmd_stream build/hirsel_cmd.bin
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx_cmd.h"

static int g_failures = 0;
static int g_index = 0;

#define EXPECT(cond)                                                                    \
    do {                                                                                \
        if (!(cond)) {                                                                  \
            fprintf(stderr, "packet %d (opcode %u): %s\n", g_index, cmd->opcode, #cond); \
            g_failures++;                                                               \
        }                                                                               \
    } while (0)

static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float rd_f32(const uint8_t *p) {
    uint32_t v = rd_u32(p);
    float f;
    memcpy(&f, &v, sizeof(f));
    return f;
}

static int32_t check_packet(void *user, const HgfxCmdDecoded *cmd) {
    (void)user;
    switch (g_index) {
    case 0:
        EXPECT(cmd->opcode == HGFX_OP_BARRIER && cmd->byte_size == 24u);
        EXPECT(cmd->u.barrier.flags == (HGFX_BARRIER_COMPUTE_TO_DRAW | HGFX_BARRIER_RENDER_TO_SAMPLED));
        EXPECT(cmd->u.barrier.src_stage == 0x101u);
        EXPECT(cmd->u.barrier.dst_stage == 0x102u);
        EXPECT(cmd->u.barrier.src_access == 0x103u);
        EXPECT(cmd->u.barrier.dst_access == 0x104u);
        break;
    case 1:
        EXPECT(cmd->opcode == HGFX_OP_COPY_BUFFER && cmd->byte_size == 40u);
        EXPECT(cmd->u.copy_buffer.src_buf_id == 0x201u);
        EXPECT(cmd->u.copy_buffer.dst_buf_id == 0x202u);
        EXPECT(cmd->u.copy_buffer.src_off == 0x100000203ull);
        EXPECT(cmd->u.copy_buffer.dst_off == 0x200000204ull);
        EXPECT(cmd->u.copy_buffer.size == 0x300000205ull);
        break;
    case 2:
        EXPECT(cmd->opcode == HGFX_OP_FILL_ZERO && cmd->byte_size == 24u);
        EXPECT(cmd->u.fill_zero.dst_buf_id == 0x301u);
        EXPECT(cmd->u.fill_zero.dst_off == 0x400000302ull);
        EXPECT(cmd->u.fill_zero.size == 0x500000303ull);
        break;
    case 3:
        EXPECT(cmd->opcode == HGFX_OP_BIND_COMPUTE && cmd->byte_size == 8u);
        EXPECT(cmd->u.bind_pipeline.pso_id == 0x401u);
        break;
    case 4:
        EXPECT(cmd->opcode == HGFX_OP_PUSH_CONST && cmd->byte_size == 16u);
        EXPECT(cmd->u.push_const.stage_mask == (HGFX_STAGE_COMPUTE | HGFX_STAGE_FRAGMENT));
        EXPECT(cmd->u.push_const.offset == 12u);
        EXPECT(cmd->u.push_const.data_len == 5u);
        EXPECT(cmd->u.push_const.data[0] == 0x51u && cmd->u.push_const.data[1] == 0x52u &&
               cmd->u.push_const.data[2] == 0x53u && cmd->u.push_const.data[3] == 0x54u &&
               cmd->u.push_const.data[4] == 0x55u);
        break;
    case 5:
        EXPECT(cmd->opcode == HGFX_OP_DISPATCH && cmd->byte_size == 16u);
        EXPECT(cmd->u.dispatch.group_x == 0x601u);
        EXPECT(cmd->u.dispatch.group_y == 0x602u);
        EXPECT(cmd->u.dispatch.group_z == 0x603u);
        break;
    case 6:
        EXPECT(cmd->opcode == HGFX_OP_DISPATCH_INDIRECT && cmd->byte_size == 16u);
        EXPECT(cmd->u.dispatch_indirect.buf_id == 0x701u);
        EXPECT(cmd->u.dispatch_indirect.offset == 0x600000702ull);
        break;
    case 7:
        EXPECT(cmd->opcode == HGFX_OP_BEGIN_RENDER && cmd->byte_size == 48u);
        EXPECT(cmd->u.begin_render.color_tex_id == 0x801u);
        EXPECT(cmd->u.begin_render.resolve_tex_id == 0x802u);
        EXPECT(cmd->u.begin_render.depth_tex_id == 0x803u);
        /* color CLEAR(2) | color RESOLVE(2)<<2 | depth LOAD(1)<<4 | depth STORE(1)<<6 | 4<<8 */
        EXPECT(cmd->u.begin_render.load_store_flags == 0x45Au);
        EXPECT(cmd->u.begin_render.clear_rgba[0] == 0.25f);
        EXPECT(cmd->u.begin_render.clear_rgba[1] == 0.5f);
        EXPECT(cmd->u.begin_render.clear_rgba[2] == 0.75f);
        EXPECT(cmd->u.begin_render.clear_rgba[3] == 0.125f);
        EXPECT(cmd->u.begin_render.clear_depth == 0.0625f);
        EXPECT(cmd->u.begin_render.render_w == 1281u);
        EXPECT(cmd->u.begin_render.render_h == 719u);
        break;
    case 8:
        EXPECT(cmd->opcode == HGFX_OP_SET_DYNAMIC_STATE && cmd->byte_size == 48u);
        EXPECT(cmd->u.dynamic_state.state_mask == 15u);
        EXPECT(cmd->u.dynamic_state.vp_x == 1.5f);
        EXPECT(cmd->u.dynamic_state.vp_y == 2.5f);
        EXPECT(cmd->u.dynamic_state.vp_w == 1280.5f);
        EXPECT(cmd->u.dynamic_state.vp_h == 720.5f);
        EXPECT(cmd->u.dynamic_state.sc_x == -11);
        EXPECT(cmd->u.dynamic_state.sc_y == -21);
        EXPECT(cmd->u.dynamic_state.sc_w == 641u);
        EXPECT(cmd->u.dynamic_state.sc_h == 361u);
        EXPECT(cmd->u.dynamic_state.cull_front_flags == 6u);
        EXPECT(cmd->u.dynamic_state.depth_bias_const == -0.75f);
        EXPECT(cmd->u.dynamic_state.min_depth == 0.0f && cmd->u.dynamic_state.max_depth == 1.0f);
        break;
    case 9:
        EXPECT(cmd->opcode == HGFX_OP_BIND_GRAPHICS && cmd->byte_size == 8u);
        EXPECT(cmd->u.bind_pipeline.pso_id == 0xA01u);
        break;
    case 10:
        EXPECT(cmd->opcode == HGFX_OP_BIND_INDEX && cmd->byte_size == 24u);
        EXPECT(cmd->u.bind_index.buf_id == 0xB01u);
        EXPECT(cmd->u.bind_index.offset == 0x700000B02ull);
        EXPECT(cmd->u.bind_index.index_type == HGFX_INDEX_U32);
        break;
    case 11:
        EXPECT(cmd->opcode == HGFX_OP_DRAW_INDEXED && cmd->byte_size == 24u);
        EXPECT(cmd->u.draw_indexed.index_count == 0xC01u);
        EXPECT(cmd->u.draw_indexed.instance_count == 0xC02u);
        EXPECT(cmd->u.draw_indexed.first_index == 0xC03u);
        EXPECT(cmd->u.draw_indexed.vertex_offset == -0xC04);
        EXPECT(cmd->u.draw_indexed.first_instance == 0xC05u);
        break;
    case 12:
        EXPECT(cmd->opcode == HGFX_OP_DRAW_INDEXED_INDIRECT && cmd->byte_size == 24u);
        EXPECT(cmd->u.draw_indexed_indirect.buf_id == 0xD01u);
        EXPECT(cmd->u.draw_indexed_indirect.offset == 0x800000D02ull);
        EXPECT(cmd->u.draw_indexed_indirect.draw_count == 0xD03u);
        EXPECT(cmd->u.draw_indexed_indirect.stride == 0xD04u);
        break;
    case 13:
        EXPECT(cmd->opcode == HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT && cmd->byte_size == 40u);
        EXPECT(cmd->u.draw_indexed_indirect_count.draw_buf_id == 0xE01u);
        EXPECT(cmd->u.draw_indexed_indirect_count.draw_offset == 0x900000E02ull);
        EXPECT(cmd->u.draw_indexed_indirect_count.count_buf_id == 0xE03u);
        EXPECT(cmd->u.draw_indexed_indirect_count.max_draw_count == 0xE04u);
        EXPECT(cmd->u.draw_indexed_indirect_count.count_offset == 0xA00000E05ull);
        EXPECT(cmd->u.draw_indexed_indirect_count.stride == 0xE06u);
        break;
    case 14:
        EXPECT(cmd->opcode == HGFX_OP_END_RENDER && cmd->byte_size == 8u);
        break;
    case 15:
        EXPECT(cmd->opcode == HGFX_OP_TIMESTAMP && cmd->byte_size == 8u);
        EXPECT(cmd->u.timestamp.query_slot == 0x1001u);
        break;
    case 16:
        EXPECT(cmd->opcode == HGFX_OP_COPY_TEXTURE_TO_BUFFER && cmd->byte_size == 32u);
        EXPECT(cmd->u.copy_texture_to_buffer.src_tex_id == 0x1101u);
        EXPECT(cmd->u.copy_texture_to_buffer.dst_buf_id == 0x1102u);
        EXPECT(cmd->u.copy_texture_to_buffer.mip_layer == 0x1103u);
        EXPECT(cmd->u.copy_texture_to_buffer.dst_off == 0xB00001104ull);
        EXPECT(cmd->u.copy_texture_to_buffer.width == 0x1105u);
        EXPECT(cmd->u.copy_texture_to_buffer.height == 0x1106u);
        break;
    case 17:
        EXPECT(cmd->opcode == HGFX_OP_DRAW_SDF_DECALS && cmd->byte_size == 48u);
        EXPECT(cmd->u.draw_sdf_decals.pso_id == 0x1201u);
        EXPECT(cmd->u.draw_sdf_decals.decal_buf_id == 0x1202u);
        EXPECT(cmd->u.draw_sdf_decals.atlas_tex_id == 0x1203u);
        EXPECT(cmd->u.draw_sdf_decals.camera_ubo_id == 0x1204u);
        EXPECT(cmd->u.draw_sdf_decals.camera_ubo_off == 0x1205u);
        EXPECT(cmd->u.draw_sdf_decals.index_buf_id == 0x1206u);
        EXPECT(cmd->u.draw_sdf_decals.first_decal == 0x1207u);
        EXPECT(cmd->u.draw_sdf_decals.decal_count == 0x1208u);
        EXPECT(cmd->u.draw_sdf_decals.depth_bias_const == 2.25f);
        EXPECT(cmd->u.draw_sdf_decals.depth_bias_slope == -1.25f);
        EXPECT(cmd->u.draw_sdf_decals.sampler_id == 0x1209u);
        break;
    case 18:
        EXPECT(cmd->opcode == HGFX_OP_BIND_GRAPHICS && cmd->byte_size == 8u);
        EXPECT(cmd->u.bind_pipeline.pso_id == 0x1301u);
        break;
    case 19: {
        /* MeshPush, docs/layouts.md#mesh: four u32 ids, then sun xyz and ambient as f32. */
        EXPECT(cmd->opcode == HGFX_OP_PUSH_CONST && cmd->byte_size == 40u);
        EXPECT(cmd->u.push_const.stage_mask == HGFX_STAGE_VERTEX);
        EXPECT(cmd->u.push_const.offset == 0u);
        EXPECT(cmd->u.push_const.data_len == 32u);
        const uint8_t *d = cmd->u.push_const.data;
        EXPECT(rd_u32(d + 0) == 0x1302u);
        EXPECT(rd_u32(d + 4) == 0x1303u);
        EXPECT(rd_u32(d + 8) == 0x1304u);
        EXPECT(rd_u32(d + 12) == 0x1305u);
        EXPECT(rd_f32(d + 16) == 0.5f);
        EXPECT(rd_f32(d + 20) == -2.0f);
        EXPECT(rd_f32(d + 24) == 0.25f);
        EXPECT(rd_f32(d + 28) == 0.375f);
        break;
    }
    case 20:
        EXPECT(cmd->opcode == HGFX_OP_BIND_INDEX && cmd->byte_size == 24u);
        EXPECT(cmd->u.bind_index.buf_id == 0x1306u);
        EXPECT(cmd->u.bind_index.offset == 0xC00001307ull);
        EXPECT(cmd->u.bind_index.index_type == HGFX_INDEX_U16);
        break;
    case 21:
        EXPECT(cmd->opcode == HGFX_OP_DRAW_INDEXED && cmd->byte_size == 24u);
        EXPECT(cmd->u.draw_indexed.index_count == 0x1308u);
        EXPECT(cmd->u.draw_indexed.instance_count == 0x1309u);
        EXPECT(cmd->u.draw_indexed.first_index == 0u);
        EXPECT(cmd->u.draw_indexed.vertex_offset == 0);
        EXPECT(cmd->u.draw_indexed.first_instance == 0x130Au);
        break;
    case 22:
        EXPECT(cmd->opcode == HGFX_OP_SET_DYNAMIC_STATE && cmd->byte_size == 56u);
        EXPECT(cmd->u.dynamic_state.state_mask == (HGFX_DYN_VIEWPORT | HGFX_DYN_SCISSOR));
        EXPECT(cmd->u.dynamic_state.vp_x == 2.0f && cmd->u.dynamic_state.vp_y == 4.0f);
        EXPECT(cmd->u.dynamic_state.vp_w == 64.0f && cmd->u.dynamic_state.vp_h == 32.0f);
        EXPECT(cmd->u.dynamic_state.sc_x == 3 && cmd->u.dynamic_state.sc_y == 5);
        EXPECT(cmd->u.dynamic_state.sc_w == 61u && cmd->u.dynamic_state.sc_h == 27u);
        EXPECT(cmd->u.dynamic_state.cull_front_flags == 0u);
        EXPECT(cmd->u.dynamic_state.depth_bias_const == 0.0f);
        EXPECT(cmd->u.dynamic_state.min_depth == 0.25f && cmd->u.dynamic_state.max_depth == 0.75f);
        break;
    default:
        EXPECT(!"unexpected extra packet");
        break;
    }
    if (cmd->opcode == HGFX_OP_PUSH_CONST) {
        for (size_t i = cmd->u.push_const.data_len; i < sizeof(cmd->u.push_const.data); ++i) {
            EXPECT(cmd->u.push_const.data[i] == 0);
        }
    }
    g_index++;
    return HGFX_OK;
}

typedef struct DepthPacketResult {
    unsigned count;
    float min_depth, max_depth;
} DepthPacketResult;

static int32_t capture_dynamic_state(void *user, const HgfxCmdDecoded *cmd) {
    DepthPacketResult *result = user;
    if (cmd->opcode != HGFX_OP_SET_DYNAMIC_STATE) return HGFX_ERR_INVALID_CMD;
    ++result->count;
    result->min_depth = cmd->u.dynamic_state.min_depth;
    result->max_depth = cmd->u.dynamic_state.max_depth;
    return HGFX_OK;
}

static void test_viewport_depth_packets(void) {
    const struct {
        uint8_t size, mask;
        uint32_t min_bits, max_bits;
        int valid;
    } cases[] = {
        {48, HGFX_DYN_VIEWPORT, 0, 0, 1},
        {48, HGFX_DYN_SCISSOR, 0, 0, 1},
        {56, HGFX_DYN_VIEWPORT, 0, 0x3f000000, 1},
        {56, HGFX_DYN_VIEWPORT, 0x3f000000, 0x3f800000, 1},
        {56, HGFX_DYN_VIEWPORT, 0x3f000000, 0x3f000000, 1},
        {56, HGFX_DYN_VIEWPORT, 0x7fc00000, 0x3f800000, 0},
        {56, HGFX_DYN_VIEWPORT, 0, 0x7fc00000, 0},
        {56, HGFX_DYN_VIEWPORT, 0, 0x7f800000, 0},
        {56, HGFX_DYN_VIEWPORT, 0xff800000, 0x3f800000, 0},
        {56, HGFX_DYN_VIEWPORT, 0xbf000000, 0x3f800000, 0},
        {56, HGFX_DYN_VIEWPORT, 0, 0x40000000, 0},
        {56, HGFX_DYN_VIEWPORT, 0x3f800000, 0x3f000000, 0},
        {56, HGFX_DYN_SCISSOR, 0, 0x3f800000, 0},
        {40, HGFX_DYN_VIEWPORT, 0, 0, 0},
        {52, HGFX_DYN_VIEWPORT, 0, 0, 0},
        {64, HGFX_DYN_VIEWPORT, 0, 0, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t packet[64] = { HGFX_OP_SET_DYNAMIC_STATE, 0, cases[i].size, 0, cases[i].mask };
        for (unsigned j = 0; j < 4; ++j) {
            packet[48 + j] = (uint8_t)(cases[i].min_bits >> (8u * j));
            packet[52 + j] = (uint8_t)(cases[i].max_bits >> (8u * j));
        }
        DepthPacketResult result = {0};
        int rc = hgfx_cmd_decode(packet, cases[i].size, capture_dynamic_state, &result);
        float min_depth = cases[i].size == 48 ? 0.0f : rd_f32(packet + 48);
        float max_depth = cases[i].size == 48 ? 1.0f : rd_f32(packet + 52);
        if (rc != (cases[i].valid ? HGFX_OK : HGFX_ERR_INVALID_CMD) ||
            result.count != (unsigned)cases[i].valid ||
            (cases[i].valid && (result.min_depth != min_depth || result.max_depth != max_depth))) {
            fprintf(stderr, "viewport depth packet case %zu returned %d, visited %u packets, depth [%g, %g]\n",
                    i, rc, result.count, result.min_depth, result.max_depth);
            ++g_failures;
        }
    }
}

int main(int argc, char **argv) {
    test_viewport_depth_packets();
    if (argc == 1) return g_failures != 0;
    if (argc != 2) {
        fprintf(stderr, "usage: %s HIRSEL_CMD_BIN\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    static uint8_t bytes[4096];
    size_t len = fread(bytes, 1, sizeof(bytes), f);
    fclose(f);

    int32_t rc = hgfx_cmd_decode(bytes, len, check_packet, NULL);
    if (rc != HGFX_OK) {
        fprintf(stderr, "hgfx_cmd_decode rejected the Hirsel stream at packet %d: %d\n", g_index, rc);
        return 1;
    }
    if (g_index != 23) {
        fprintf(stderr, "decoded %d packets, expected 23\n", g_index);
        g_failures++;
    }
    if (g_failures != 0) {
        fprintf(stderr, "FAIL: %d field mismatches between the Hirsel encoder and the C decoder\n", g_failures);
        return 1;
    }
    printf("PASS: %zu bytes, 23 packets (18 opcodes, one instanced-mesh draw, and extended viewport state), every field matches\n", len);
    return 0;
}
