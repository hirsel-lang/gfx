// A5 + A6 + P4 Forward Voxel Shader (4x MSAA, memoryless depth/color on Metal).
//
// - P4: One paged instanced draw: `block = visible[SV_VulkanInstanceID >> 6]`.
//       Slots past `block.quad_count` emit a degenerate triangle.
// - A5: Forward shading, zero `discard` in opaque fragment shader; cutout
//       variant uses alpha-to-coverage without `discard`.
// - A6: Reads the 64-byte late-latched CameraUbo view_proj matrix.
// - Metal guardrail #2: Uses SV_VulkanInstanceID, never SV_InstanceID.
// - Quad8 corners are in voxels; `voxel_size` scales them to world units, and the caller's
//   palette buffer holds one RGBA8 word per 12-bit material id (docs/layouts.md#voxel-push).

import common;

struct VoxelPush {
    uint  visible_buf_id;
    uint  quad_pool_buf_id;
    uint  camera_ubo_buf_id;
    uint  camera_ubo_offset;
    float sun_dir_x;
    float sun_dir_y;
    float sun_dir_z;
    float ambient_scale;
    uint  palette_buf_id;
    float voxel_size;
};

[[vk::push_constant]]
ConstantBuffer<VoxelPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

struct VsOut {
    float4 clip_pos : SV_Position;
    float3 color    : COLOR0;
    float  alpha    : TEXCOORD0;
};

[shader("vertex")]
VsOut vs_voxel(
    uint vertex_id   : SV_VulkanVertexID,
    uint instance_id : SV_VulkanInstanceID)
{
    VsOut o;
    uint block_idx  = instance_id >> 6;
    uint local_quad = instance_id & 63u;

    VisibleBlock vb = g_heap.buffers[NonUniformResourceIndex(g_pc.visible_buf_id)].Load<VisibleBlock>(block_idx * 32u);
    if (local_quad >= vb.quad_count) {
        // P4 degenerate triangle for unused slots in the 64-quad page
        o.clip_pos = float4(0.0, 0.0, 0.0, 1.0);
        o.color    = float3(0.0, 0.0, 0.0);
        o.alpha    = 0.0;
        return o;
    }

    uint quad_index = vb.quad_offset + local_quad;
    Quad8 q = g_heap.buffers[NonUniformResourceIndex(g_pc.quad_pool_buf_id)].Load<Quad8>(quad_index * 8u);

    float3 normal;
    float  ao;
    uint   mat_id;
    float  sky;
    float3 world_pos = g_pc.voxel_size * unpack_quad8_corner(
        q, int3(vb.chunk_x, vb.chunk_y, vb.chunk_z), vertex_id & 3u,
        normal, ao, mat_id, sky);

    CameraUbo cam = g_heap.buffers[NonUniformResourceIndex(g_pc.camera_ubo_buf_id)].Load<CameraUbo>(g_pc.camera_ubo_offset);
    o.clip_pos = mul(cam.view_proj, float4(world_pos, 1.0));

    float3 albedo = unpack_rgba8(g_heap.buffers[NonUniformResourceIndex(g_pc.palette_buf_id)].Load<uint>(mat_id * 4u)).rgb;
    float3 sun_dir = float3(g_pc.sun_dir_x, g_pc.sun_dir_y, g_pc.sun_dir_z);
    float ndotl = max(dot(normal, normalize(sun_dir)), 0.0);
    float light = (g_pc.ambient_scale * (0.5 + 0.5 * sky) + 0.65 * ndotl) * ao;
    o.color = saturate(albedo * light);
    o.alpha = 1.0;
    return o;
}

// A5 opaque forward fragment shader: ZERO `discard` so TBDR HSR stays exact!
[shader("fragment")]
float4 fs_voxel_opaque(VsOut i) : SV_Target0 {
    return float4(i.color, i.alpha);
}

// A5 cutout forward fragment shader: relies on hardware alpha-to-coverage with 4x MSAA, ZERO `discard`.
[shader("fragment")]
float4 fs_voxel_cutout(VsOut i) : SV_Target0 {
    return float4(i.color, saturate(i.alpha));
}
