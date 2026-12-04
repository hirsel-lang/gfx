// P4 Voxel Block Culling Compute Shader (MOONSHOT-ALGOS §P4 + §A6).
//
// Tests each 64-quad BlockDesc against the A6 widened frustum + face normal
// backface test, compacts surviving VisibleBlock records, and writes the single
// DrawIndexedIndirectArgs (`indexCount = 6, instanceCount = visibleBlocks * 64`).
//
// Uses threadgroup shared-memory compaction (portable on both Metal 3 and Vulkan 1.3;
// zero WaveMulti/WaveMask/WaveShuffle ops and zero 64-bit atomics).

import common;

struct CullPush {
    uint blocks_buf_id;
    uint cull_ubo_buf_id;
    uint visible_buf_id;
    uint indirect_buf_id;
    uint block_count;
    uint pad0;
    uint pad1;
    uint pad2;
};

[[vk::push_constant]]
ConstantBuffer<CullPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

#ifdef HGFX_WGSL
// WGSL has no InterlockedAdd on a plain groupshared uint (Slang 2026.23).
groupshared Atomic<uint> gs_group_count;
#define GS_GROUP_COUNT gs_group_count.load()
#else
#define GS_GROUP_COUNT gs_group_count
groupshared uint gs_group_count;
#endif
groupshared uint gs_group_base;

bool aabb_in_frustum(float3 bmin, float3 bmax, CullUniforms u) {
    [unroll]
    for (uint i = 0u; i < 6u; ++i) {
        float4 pl = u.planes[i];
        float3 p = float3(
            pl.x >= 0.0 ? bmax.x : bmin.x,
            pl.y >= 0.0 ? bmax.y : bmin.y,
            pl.z >= 0.0 ? bmax.z : bmin.z);
        if (dot(pl.xyz, p) + pl.w < 0.0) {
            return false;
        }
    }
    return true;
}

bool face_visible(uint face_dir, float3 bmin, float3 bmax, float3 cam_pos) {
    if (face_dir == 0u) return cam_pos.y >= bmin.y;
    if (face_dir == 1u) return cam_pos.y <= bmax.y;
    if (face_dir == 2u) return cam_pos.x >= bmin.x;
    if (face_dir == 3u) return cam_pos.x <= bmax.x;
    if (face_dir == 4u) return cam_pos.z >= bmin.z;
    if (face_dir == 5u) return cam_pos.z <= bmax.z;
    return true; // mixed
}

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_voxel_cull(uint3 tid : SV_DispatchThreadID, uint gtid : SV_GroupIndex) {
    if (gtid == 0u) {
#ifdef HGFX_WGSL
        gs_group_count.store(0u);
#else
        gs_group_count = 0u;
#endif
    }
    GroupMemoryBarrierWithGroupSync();

    uint idx = tid.x;
    bool keep = false;
    BlockDesc blk = (BlockDesc)0;
    uint quad_count = 0u;
    uint face_dir = 6u;

    if (idx < g_pc.block_count) {
        blk = g_heap.buffers[NonUniformResourceIndex(g_pc.blocks_buf_id)].Load<BlockDesc>(idx * 48u);
        CullUniforms u = g_heap.buffers[NonUniformResourceIndex(g_pc.cull_ubo_buf_id)].Load<CullUniforms>(0u);
        quad_count = blk.quad_count_and_dir & 255u;
        face_dir   = (blk.quad_count_and_dir >> 8) & 7u;
        if (quad_count > 0u &&
            face_visible(face_dir, blk.aabb_min, blk.aabb_max, u.cam_pos.xyz) &&
            aabb_in_frustum(blk.aabb_min, blk.aabb_max, u))
        {
            keep = true;
        }
    }

    uint local_slot = 0u;
    if (keep) {
#ifdef HGFX_WGSL
        local_slot = gs_group_count.add(1u);
#else
        InterlockedAdd(gs_group_count, 1u, local_slot);
#endif
    }
    GroupMemoryBarrierWithGroupSync();

    if (gtid == 0u && GS_GROUP_COUNT > 0u) {
        // Indirect args layout: [0]=indexCount(6), [4]=instanceCount(blocks*64), [8]=firstIndex(0), [12]=vertexOffset(0), [16]=firstInstance(0)
        uint prev_instances = 0u;
        g_heap.buffers[NonUniformResourceIndex(g_pc.indirect_buf_id)].InterlockedAdd(4u, GS_GROUP_COUNT * 64u, prev_instances);
        // Ensure indexCount = 6 is written (idempotent 32-bit store)
        g_heap.buffers[NonUniformResourceIndex(g_pc.indirect_buf_id)].Store(0u, 6u);
        gs_group_base = prev_instances >> 6;
    }
    GroupMemoryBarrierWithGroupSync();

    if (keep) {
        uint out_slot = gs_group_base + local_slot;
        VisibleBlock vb;
        vb.quad_offset = blk.quad_offset;
        vb.quad_count  = quad_count;
        vb.chunk_x     = blk.chunk_origin.x;
        vb.chunk_y     = blk.chunk_origin.y;
        vb.chunk_z     = blk.chunk_origin.z;
        vb.face_dir    = face_dir;
        vb.pad0        = 0u;
        vb.pad1        = 0u;
        g_heap.buffers[NonUniformResourceIndex(g_pc.visible_buf_id)].Store<VisibleBlock>(out_slot * 32u, vb);
    }
}
