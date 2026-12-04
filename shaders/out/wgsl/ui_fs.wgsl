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
@binding(2) @group(0) var<storage, read> hgfx_tex_slot_0 : array<u32>;

@binding(3) @group(0) var hgfx_t0_0 : texture_2d<f32>;

@binding(11) @group(0) var hgfx_s0_0 : sampler;

@binding(4) @group(0) var hgfx_t1_0 : texture_2d<f32>;

@binding(5) @group(0) var hgfx_t2_0 : texture_2d<f32>;

@binding(6) @group(0) var hgfx_t3_0 : texture_2d<f32>;

@binding(7) @group(0) var hgfx_t4_0 : texture_2d<f32>;

@binding(8) @group(0) var hgfx_t5_0 : texture_2d<f32>;

@binding(9) @group(0) var hgfx_t6_0 : texture_2d<f32>;

@binding(10) @group(0) var hgfx_t7_0 : texture_2d<f32>;

@binding(12) @group(0) var hgfx_s1_0 : sampler;

struct HgfxTex_0
{
     id_0 : u32,
};

struct HgfxSampler_0
{
     id_1 : u32,
};

fn HgfxTex_Sample_0( this_0 : HgfxTex_0,  s_0 : HgfxSampler_0,  uv_0 : vec2<f32>) -> vec4<f32>
{
    if((s_0.id_1) == u32(0))
    {
        switch(hgfx_tex_slot_0[this_0.id_0])
        {
        case u32(0):
            {
                return (textureSample((hgfx_t0_0), (hgfx_s0_0), (uv_0)));
            }
        case u32(1):
            {
                return (textureSample((hgfx_t1_0), (hgfx_s0_0), (uv_0)));
            }
        case u32(2):
            {
                return (textureSample((hgfx_t2_0), (hgfx_s0_0), (uv_0)));
            }
        case u32(3):
            {
                return (textureSample((hgfx_t3_0), (hgfx_s0_0), (uv_0)));
            }
        case u32(4):
            {
                return (textureSample((hgfx_t4_0), (hgfx_s0_0), (uv_0)));
            }
        case u32(5):
            {
                return (textureSample((hgfx_t5_0), (hgfx_s0_0), (uv_0)));
            }
        case u32(6):
            {
                return (textureSample((hgfx_t6_0), (hgfx_s0_0), (uv_0)));
            }
        default :
            {
                return (textureSample((hgfx_t7_0), (hgfx_s0_0), (uv_0)));
            }
        }
    }
    switch(hgfx_tex_slot_0[this_0.id_0])
    {
    case u32(0):
        {
            return (textureSample((hgfx_t0_0), (hgfx_s1_0), (uv_0)));
        }
    case u32(1):
        {
            return (textureSample((hgfx_t1_0), (hgfx_s1_0), (uv_0)));
        }
    case u32(2):
        {
            return (textureSample((hgfx_t2_0), (hgfx_s1_0), (uv_0)));
        }
    case u32(3):
        {
            return (textureSample((hgfx_t3_0), (hgfx_s1_0), (uv_0)));
        }
    case u32(4):
        {
            return (textureSample((hgfx_t4_0), (hgfx_s1_0), (uv_0)));
        }
    case u32(5):
        {
            return (textureSample((hgfx_t5_0), (hgfx_s1_0), (uv_0)));
        }
    case u32(6):
        {
            return (textureSample((hgfx_t6_0), (hgfx_s1_0), (uv_0)));
        }
    default :
        {
            return (textureSample((hgfx_t7_0), (hgfx_s1_0), (uv_0)));
        }
    }
}

fn HgfxTex_x24init_0( id_2 : u32) -> HgfxTex_0
{
    var _S1 : HgfxTex_0;
    _S1.id_0 = id_2;
    return _S1;
}

fn HgfxTexTable_operatorx5Bx5D_get_0( i_0 : u32) -> HgfxTex_0
{
    return HgfxTex_x24init_0(i_0);
}

fn HgfxSampler_x24init_0( id_3 : u32) -> HgfxSampler_0
{
    var _S2 : HgfxSampler_0;
    _S2.id_1 = id_3;
    return _S2;
}

fn HgfxSmpTable_operatorx5Bx5D_get_0( i_1 : u32) -> HgfxSampler_0
{
    return HgfxSampler_x24init_0(i_1);
}

struct pixelOutput_0
{
    @location(0) output_0 : vec4<f32>,
};

struct pixelInput_0
{
    @location(0) uv_1 : vec2<f32>,
    @location(3) color_0 : vec4<f32>,
    @interpolate(flat) @location(1) mode_0 : u32,
    @interpolate(flat) @location(2) px_range_0 : f32,
};

@fragment
fn fs_ui( _S3 : pixelInput_0, @builtin(position) pos_0 : vec4<f32>) -> pixelOutput_0
{
    var _S4 : HgfxTex_0 = HgfxTexTable_operatorx5Bx5D_get_0(g_pc_0.texture_id_0);
    var s_1 : vec4<f32> = HgfxTex_Sample_0(_S4, HgfxSmpTable_operatorx5Bx5D_get_0(g_pc_0.sampler_id_0), _S3.uv_1);
    if((_S3.mode_0) != u32(1))
    {
        var _S5 : pixelOutput_0 = pixelOutput_0( _S3.color_0 * s_1 );
        return _S5;
    }
    var w_0 : f32 = 0.5f / max(_S3.px_range_0, 1.0f);
    var _S6 : pixelOutput_0 = pixelOutput_0( vec4<f32>(_S3.color_0.xyz, _S3.color_0.w * smoothstep(0.5f - w_0, 0.5f + w_0, s_1.x)) );
    return _S6;
}

