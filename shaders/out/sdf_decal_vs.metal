#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
struct vs_sdf_decal_Result_0
{
    float4 clip_pos_0 [[position]];
    float2 uv_0 [[user(TEXCOORD)]];
    float4 color_0 [[user(COLOR)]];
    float2 sdf_param_0 [[user(TEXCOORD_1)]];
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

struct SdfDecalPush_0
{
    uint decal_buf_id_0;
    uint atlas_tex_id_0;
    uint sampler_id_0;
    uint camera_ubo_id_0;
    uint camera_ubo_off_0;
    uint first_decal_0;
    uint pad0_0;
    uint pad1_0;
};

struct KernelContext_0
{
    BindlessHeap_default_0 constant* g_heap_0;
    SdfDecalPush_0 constant* g_pc_0;
};

struct SdfDecalVsOut_0
{
    float4 clip_pos_1;
    float2 uv_1;
    float4 color_1;
    float2 sdf_param_1;
};

[[vertex]] vs_sdf_decal_Result_0 vs_sdf_decal(uint vertex_id_0 [[vertex_id]], uint instance_id_0 [[instance_id]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], SdfDecalPush_0 constant* g_pc_1 [[buffer(0)]])
{
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    thread SdfDecalVsOut_0 o_0;
    uint32_t device* _S1 = (&g_heap_1->buffers_0)->data_0[g_pc_1->decal_buf_id_0];
    uint _S2 = instance_id_0 * 80U;
    float3 _S3 = float3(as_type<float>(_S1[(_S2)>>2]), as_type<float>(_S1[(_S2 + 4U)>>2]), as_type<float>(_S1[(_S2 + 8U)>>2]));
    float _S4 = as_type<float>(_S1[(_S2 + 12U)>>2]);
    float3 _S5 = float3(as_type<float>(_S1[(_S2 + 16U)>>2]), as_type<float>(_S1[(_S2 + 20U)>>2]), as_type<float>(_S1[(_S2 + 24U)>>2]));
    uint _S6 = as_type<uint>(_S1[(_S2 + 28U)>>2]);
    float3 _S7 = float3(as_type<float>(_S1[(_S2 + 32U)>>2]), as_type<float>(_S1[(_S2 + 36U)>>2]), as_type<float>(_S1[(_S2 + 40U)>>2]));
    float _S8 = as_type<float>(_S1[(_S2 + 44U)>>2]);
    float _S9 = as_type<float>(_S1[(_S2 + 48U)>>2]);
    float _S10 = as_type<float>(_S1[(_S2 + 52U)>>2]);
    float _S11 = as_type<float>(_S1[(_S2 + 56U)>>2]);
    float _S12 = as_type<float>(_S1[(_S2 + 60U)>>2]);
    float _S13 = as_type<float>(_S1[(_S2 + 64U)>>2]);
    uint c_0 = vertex_id_0 & 3U;
    bool _S14;
    if(c_0 == 1U)
    {
        _S14 = true;
    }
    else
    {
        _S14 = c_0 == 2U;
    }
    float su_0;
    if(_S14)
    {
        su_0 = 1.0f;
    }
    else
    {
        su_0 = 0.0f;
    }
    if(c_0 == 2U)
    {
        _S14 = true;
    }
    else
    {
        _S14 = c_0 == 3U;
    }
    float sv_0;
    if(_S14)
    {
        sv_0 = 1.0f;
    }
    else
    {
        sv_0 = 0.0f;
    }
    float3 world_pos_0 = _S3 + _S5 * float3(su_0)  + _S7 * float3(sv_0)  + normalize(cross(_S5, _S7)) * float3(_S4) ;
    uint32_t device* _S15 = (&g_heap_1->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->camera_ubo_id_0];
    (&o_0)->clip_pos_1 = (((float4(world_pos_0, 1.0f)) * (matrix<float,int(4),int(4)> (as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 16U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 32U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 48U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 4U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 20U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 36U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 52U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 8U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 24U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 40U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 56U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 12U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 28U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 44U)>>2]), as_type<float>(_S15[((&kernelContext_0)->g_pc_0->camera_ubo_off_0 + 60U)>>2])))));
    (&o_0)->uv_1 = float2(mix(_S9, _S11, su_0), mix(_S10, _S12, sv_0));
    (&o_0)->color_1 = float4(float(_S6 & 255U) / 255.0f, float((_S6 >> 8U) & 255U) / 255.0f, float((_S6 >> 16U) & 255U) / 255.0f, float((_S6 >> 24U) & 255U) / 255.0f);
    (&o_0)->sdf_param_1 = float2(_S8, _S13);
    SdfDecalVsOut_0 _S16 = o_0;
    thread vs_sdf_decal_Result_0 _S17;
    (&_S17)->clip_pos_0 = _S16.clip_pos_1;
    (&_S17)->uv_0 = _S16.uv_1;
    (&_S17)->color_0 = _S16.color_1;
    (&_S17)->sdf_param_0 = _S16.sdf_param_1;
    return _S17;
}

