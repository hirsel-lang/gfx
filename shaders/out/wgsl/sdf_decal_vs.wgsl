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
@binding(1) @group(0) var<storage, read> hgfx_buf_base_0 : array<u32>;

@binding(0) @group(0) var<storage, read> hgfx_arena_0 : array<u32>;

struct CameraUbo_0
{
     view_proj_0 : mat4x4<f32>,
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

fn HgfxBuf_Load_0( this_1 : HgfxBuf_0,  off_1 : u32) -> CameraUbo_0
{
    var _S1 : u32 = HgfxBuf_addr_0(this_1, off_1);
    var _S2 : CameraUbo_0 = CameraUbo_0( mat4x4<f32>(bitcast<f32>(hgfx_arena_0[(_S1)/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(16))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(32))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(48))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(20))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(36))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(52))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(8))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(24))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(40))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(56))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(12))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(28))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(44))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(60))/4])) );
    return _S2;
}

struct SdfDecal_0
{
     origin_0 : vec3<f32>,
     normal_offset_0 : f32,
     edge_u_0 : vec3<f32>,
     color_rgba_0 : u32,
     edge_v_0 : vec3<f32>,
     edge_threshold_0 : f32,
     uv_rect_0 : vec4<f32>,
     edge_softness_0 : f32,
     flags_0 : u32,
     pad0_1 : u32,
     pad1_1 : u32,
};

fn HgfxBuf_Load_1( this_2 : HgfxBuf_0,  off_2 : u32) -> SdfDecal_0
{
    var _S3 : u32 = HgfxBuf_addr_0(this_2, off_2);
    var _S4 : SdfDecal_0 = SdfDecal_0( vec3<f32>(bitcast<f32>(hgfx_arena_0[(_S3)/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(8))/4])), bitcast<f32>(hgfx_arena_0[(_S3 + u32(12))/4]), vec3<f32>(bitcast<f32>(hgfx_arena_0[(_S3 + u32(16))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(20))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(24))/4])), hgfx_arena_0[(_S3 + u32(28))/4], vec3<f32>(bitcast<f32>(hgfx_arena_0[(_S3 + u32(32))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(36))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(40))/4])), bitcast<f32>(hgfx_arena_0[(_S3 + u32(44))/4]), vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S3 + u32(48))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(52))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(56))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(60))/4])), bitcast<f32>(hgfx_arena_0[(_S3 + u32(64))/4]), hgfx_arena_0[(_S3 + u32(68))/4], hgfx_arena_0[(_S3 + u32(72))/4], hgfx_arena_0[(_S3 + u32(76))/4] );
    return _S4;
}

fn HgfxBuf_x24init_0( base_1 : u32) -> HgfxBuf_0
{
    var _S5 : HgfxBuf_0;
    _S5.base_0 = base_1;
    return _S5;
}

fn HgfxBufTable_operatorx5Bx5D_get_0( i_0 : u32) -> HgfxBuf_0
{
    return HgfxBuf_x24init_0(hgfx_buf_base_0[i_0]);
}

struct SdfDecalVsOut_0
{
    @builtin(position) clip_pos_0 : vec4<f32>,
    @location(0) uv_0 : vec2<f32>,
    @location(2) color_0 : vec4<f32>,
    @location(1) sdf_param_0 : vec2<f32>,
};

@vertex
fn vs_sdf_decal(@builtin(vertex_index) vertex_id_0 : u32, @builtin(instance_index) instance_id_0 : u32) -> SdfDecalVsOut_0
{
    var o_0 : SdfDecalVsOut_0;
    var d_0 : SdfDecal_0 = HgfxBuf_Load_1(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.decal_buf_id_0), instance_id_0 * u32(80));
    var c_0 : u32 = (vertex_id_0 & (u32(3)));
    var _S6 : bool;
    if(c_0 == u32(1))
    {
        _S6 = true;
    }
    else
    {
        _S6 = c_0 == u32(2);
    }
    var su_0 : f32;
    if(_S6)
    {
        su_0 = 1.0f;
    }
    else
    {
        su_0 = 0.0f;
    }
    if(c_0 == u32(2))
    {
        _S6 = true;
    }
    else
    {
        _S6 = c_0 == u32(3);
    }
    var sv_0 : f32;
    if(_S6)
    {
        sv_0 = 1.0f;
    }
    else
    {
        sv_0 = 0.0f;
    }
    var world_pos_0 : vec3<f32> = d_0.origin_0 + d_0.edge_u_0 * vec3<f32>(su_0) + d_0.edge_v_0 * vec3<f32>(sv_0) + normalize(cross(d_0.edge_u_0, d_0.edge_v_0)) * vec3<f32>(d_0.normal_offset_0);
    o_0.clip_pos_0 = (((vec4<f32>(world_pos_0, 1.0f)) * (HgfxBuf_Load_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.camera_ubo_id_0), g_pc_0.camera_ubo_off_0).view_proj_0)));
    o_0.uv_0 = vec2<f32>(mix(d_0.uv_rect_0.x, d_0.uv_rect_0.z, su_0), mix(d_0.uv_rect_0.y, d_0.uv_rect_0.w, sv_0));
    o_0.color_0 = vec4<f32>(f32(((d_0.color_rgba_0) & (u32(255)))) / 255.0f, f32(((((d_0.color_rgba_0) >> (u32(8)))) & (u32(255)))) / 255.0f, f32(((((d_0.color_rgba_0) >> (u32(16)))) & (u32(255)))) / 255.0f, f32(((((d_0.color_rgba_0) >> (u32(24)))) & (u32(255)))) / 255.0f);
    o_0.sdf_param_0 = vec2<f32>(d_0.edge_threshold_0, d_0.edge_softness_0);
    return o_0;
}

