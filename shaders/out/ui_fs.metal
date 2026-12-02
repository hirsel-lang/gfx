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
};


#line 10 "/tmp/hirsel-gfx-4227/shaders/ui_im.slang"
struct UiPush_0
{
    uint vertex_buf_id_0;
    uint texture_id_0;
    uint sampler_id_0;
    uint mode_0;
    float inv_screen_w_0;
    float inv_screen_h_0;
    float sdf_edge_0;
    float sdf_smooth_0;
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


#line 24 "/tmp/hirsel-gfx-4227/shaders/ui_im.slang"
struct KernelContext_0
{
    UiPush_0 constant* g_pc_0;
    BindlessHeap_default_0 constant* g_heap_0;
};


#line 53
[[fragment]] pixelOutput_0 fs_ui(pixelInput_0 _S1 [[stage_in]], float4 pos_0 [[position]], UiPush_0 constant* g_pc_1 [[buffer(0)]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]])
{

#line 53
    thread KernelContext_0 kernelContext_0;

#line 53
    (&kernelContext_0)->g_pc_0 = g_pc_1;

#line 53
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    if((g_pc_1->mode_0) == 0U)
    {

#line 54
        pixelOutput_0 _S2 = { _S1.color_0 };
        return _S2;
    }

#line 55
    texture2d<float, access::sample> _S3 = (&(&kernelContext_0)->g_heap_0->textures_0)->data_1[(&kernelContext_0)->g_pc_0->texture_id_0];


    float4 s_0 = ((_S3).sample(((&(&kernelContext_0)->g_heap_0->samplers_0)->data_2[(&kernelContext_0)->g_pc_0->sampler_id_0]), (_S1.uv_0)));
    if((g_pc_1->mode_0) == 1U)
    {

#line 59
        pixelOutput_0 _S4 = { _S1.color_0 * s_0 };
        return _S4;
    }

    float dist_0 = s_0.x;
    float _S5 = max((fwidth((dist_0))), (&kernelContext_0)->g_pc_0->sdf_smooth_0);

#line 64
    pixelOutput_0 _S6 = { float4(_S1.color_0.xyz, _S1.color_0.w * smoothstep((&kernelContext_0)->g_pc_0->sdf_edge_0 - _S5, (&kernelContext_0)->g_pc_0->sdf_edge_0 + _S5, dist_0)) };

    return _S6;
}

