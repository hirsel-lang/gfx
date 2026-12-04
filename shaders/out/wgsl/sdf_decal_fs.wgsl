diagnostic(off, derivative_uniformity);
requires immediate_address_space;
struct SdfDecalPush_std430_0
{
    @align(4) decal_buf_id_0 : u32,
    @align(4) atlas_tex_id_0 : u32,
    @align(4) sampler_id_0 : u32,
    @align(4) camera_ubo_id_0 : u32,
    @align(4) camera_ubo_off_0 : u32,
    @align(4) first_decal_0 : u32,
    @align(4) pad0_0 : u32,
    @align(4) pad1_0 : u32,
};

var<immediate> g_pc_0 : SdfDecalPush_std430_0;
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
    @location(2) color_0 : vec4<f32>,
    @location(1) sdf_param_0 : vec2<f32>,
};

@fragment
fn fs_sdf_decal( _S3 : pixelInput_0, @builtin(position) clip_pos_0 : vec4<f32>) -> pixelOutput_0
{
    var _S4 : HgfxTex_0 = HgfxTexTable_operatorx5Bx5D_get_0(g_pc_0.atlas_tex_id_0);
    var sdf_0 : f32 = HgfxTex_Sample_0(_S4, HgfxSmpTable_operatorx5Bx5D_get_0(g_pc_0.sampler_id_0), _S3.uv_1).x;
    var _S5 : f32 = _S3.sdf_param_0.y;
    var w_0 : f32;
    if((_S5 > 0.0f))
    {
        w_0 = _S5;
    }
    else
    {
        w_0 = max((fwidth((sdf_0))) * 0.75f, 0.0010000000474974513f);
    }
    var _S6 : f32 = _S3.sdf_param_0.x;
    var _S7 : pixelOutput_0 = pixelOutput_0( vec4<f32>(_S3.color_0.xyz, saturate(_S3.color_0.w * smoothstep(_S6 - w_0, _S6 + w_0, sdf_0))) );
    return _S7;
}

