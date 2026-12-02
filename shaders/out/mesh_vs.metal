#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
float4 unpack_rgba8_0(uint c_0)
{
    return float4(float((c_0 >> 0U) & 255U) / 255.0f, float((c_0 >> 8U) & 255U) / 255.0f, float((c_0 >> 16U) & 255U) / 255.0f, float((c_0 >> 24U) & 255U) / 255.0f);
}

struct vs_mesh_Result_0
{
    float4 clip_pos_0 [[position]];
    float3 color_0 [[user(COLOR)]];
};

struct _Array_default_RWByteAddressBuffer4096_0
{
    array<uint32_t device*, int(4096)> data_0;
};

struct _Array_default_Texture2D4096_0
{
    array<texture2d<float, access::sample>, int(4096)> data_1;
};

struct _Array_default_SamplerState32_0
{
    array<sampler, int(32)> data_2;
};

struct BindlessHeap_default_0
{
    _Array_default_RWByteAddressBuffer4096_0 buffers_0;
    _Array_default_Texture2D4096_0 textures_0;
    _Array_default_SamplerState32_0 samplers_0;
};

struct MeshPush_0
{
    uint vertex_buf_id_0;
    uint instance_buf_id_0;
    uint camera_ubo_buf_id_0;
    uint camera_ubo_offset_0;
    float sun_dir_x_0;
    float sun_dir_y_0;
    float sun_dir_z_0;
    float ambient_0;
};

struct KernelContext_0
{
    BindlessHeap_default_0 constant* g_heap_0;
    MeshPush_0 constant* g_pc_0;
};

struct MeshVsOut_0
{
    float4 clip_pos_1;
    [[flat]] float3 color_1;
};

[[vertex]] vs_mesh_Result_0 vs_mesh(uint vertex_id_0 [[vertex_id]], uint instance_id_0 [[instance_id]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], MeshPush_0 constant* g_pc_1 [[buffer(0)]])
{
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    thread MeshVsOut_0 o_0;
    uint32_t device* _S1 = (&g_heap_1->buffers_0)->data_0[g_pc_1->vertex_buf_id_0];
    uint32_t device* _S2 = (&g_heap_1->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->instance_buf_id_0];
    uint _S3 = vertex_id_0 * 24U;
    float3 _S4 = float3(as_type<float>(_S1[(_S3)>>2]), as_type<float>(_S1[(_S3 + 4U)>>2]), as_type<float>(_S1[(_S3 + 8U)>>2]));
    uint _S5 = _S3 + 12U;
    uint base_0 = instance_id_0 * 64U;
    float _S6 = as_type<float>(_S2[(base_0)>>2]);
    float _S7 = as_type<float>(_S2[(base_0 + 4U)>>2]);
    float _S8 = as_type<float>(_S2[(base_0 + 8U)>>2]);
    uint _S9 = base_0 + 16U;
    float _S10 = as_type<float>(_S2[(_S9)>>2]);
    float _S11 = as_type<float>(_S2[(_S9 + 4U)>>2]);
    float _S12 = as_type<float>(_S2[(_S9 + 8U)>>2]);
    uint _S13 = base_0 + 32U;
    float _S14 = as_type<float>(_S2[(_S13)>>2]);
    float _S15 = as_type<float>(_S2[(_S13 + 4U)>>2]);
    float _S16 = as_type<float>(_S2[(_S13 + 8U)>>2]);
    uint _S17 = as_type<uint>(_S2[(base_0 + 48U)>>2]);
    float3 world_pos_0 = float3(dot(float3(_S6, _S7, _S8), _S4) + as_type<float>(_S2[(base_0 + 12U)>>2]), dot(float3(_S10, _S11, _S12), _S4) + as_type<float>(_S2[(_S9 + 12U)>>2]), dot(float3(_S14, _S15, _S16), _S4) + as_type<float>(_S2[(_S13 + 12U)>>2]));
    float3 a0_0 = float3(_S6, _S10, _S14);
    float3 a1_0 = float3(_S7, _S11, _S15);
    float3 a2_0 = float3(_S8, _S12, _S16);
    float3 c0_0 = cross(a1_0, a2_0);
    float3 _S18 = normalize(c0_0 * float3(as_type<float>(_S1[(_S5)>>2]))  + cross(a2_0, a0_0) * float3(as_type<float>(_S1[(_S5 + 4U)>>2]))  + cross(a0_0, a1_0) * float3(as_type<float>(_S1[(_S5 + 8U)>>2])) );
    float _S19;
    if((dot(a0_0, c0_0)) < 0.0f)
    {
        _S19 = -1.0f;
    }
    else
    {
        _S19 = 1.0f;
    }
    float3 n_0 = _S18 * float3(_S19) ;
    uint32_t device* _S20 = (&g_heap_1->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->camera_ubo_buf_id_0];
    (&o_0)->clip_pos_1 = (((float4(world_pos_0, 1.0f)) * (matrix<float,int(4),int(4)> (as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 16U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 32U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 48U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 4U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 20U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 36U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 52U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 8U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 24U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 40U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 56U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 12U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 28U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 44U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 60U)>>2])))));
    (&o_0)->color_1 = saturate(unpack_rgba8_0(_S17).xyz * float3(((&kernelContext_0)->g_pc_0->ambient_0 + (1.0f - (&kernelContext_0)->g_pc_0->ambient_0) * max(dot(n_0, normalize(float3((&kernelContext_0)->g_pc_0->sun_dir_x_0, (&kernelContext_0)->g_pc_0->sun_dir_y_0, (&kernelContext_0)->g_pc_0->sun_dir_z_0))), 0.0f))) );
    MeshVsOut_0 _S21 = o_0;
    thread vs_mesh_Result_0 _S22;
    (&_S22)->clip_pos_0 = _S21.clip_pos_1;
    (&_S22)->color_0 = _S21.color_1;
    return _S22;
}

