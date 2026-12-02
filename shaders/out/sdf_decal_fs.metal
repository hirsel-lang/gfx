#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;

#line 90 "core"
struct pixelOutput_0
{
    float4 output_0 [[color(0)]];
};


#line 90
struct pixelInput_0
{
    float2 uv_0 [[user(TEXCOORD)]];
    float4 color_0 [[user(COLOR)]];
    float2 sdf_param_0 [[user(TEXCOORD_1)]];
};


#line 13 "/tmp/hirsel-gfx-4227/shaders/common.slang"
struct _Array_default_RWByteAddressBuffer4096_0
{
    array<uint32_t device*, int(4096)> data_0;
};


#line 13
struct _Array_default_Texture2D4096_0
{
    array<texture2d<float, access::sample>, int(4096)> data_1;
};


#line 13
struct _Array_default_SamplerState32_0
{
    array<sampler, int(32)> data_2;
};


#line 13
struct BindlessHeap_default_0
{
    _Array_default_RWByteAddressBuffer4096_0 buffers_0;
    _Array_default_Texture2D4096_0 textures_0;
    _Array_default_SamplerState32_0 samplers_0;
};


#line 12 "/tmp/hirsel-gfx-4227/shaders/sdf_decal.slang"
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


#line 69
[[fragment]] pixelOutput_0 fs_sdf_decal(pixelInput_0 _S1 [[stage_in]], float4 clip_pos_0 [[position]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], SdfDecalPush_0 constant* g_pc_1 [[buffer(0)]])
{

#line 69
    thread KernelContext_0 kernelContext_0;

#line 69
    (&kernelContext_0)->g_heap_0 = g_heap_1;

#line 69
    (&kernelContext_0)->g_pc_0 = g_pc_1;

#line 69
    texture2d<float, access::sample> _S2 = (&g_heap_1->textures_0)->data_1[g_pc_1->atlas_tex_id_0];

    float sdf_0 = ((_S2).sample(((&(&kernelContext_0)->g_heap_0->samplers_0)->data_2[(&kernelContext_0)->g_pc_0->sampler_id_0]), (_S1.uv_0))).x;
    float _S3 = _S1.sdf_param_0.y;

#line 72
    float w_0;

#line 72
    if(_S3 > 0.0f)
    {

#line 72
        w_0 = _S3;

#line 72
    }
    else
    {

#line 72
        w_0 = max((fwidth((sdf_0))) * 0.75f, 0.0010000000474974513f);

#line 72
    }
    float _S4 = _S1.sdf_param_0.x;

#line 73
    pixelOutput_0 _S5 = { float4(_S1.color_0.xyz, saturate(_S1.color_0.w * smoothstep(_S4 - w_0, _S4 + w_0, sdf_0))) };
    return _S5;
}

