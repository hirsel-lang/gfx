#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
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

[[fragment]] pixelOutput_0 fs_ui(pixelInput_0 _S1 [[stage_in]], float4 pos_0 [[position]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], UiPush_0 constant* g_pc_1 [[buffer(0)]])
{
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    texture2d<float, access::sample> _S2 = (&g_heap_1->textures_0)->data_1[g_pc_1->texture_id_0];
    float4 s_0 = ((_S2).sample(((&(&kernelContext_0)->g_heap_0->samplers_0)->data_2[(&kernelContext_0)->g_pc_0->sampler_id_0]), (_S1.uv_0)));
    if((_S1.mode_0) != 1U)
    {
        pixelOutput_0 _S3 = { _S1.color_0 * s_0 };
        return _S3;
    }
    float w_0 = 0.5f / max(_S1.px_range_0, 1.0f);
    pixelOutput_0 _S4 = { float4(_S1.color_0.xyz, _S1.color_0.w * smoothstep(0.5f - w_0, 0.5f + w_0, s_0.x)) };
    return _S4;
}

