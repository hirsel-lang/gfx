// Instanced static-mesh pipeline (Vulkan 1.3 + Metal 3), flat shaded.
//
// - One indexed draw renders `instance_count` copies of one static mesh. The bound index buffer
//   selects vertices; SV_VulkanVertexID is the index plus the vertex offset and SV_VulkanInstanceID picks the instance.
// - Vertex (24 B): float3 position, float3 face normal. Vertices are not shared across faces, so
//   every triangle carries its own face normal and shading is flat.
// - Instance (64 B): three float4 rows of a 3x4 affine transform (world = M * [p, 1]), then one
//   RGBA8 color word and 12 pad bytes. Normals go through the cofactor of M's 3x3 part, signed by
//   det(M), so non-uniform scale and mirroring keep them outward (docs/layouts.md#mesh).
// - Metal guardrail #2: Uses SV_VulkanInstanceID, never SV_InstanceID.

import common;

struct MeshPush {
    uint  vertex_buf_id;
    uint  instance_buf_id;
    uint  camera_ubo_buf_id;
    uint  camera_ubo_offset;
    float sun_dir_x;
    float sun_dir_y;
    float sun_dir_z;
    float ambient;
};

[[vk::push_constant]]
ConstantBuffer<MeshPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

struct MeshVsOut {
    float4 clip_pos : SV_Position;
    nointerpolation float3 color : COLOR0;
};

[shader("vertex")]
MeshVsOut vs_mesh(
    uint vertex_id   : SV_VulkanVertexID,
    uint instance_id : SV_VulkanInstanceID)
{
    MeshVsOut o;
    RWByteAddressBuffer verts = g_heap.buffers[NonUniformResourceIndex(g_pc.vertex_buf_id)];
    RWByteAddressBuffer insts = g_heap.buffers[NonUniformResourceIndex(g_pc.instance_buf_id)];
    float3 pos = verts.Load<float3>(vertex_id * 24u);
    float3 nrm = verts.Load<float3>(vertex_id * 24u + 12u);
    uint base = instance_id * 64u;
    float4 r0 = insts.Load<float4>(base);
    float4 r1 = insts.Load<float4>(base + 16u);
    float4 r2 = insts.Load<float4>(base + 32u);
    uint color = insts.Load<uint>(base + 48u);

    float3 world_pos = float3(dot(r0.xyz, pos) + r0.w, dot(r1.xyz, pos) + r1.w,
                              dot(r2.xyz, pos) + r2.w);

    // Columns of the 3x3 part; cof(M) has columns a1 x a2, a2 x a0, a0 x a1.
    float3 a0 = float3(r0.x, r1.x, r2.x);
    float3 a1 = float3(r0.y, r1.y, r2.y);
    float3 a2 = float3(r0.z, r1.z, r2.z);
    float3 c0 = cross(a1, a2);
    float det = dot(a0, c0);
    float3 n = c0 * nrm.x + cross(a2, a0) * nrm.y + cross(a0, a1) * nrm.z;
    n = normalize(n) * (det < 0.0 ? -1.0 : 1.0);

    CameraUbo cam = g_heap.buffers[NonUniformResourceIndex(g_pc.camera_ubo_buf_id)].Load<CameraUbo>(g_pc.camera_ubo_offset);
    o.clip_pos = mul(cam.view_proj, float4(world_pos, 1.0));

    float3 sun_dir = float3(g_pc.sun_dir_x, g_pc.sun_dir_y, g_pc.sun_dir_z);
    float ndotl = max(dot(n, normalize(sun_dir)), 0.0);
    float light = g_pc.ambient + (1.0 - g_pc.ambient) * ndotl;
    o.color = saturate(unpack_rgba8(color).rgb * light);
    return o;
}

[shader("fragment")]
float4 fs_mesh(MeshVsOut i) : SV_Target0 {
    return float4(i.color, 1.0);
}
