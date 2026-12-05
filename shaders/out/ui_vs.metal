#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
struct vs_ui_Result_0
{
    float4 pos_0 [[position]];
    float2 uv_0 [[user(TEXCOORD)]];
    float4 color_0 [[user(COLOR)]];
    uint mode_0 [[user(TEXCOORD_1)]];
    float px_range_0 [[user(TEXCOORD_2)]];
    float4 ring_inner_color_0 [[user(RING)]];
    float4 ring_outer_color_0 [[user(RING_1)]];
    float2 ring_radii_0 [[user(RING_2)]];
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
    [[flat]] float4 ring_inner_color_1;
    [[flat]] float4 ring_outer_color_1;
    [[flat]] float2 ring_radii_1;
};

struct UiVertex_0
{
    float2 pos_2;
    float2 uv_2;
    uint color_rgba_0;
    uint flags_0;
};

[[vertex]] vs_ui_Result_0 vs_ui(uint vertex_id_0 [[vertex_id]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], UiPush_0 constant* g_pc_1 [[buffer(0)]])
{
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    uint32_t device* _S1 = (&g_heap_1->buffers_0)->data_0[g_pc_1->vertex_buf_id_0];
    uint _S2 = vertex_id_0 * 24U;
    float _S3 = as_type<float>(_S1[(_S2)>>2]);
    float _S4 = as_type<float>(_S1[(_S2 + 4U)>>2]);
    float2 _S5 = float2(_S3, _S4);
    float2 _S6 = float2(as_type<float>(_S1[(_S2 + 8U)>>2]), as_type<float>(_S1[(_S2 + 12U)>>2]));
    uint _S7 = as_type<uint>(_S1[(_S2 + 16U)>>2]);
    uint _S8 = as_type<uint>(_S1[(_S2 + 20U)>>2]);
    thread UiVsOut_0 o_0;
    (&o_0)->pos_1 = float4(_S3 * (&kernelContext_0)->g_pc_0->inv_screen_w_0 * 2.0f - 1.0f, 1.0f - _S4 * (&kernelContext_0)->g_pc_0->inv_screen_h_0 * 2.0f, 0.0f, 1.0f);
    (&o_0)->uv_1 = _S6;
    (&o_0)->color_1 = float4(float((_S7 >> 0U) & 255U) / 255.0f, float((_S7 >> 8U) & 255U) / 255.0f, float((_S7 >> 16U) & 255U) / 255.0f, float((_S7 >> 24U) & 255U) / 255.0f);
    uint _S9 = _S8 & 3U;
    (&o_0)->mode_1 = _S9;
    (&o_0)->px_range_1 = float(_S8 >> 16U) / 256.0f;
    float4 _S10 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    (&o_0)->ring_inner_color_1 = _S10;
    (&o_0)->ring_outer_color_1 = _S10;
    (&o_0)->ring_radii_1 = float2(0.0f, 0.0f);
    if(_S9 == 3U)
    {
        uint32_t device* _S11 = (&g_heap_1->buffers_0)->data_0[g_pc_1->vertex_buf_id_0];
        uint _S12 = (vertex_id_0 ^ 1U) * 24U;
        float2 _S13 = float2(as_type<float>(_S11[(_S12)>>2]), as_type<float>(_S11[(_S12 + 4U)>>2]));
        float2 _S14 = float2(as_type<float>(_S11[(_S12 + 8U)>>2]), as_type<float>(_S11[(_S12 + 12U)>>2]));
        uint _S15 = as_type<uint>(_S11[(_S12 + 16U)>>2]);
        uint _S16 = as_type<uint>(_S11[(_S12 + 20U)>>2]);
        bool odd_0 = (vertex_id_0 & 1U) != 0U;
        UiVertex_0 vi_0;
        if(odd_0)
        {
            (&vi_0)->pos_2 = _S13;
            (&vi_0)->uv_2 = _S14;
            (&vi_0)->color_rgba_0 = _S15;
            (&vi_0)->flags_0 = _S16;
        }
        else
        {
            (&vi_0)->pos_2 = _S5;
            (&vi_0)->uv_2 = _S6;
            (&vi_0)->color_rgba_0 = _S7;
            (&vi_0)->flags_0 = _S8;
        }
        UiVertex_0 vo_0;
        if(odd_0)
        {
            (&vo_0)->pos_2 = _S5;
            (&vo_0)->uv_2 = _S6;
            (&vo_0)->color_rgba_0 = _S7;
            (&vo_0)->flags_0 = _S8;
        }
        else
        {
            (&vo_0)->pos_2 = _S13;
            (&vo_0)->uv_2 = _S14;
            (&vo_0)->color_rgba_0 = _S15;
            (&vo_0)->flags_0 = _S16;
        }
        (&o_0)->ring_inner_color_1 = float4(float(((vi_0.color_rgba_0) >> 0U) & 255U) / 255.0f, float(((vi_0.color_rgba_0) >> 8U) & 255U) / 255.0f, float(((vi_0.color_rgba_0) >> 16U) & 255U) / 255.0f, float(((vi_0.color_rgba_0) >> 24U) & 255U) / 255.0f);
        (&o_0)->ring_outer_color_1 = float4(float(((vo_0.color_rgba_0) >> 0U) & 255U) / 255.0f, float(((vo_0.color_rgba_0) >> 8U) & 255U) / 255.0f, float(((vo_0.color_rgba_0) >> 16U) & 255U) / 255.0f, float(((vo_0.color_rgba_0) >> 24U) & 255U) / 255.0f);
        (&o_0)->ring_radii_1 = float2((as_type<float>(((vi_0.flags_0) & 4294967292U))), (as_type<float>(((vo_0.flags_0) & 4294967292U))));
    }
    UiVsOut_0 _S17 = o_0;
    thread vs_ui_Result_0 _S18;
    (&_S18)->pos_0 = _S17.pos_1;
    (&_S18)->uv_0 = _S17.uv_1;
    (&_S18)->color_0 = _S17.color_1;
    (&_S18)->mode_0 = _S17.mode_1;
    (&_S18)->px_range_0 = _S17.px_range_1;
    (&_S18)->ring_inner_color_0 = _S17.ring_inner_color_1;
    (&_S18)->ring_outer_color_0 = _S17.ring_outer_color_1;
    (&_S18)->ring_radii_0 = _S17.ring_radii_1;
    return _S18;
}

