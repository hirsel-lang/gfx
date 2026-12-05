#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
float4 ui_ring_0(float2 offset_0, float4 inner_color_0, float4 outer_color_0, float2 radii_0)
{
    float d_0 = length(offset_0);
    float _S1 = radii_0.x;
    float _S2 = radii_0.y;
    float t_0 = saturate((d_0 - _S1) / (_S2 - _S1));
    float cover_0 = saturate(0.5f + _S2 - d_0);
    float cover_1;
    if(_S1 > 0.0f)
    {
        cover_1 = cover_0 * saturate(0.5f + d_0 - _S1);
    }
    else
    {
        cover_1 = cover_0;
    }
    float4 c_0 = mix(inner_color_0, outer_color_0, float4(t_0) );
    return float4(c_0.xyz, c_0.w * cover_1);
}

struct pixelOutput_0
{
    float4 output_0 [[color(0)]];
};

struct pixelInput_0
{
    float2 uv_0 [[user(TEXCOORD)]];
    float4 color_0 [[user(COLOR)]];
    [[flat]] uint mode_0 [[user(TEXCOORD_1)]];
    [[flat]] float px_range_0 [[user(TEXCOORD_2)]];
    [[flat]] float4 ring_inner_color_0 [[user(RING)]];
    [[flat]] float4 ring_outer_color_0 [[user(RING_1)]];
    [[flat]] float2 ring_radii_0 [[user(RING_2)]];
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

struct UiPush_0
{
    uint vertex_buf_id_0;
    uint texture_id_0;
    uint sampler_id_0;
    float inv_screen_w_0;
    float inv_screen_h_0;
};

struct KernelContext_0
{
    BindlessHeap_default_0 constant* g_heap_0;
    UiPush_0 constant* g_pc_0;
};

[[fragment]] pixelOutput_0 fs_ui(pixelInput_0 _S3 [[stage_in]], float4 pos_0 [[position]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], UiPush_0 constant* g_pc_1 [[buffer(0)]])
{
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    texture2d<float, access::sample> _S4 = (&g_heap_1->textures_0)->data_1[g_pc_1->texture_id_0];
    float4 s_0 = ((_S4).sample(((&(&kernelContext_0)->g_heap_0->samplers_0)->data_2[(&kernelContext_0)->g_pc_0->sampler_id_0]), (_S3.uv_0)));
    if((_S3.mode_0) == 3U)
    {
        pixelOutput_0 _S5 = { ui_ring_0(_S3.uv_0, _S3.ring_inner_color_0, _S3.ring_outer_color_0, _S3.ring_radii_0) };
        return _S5;
    }
    if((_S3.mode_0) != 1U)
    {
        pixelOutput_0 _S6 = { _S3.color_0 * s_0 };
        return _S6;
    }
    float w_0 = 0.5f / max(_S3.px_range_0, 1.0f);
    pixelOutput_0 _S7 = { float4(_S3.color_0.xyz, _S3.color_0.w * smoothstep(0.5f - w_0, 0.5f + w_0, s_0.x)) };
    return _S7;
}

