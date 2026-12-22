// Generic face-aligned instanced SDF decal pass (Vulkan 1.3 + Metal 3).
//
// - Drawn after opaque passes in the same render pass (depth stays memoryless;
//   never reads depth as a texture).
// - Slope-scaled depth bias + caller normal offset prevent z-fighting on coplanar faces.
// - Samples a caller-supplied single-channel SDF atlas; coverage via hardware
//   alpha-to-coverage under MSAA with ZERO `discard`.
// - Metal guardrail #2: Uses SV_VulkanInstanceID, never SV_InstanceID.

import common;

struct SdfDecalPush {
    uint decal_buf_id;
    uint atlas_tex_id;
    uint sampler_id;
    uint camera_ubo_id;
    uint camera_ubo_off;
    uint first_decal;
    uint pad0;
    uint pad1;
};

[[vk::push_constant]]
ConstantBuffer<SdfDecalPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

struct SdfDecalVsOut {
    float4 clip_pos  : SV_Position;
    float2 uv        : TEXCOORD0;
    float4 color     : COLOR0;
    float2 sdf_param : TEXCOORD1; // x = threshold, y = softness
};

[shader("vertex")]
SdfDecalVsOut vs_sdf_decal(
    uint vertex_id   : SV_VulkanVertexID,
    uint instance_id : SV_VulkanInstanceID)
{
    SdfDecalVsOut o;
    SdfDecal d = g_heap.buffers[NonUniformResourceIndex(g_pc.decal_buf_id)].Load<SdfDecal>(instance_id * 80u);

    uint c = vertex_id & 3u;
    float su = (c == 1u || c == 2u) ? 1.0 : 0.0;
    float sv = (c == 2u || c == 3u) ? 1.0 : 0.0;

    float3 nrm = normalize(cross(d.edge_u, d.edge_v));
    float3 world_pos = d.origin + d.edge_u * su + d.edge_v * sv + nrm * d.normal_offset;

    CameraUbo cam = g_heap.buffers[NonUniformResourceIndex(g_pc.camera_ubo_id)].Load<CameraUbo>(g_pc.camera_ubo_off);
    o.clip_pos = mul(cam.view_proj, float4(world_pos, 1.0));

    o.uv = float2(
        lerp(d.uv_rect.x, d.uv_rect.z, su),
        lerp(d.uv_rect.y, d.uv_rect.w, sv));

    uint rgba = d.color_rgba;
    o.color = float4(
        float( rgba        & 255u) / 255.0,
        float((rgba >>  8) & 255u) / 255.0,
        float((rgba >> 16) & 255u) / 255.0,
        float((rgba >> 24) & 255u) / 255.0);
    o.sdf_param = float2(d.edge_threshold, d.edge_softness);
    return o;
}

// ZERO `discard`: coverage is resolved by hardware alpha-to-coverage under MSAA.
[shader("fragment")]
float4 fs_sdf_decal(SdfDecalVsOut i) : SV_Target0 {
    float sdf = g_heap.textures[NonUniformResourceIndex(g_pc.atlas_tex_id)]
        .Sample(g_heap.samplers[NonUniformResourceIndex(g_pc.sampler_id)], i.uv).r;
    float w = (i.sdf_param.y > 0.0) ? i.sdf_param.y : max(fwidth(sdf) * 0.75, 0.001);
    float cov = smoothstep(i.sdf_param.x - w, i.sdf_param.x + w, sdf);
    return float4(i.color.rgb, saturate(i.color.a * cov));
}
