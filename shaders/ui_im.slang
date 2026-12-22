// Immediate-mode UI pass shader for hirsel.ai/ui_im draw lists.
//
// Reads the 24-byte ui_im vertex record (docs/layouts.md#ui-vertex) from a bindless storage
// buffer, so there is no vertex-input layout to keep in step. The vertex `flags` word selects
// the fragment path per vertex: bits 0..1 are the pipeline mode (0 solid/textured, 1 SDF text,
// 2 bitmap text, 3 ring) and bits 16..31 are the SDF screen pixel range in unsigned 8.8 fixed
// point. A ring quad's uv is the offset from the ring centre in pixels; its even vertices carry
// the inner colour and radius (flags bits 2..31 are the radius's f32 bits 2..31), its odd
// vertices the outer ones, and each vertex also reads its pair (vertex_id ^ 1) so all four emit
// the same flat ring parameters.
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
    // Ring parameters (mode 3) come after the original four varyings and keep their
    // locations, so fragment shaders declaring only those still link against vs_ui.
    nointerpolation float4 ring_inner_color : RING0;
    nointerpolation float4 ring_outer_color : RING1;
    nointerpolation float2 ring_radii       : RING2;
};

[shader("vertex")]
UiVsOut vs_ui(uint vertex_id : SV_VulkanVertexID) {
    UiVertex v = g_heap.buffers[NonUniformResourceIndex(g_pc.vertex_buf_id)].Load<UiVertex>(vertex_id * 24u);
    UiVsOut o;
    float ndc_x = v.pos.x * g_pc.inv_screen_w * 2.0 - 1.0;
    float ndc_y = 1.0 - v.pos.y * g_pc.inv_screen_h * 2.0;
    o.pos      = float4(ndc_x, ndc_y, 0.0, 1.0);
    o.uv       = v.uv;
    o.color    = unpack_rgba8(v.color_rgba);
    o.mode     = v.flags & 3u;
    o.px_range = float(v.flags >> 16) / 256.0;
    o.ring_inner_color = float4(0.0, 0.0, 0.0, 0.0);
    o.ring_outer_color = float4(0.0, 0.0, 0.0, 0.0);
    o.ring_radii       = float2(0.0, 0.0);
    if (o.mode == 3u) {
        UiVertex p = g_heap.buffers[NonUniformResourceIndex(g_pc.vertex_buf_id)].Load<UiVertex>((vertex_id ^ 1u) * 24u);
        bool odd = (vertex_id & 1u) != 0u;
        UiVertex vi = odd ? p : v;
        UiVertex vo = odd ? v : p;
        o.ring_inner_color = unpack_rgba8(vi.color_rgba);
        o.ring_outer_color = unpack_rgba8(vo.color_rgba);
        o.ring_radii = float2(asfloat(vi.flags & ~3u), asfloat(vo.flags & ~3u));
    }
    return o;
}

[shader("fragment")]
float4 fs_ui(UiVsOut i) : SV_Target0 {
    float4 s = g_heap.textures[NonUniformResourceIndex(g_pc.texture_id)]
                   .Sample(g_heap.samplers[NonUniformResourceIndex(g_pc.sampler_id)], i.uv);
    if (i.mode == 3u) {
        return ui_ring(i.uv, i.ring_inner_color, i.ring_outer_color, i.ring_radii);
    }
    if (i.mode != 1u) {
        return i.color * s;
    }
    float w = 0.5 / max(i.px_range, 1.0);
    float alpha = smoothstep(0.5 - w, 0.5 + w, s.r);
    return float4(i.color.rgb, i.color.a * alpha);
}
