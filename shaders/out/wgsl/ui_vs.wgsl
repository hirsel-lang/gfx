diagnostic(off, derivative_uniformity);
requires immediate_address_space;
struct UiPush_std430_0
{
    @align(4) vertex_buf_id_0 : u32,
    @align(4) texture_id_0 : u32,
    @align(4) sampler_id_0 : u32,
    @align(4) inv_screen_w_0 : f32,
    @align(4) inv_screen_h_0 : f32,
};

var<immediate> g_pc_0 : UiPush_std430_0;
@binding(1) @group(0) var<storage, read> hgfx_buf_base_0 : array<u32>;

@binding(0) @group(0) var<storage, read> hgfx_arena_0 : array<u32>;

struct UiVertex_0
{
     pos_0 : vec2<f32>,
     uv_0 : vec2<f32>,
     color_rgba_0 : u32,
     flags_0 : u32,
};

struct HgfxBuf_0
{
     base_0 : u32,
};

fn HgfxBuf_addr_0( this_0 : HgfxBuf_0,  off_0 : u32) -> u32
{
    var b_0 : u32;
    if((((this_0.base_0) & (u32(2147483648)))) != u32(0))
    {
        b_0 = hgfx_buf_base_0[i32(0)] + (((this_0.base_0) & (u32(2147483647))));
    }
    else
    {
        b_0 = this_0.base_0;
    }
    return b_0 + off_0;
}

fn HgfxBuf_Load_0( this_1 : HgfxBuf_0,  off_1 : u32) -> UiVertex_0
{
    var _S1 : u32 = HgfxBuf_addr_0(this_1, off_1);
    var _S2 : UiVertex_0 = UiVertex_0( vec2<f32>(bitcast<f32>(hgfx_arena_0[(_S1)/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(4))/4])), vec2<f32>(bitcast<f32>(hgfx_arena_0[(_S1 + u32(8))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(12))/4])), hgfx_arena_0[(_S1 + u32(16))/4], hgfx_arena_0[(_S1 + u32(20))/4] );
    return _S2;
}

fn HgfxBuf_x24init_0( base_1 : u32) -> HgfxBuf_0
{
    var _S3 : HgfxBuf_0;
    _S3.base_0 = base_1;
    return _S3;
}

fn HgfxBufTable_operatorx5Bx5D_get_0( i_0 : u32) -> HgfxBuf_0
{
    return HgfxBuf_x24init_0(hgfx_buf_base_0[i_0]);
}

struct UiVsOut_0
{
    @builtin(position) pos_1 : vec4<f32>,
    @location(0) uv_1 : vec2<f32>,
    @location(3) color_0 : vec4<f32>,
    @interpolate(flat) @location(1) mode_0 : u32,
    @interpolate(flat) @location(2) px_range_0 : f32,
    @interpolate(flat) @location(4) ring_inner_color_0 : vec4<f32>,
    @interpolate(flat) @location(5) ring_outer_color_0 : vec4<f32>,
    @interpolate(flat) @location(6) ring_radii_0 : vec2<f32>,
};

@vertex
fn vs_ui(@builtin(vertex_index) vertex_id_0 : u32) -> UiVsOut_0
{
    var v_0 : UiVertex_0 = HgfxBuf_Load_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.vertex_buf_id_0), vertex_id_0 * u32(24));
    var o_0 : UiVsOut_0;
    o_0.pos_1 = vec4<f32>(v_0.pos_0.x * g_pc_0.inv_screen_w_0 * 2.0f - 1.0f, 1.0f - v_0.pos_0.y * g_pc_0.inv_screen_h_0 * 2.0f, 0.0f, 1.0f);
    o_0.uv_1 = v_0.uv_0;
    o_0.color_0 = vec4<f32>(f32(((((v_0.color_rgba_0) >> (u32(0)))) & (u32(255)))) / 255.0f, f32(((((v_0.color_rgba_0) >> (u32(8)))) & (u32(255)))) / 255.0f, f32(((((v_0.color_rgba_0) >> (u32(16)))) & (u32(255)))) / 255.0f, f32(((((v_0.color_rgba_0) >> (u32(24)))) & (u32(255)))) / 255.0f);
    var _S4 : u32 = ((v_0.flags_0) & (u32(3)));
    o_0.mode_0 = _S4;
    o_0.px_range_0 = f32(((v_0.flags_0) >> (u32(16)))) / 256.0f;
    const _S5 : vec4<f32> = vec4<f32>(0.0f, 0.0f, 0.0f, 0.0f);
    o_0.ring_inner_color_0 = _S5;
    o_0.ring_outer_color_0 = _S5;
    o_0.ring_radii_0 = vec2<f32>(0.0f, 0.0f);
    if(_S4 == u32(3))
    {
        var p_0 : UiVertex_0 = HgfxBuf_Load_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.vertex_buf_id_0), ((vertex_id_0 ^ (u32(1)))) * u32(24));
        var odd_0 : bool = ((vertex_id_0 & (u32(1)))) != u32(0);
        var vi_0 : UiVertex_0;
        if(odd_0)
        {
            vi_0 = p_0;
        }
        else
        {
            vi_0 = v_0;
        }
        var vo_0 : UiVertex_0;
        if(odd_0)
        {
            vo_0 = v_0;
        }
        else
        {
            vo_0 = p_0;
        }
        o_0.ring_inner_color_0 = vec4<f32>(f32(((((vi_0.color_rgba_0) >> (u32(0)))) & (u32(255)))) / 255.0f, f32(((((vi_0.color_rgba_0) >> (u32(8)))) & (u32(255)))) / 255.0f, f32(((((vi_0.color_rgba_0) >> (u32(16)))) & (u32(255)))) / 255.0f, f32(((((vi_0.color_rgba_0) >> (u32(24)))) & (u32(255)))) / 255.0f);
        o_0.ring_outer_color_0 = vec4<f32>(f32(((((vo_0.color_rgba_0) >> (u32(0)))) & (u32(255)))) / 255.0f, f32(((((vo_0.color_rgba_0) >> (u32(8)))) & (u32(255)))) / 255.0f, f32(((((vo_0.color_rgba_0) >> (u32(16)))) & (u32(255)))) / 255.0f, f32(((((vo_0.color_rgba_0) >> (u32(24)))) & (u32(255)))) / 255.0f);
        o_0.ring_radii_0 = vec2<f32>((bitcast<f32>((((vi_0.flags_0) & (u32(4294967292)))))), (bitcast<f32>((((vo_0.flags_0) & (u32(4294967292)))))));
    }
    return o_0;
}

