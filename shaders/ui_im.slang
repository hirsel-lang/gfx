// Immediate-mode UI pass shader for hirsel.ai/ui_im draw lists.
//
// Consumes packed 20-byte UiVertex records from a bindless storage buffer
// (zero vertex-input layout coupling) and supports solid quads, textured
// quads, and signed-distance-field (SDF) text rendering (Chris Green,
// SIGGRAPH 2007).

import common;

struct UiPush {
    uint  vertex_buf_id;
    uint  texture_id;
    uint  sampler_id;
    uint  mode;          // 0 = solid, 1 = textured, 2 = SDF text
    float inv_screen_w;
    float inv_screen_h;
    float sdf_edge;      // default 0.5
    float sdf_smooth;    // default 0.06
};

[[vk::push_constant]]
ConstantBuffer<UiPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

struct UiVsOut {
    float4 pos   : SV_Position;
    float2 uv    : TEXCOORD0;
    float4 color : COLOR0;
};

float4 unpack_rgba8(uint c) {
    return float4(
        float((c >>  0) & 255u) / 255.0,
        float((c >>  8) & 255u) / 255.0,
        float((c >> 16) & 255u) / 255.0,
        float((c >> 24) & 255u) / 255.0);
}

[shader("vertex")]
UiVsOut vs_ui(uint vertex_id : SV_VertexID) {
    UiVertex v = g_heap.buffers[NonUniformResourceIndex(g_pc.vertex_buf_id)].Load<UiVertex>(vertex_id * 20u);
    UiVsOut o;
    float ndc_x = v.pos.x * g_pc.inv_screen_w * 2.0 - 1.0;
    float ndc_y = 1.0 - v.pos.y * g_pc.inv_screen_h * 2.0;
    o.pos   = float4(ndc_x, ndc_y, 0.0, 1.0);
    o.uv    = v.uv;
    o.color = unpack_rgba8(v.color_rgba);
    return o;
}

[shader("fragment")]
float4 fs_ui(UiVsOut i) : SV_Target0 {
    if (g_pc.mode == 0u) {
        return i.color;
    }
    float4 s = g_heap.textures[NonUniformResourceIndex(g_pc.texture_id)]
                   .Sample(g_heap.samplers[NonUniformResourceIndex(g_pc.sampler_id)], i.uv);
    if (g_pc.mode == 1u) {
        return i.color * s;
    }
    // Mode 2: Chris Green SIGGRAPH 2007 SDF magnification
    float dist = s.r;
    float fw = max(fwidth(dist), g_pc.sdf_smooth);
    float alpha = smoothstep(g_pc.sdf_edge - fw, g_pc.sdf_edge + fw, dist);
    return float4(i.color.rgb, i.color.a * alpha);
}
