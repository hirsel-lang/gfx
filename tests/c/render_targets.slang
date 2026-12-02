import common;

struct RenderPush {
    uint texture_id;
    float value;
    float clip_z;
    uint shape;
};

[[vk::push_constant]]
ConstantBuffer<RenderPush> g_pc;

ParameterBlock<BindlessHeap> g_heap;

[shader("vertex")]
float4 vs_render_targets(uint vertex : SV_VertexID) : SV_Position {
    float2 pos = (vertex == 0) ? float2(-1, -1) :
                 (vertex == 1) ? float2(3, -1) : float2(-1, 3);
    if (g_pc.shape != 0) {
        float side = (g_pc.shape == 1) ? -1.0 : 1.0;
        pos = (vertex == 0) ? float2(side, -1) :
              (vertex == 1) ? float2(-0.75 * side, -1) : float2(0, 0.75);
    }
    return float4(pos, g_pc.clip_z, 1);
}

[shader("fragment")]
float fs_fill_target() : SV_Target0 {
    return g_pc.value;
}

[shader("fragment")]
float fs_read_target(float4 pos : SV_Position) : SV_Target0 {
    return g_heap.textures[NonUniformResourceIndex(g_pc.texture_id)].Load(int3(int2(pos.xy), 0)).r;
}
