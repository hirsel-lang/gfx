// Immediate-mode UI pass shader for hirsel.ai/ui_im draw lists.
//
// Reads the 24-byte ui_im vertex record (docs/layouts.md#ui-vertex) from a bindless storage
// buffer, so there is no vertex-input layout to keep in step. The vertex `flags` word selects
// the fragment path per vertex: bits 0..1 are the pipeline mode (0 solid/textured, 1 SDF text,
// 2 bitmap text) and bits 16..31 are the SDF screen pixel range in unsigned 8.8 fixed point.
// SDF coverage follows Chris Green (SIGGRAPH 2007) with the half-width ui_im documents:
// w = 0.5 / max(px_range, 1), alpha = smoothstep(0.5 - w, 0.5 + w, distance).

import common;

struct UiPush {
    uint  vertex_buf_id;
    uint  texture_id;    // bindless id of the draw command's texture
    uint  sampler_id;
    float inv_screen_w;
    float inv_screen_h;
};

[[vk::push_constant]]
ConstantBuffer<UiPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

struct UiVsOut {
    float4 pos                     : SV_Position;
    float2 uv                      : TEXCOORD0;
    float4 color                   : COLOR0;
    nointerpolation uint  mode     : TEXCOORD1;
    nointerpolation float px_range : TEXCOORD2;
};

[shader("vertex")]
UiVsOut vs_ui(uint vertex_id : SV_VertexID) {
    UiVertex v = g_heap.buffers[NonUniformResourceIndex(g_pc.vertex_buf_id)].Load<UiVertex>(vertex_id * 24u);
    UiVsOut o;
    float ndc_x = v.pos.x * g_pc.inv_screen_w * 2.0 - 1.0;
    float ndc_y = 1.0 - v.pos.y * g_pc.inv_screen_h * 2.0;
    o.pos      = float4(ndc_x, ndc_y, 0.0, 1.0);
    o.uv       = v.uv;
    o.color    = unpack_rgba8(v.color_rgba);
    o.mode     = v.flags & 3u;
    o.px_range = float(v.flags >> 16) / 256.0;
    return o;
}

[shader("fragment")]
float4 fs_ui(UiVsOut i) : SV_Target0 {
    float4 s = g_heap.textures[NonUniformResourceIndex(g_pc.texture_id)]
                   .Sample(g_heap.samplers[NonUniformResourceIndex(g_pc.sampler_id)], i.uv);
    if (i.mode != 1u) {
        return i.color * s;
    }
    float w = 0.5 / max(i.px_range, 1.0);
    float alpha = smoothstep(0.5 - w, 0.5 + w, s.r);
    return float4(i.color.rgb, i.color.a * alpha);
}
