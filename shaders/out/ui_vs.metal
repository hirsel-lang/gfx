#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
float4 unpack_rgba8_0(uint c_0)
{
    return float4(float((c_0 >> 0U) & 255U) / 255.0f, float((c_0 >> 8U) & 255U) / 255.0f, float((c_0 >> 16U) & 255U) / 255.0f, float((c_0 >> 24U) & 255U) / 255.0f);
}

struct vs_ui_Result_0
{
    float4 pos_0 [[position]];
    float2 uv_0 [[user(TEXCOORD)]];
    float4 color_0 [[user(COLOR)]];
    uint mode_0 [[user(TEXCOORD_1)]];
    float px_range_0 [[user(TEXCOORD_2)]];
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

struct UiVsOut_0
{
    float4 pos_1;
    float2 uv_1;
    float4 color_1;
    [[flat]] uint mode_1;
    [[flat]] float px_range_1;
};

[[vertex]] vs_ui_Result_0 vs_ui(uint vertex_id_0 [[vertex_id]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], UiPush_0 constant* g_pc_1 [[buffer(0)]])
{
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    uint32_t device* _S1 = (&g_heap_1->buffers_0)->data_0[g_pc_1->vertex_buf_id_0];
    uint _S2 = vertex_id_0 * 24U;
    float2 _S3 = float2(as_type<float>(_S1[(_S2 + 8U)>>2]), as_type<float>(_S1[(_S2 + 12U)>>2]));
    uint _S4 = as_type<uint>(_S1[(_S2 + 16U)>>2]);
    uint _S5 = as_type<uint>(_S1[(_S2 + 20U)>>2]);
    thread UiVsOut_0 o_0;
    (&o_0)->pos_1 = float4(as_type<float>(_S1[(_S2)>>2]) * (&kernelContext_0)->g_pc_0->inv_screen_w_0 * 2.0f - 1.0f, 1.0f - as_type<float>(_S1[(_S2 + 4U)>>2]) * (&kernelContext_0)->g_pc_0->inv_screen_h_0 * 2.0f, 0.0f, 1.0f);
    (&o_0)->uv_1 = _S3;
    (&o_0)->color_1 = unpack_rgba8_0(_S4);
    (&o_0)->mode_1 = _S5 & 3U;
    (&o_0)->px_range_1 = float(_S5 >> 16U) / 256.0f;
    thread vs_ui_Result_0 _S6;
    (&_S6)->pos_0 = o_0.pos_1;
    (&_S6)->uv_0 = o_0.uv_1;
    (&_S6)->color_0 = o_0.color_1;
    (&_S6)->mode_0 = o_0.mode_1;
    (&_S6)->px_range_0 = o_0.px_range_1;
    return _S6;
}

