diagnostic(off, derivative_uniformity);
requires immediate_address_space;
struct MeshPush_std430_0
{
    @align(4) vertex_buf_id_0 : u32,
    @align(4) instance_buf_id_0 : u32,
    @align(4) camera_ubo_buf_id_0 : u32,
    @align(4) camera_ubo_offset_0 : u32,
    @align(4) sun_dir_x_0 : f32,
    @align(4) sun_dir_y_0 : f32,
    @align(4) sun_dir_z_0 : f32,
    @align(4) ambient_0 : f32,
};

var<immediate> g_pc_0 : MeshPush_std430_0;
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

fn HgfxBuf_Load_1( this_2 : HgfxBuf_0,  off_2 : u32) -> u32
{
    return hgfx_arena_0[(HgfxBuf_addr_0(this_2, off_2))/4];
}

fn HgfxBuf_Load_2( this_3 : HgfxBuf_0,  off_3 : u32) -> vec4<f32>
{
    var _S3 : u32 = HgfxBuf_addr_0(this_3, off_3);
    return vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S3)/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(8))/4]), bitcast<f32>(hgfx_arena_0[(_S3 + u32(12))/4]));
}

fn HgfxBuf_Load_3( this_4 : HgfxBuf_0,  off_4 : u32) -> vec3<f32>
{
    var _S4 : u32 = HgfxBuf_addr_0(this_4, off_4);
    return vec3<f32>(bitcast<f32>(hgfx_arena_0[(_S4)/4]), bitcast<f32>(hgfx_arena_0[(_S4 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S4 + u32(8))/4]));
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

struct MeshVsOut_0
{
    @builtin(position) clip_pos_0 : vec4<f32>,
    @interpolate(flat) @location(0) color_0 : vec3<f32>,
};

@vertex
fn vs_mesh(@builtin(vertex_index) vertex_id_0 : u32, @builtin(instance_index) instance_id_0 : u32) -> MeshVsOut_0
{
    var o_0 : MeshVsOut_0;
    var _S6 : HgfxBuf_0 = HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.vertex_buf_id_0);
    var _S7 : HgfxBuf_0 = HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.instance_buf_id_0);
    var _S8 : u32 = vertex_id_0 * u32(24);
    var pos_0 : vec3<f32> = HgfxBuf_Load_3(_S6, _S8);
    var nrm_0 : vec3<f32> = HgfxBuf_Load_3(_S6, _S8 + u32(12));
    var base_2 : u32 = instance_id_0 * u32(64);
    var r0_0 : vec4<f32> = HgfxBuf_Load_2(_S7, base_2);
    var r1_0 : vec4<f32> = HgfxBuf_Load_2(_S7, base_2 + u32(16));
    var r2_0 : vec4<f32> = HgfxBuf_Load_2(_S7, base_2 + u32(32));
    var color_1 : u32 = HgfxBuf_Load_1(_S7, base_2 + u32(48));
    var world_pos_0 : vec3<f32> = vec3<f32>(dot(r0_0.xyz, pos_0) + r0_0.w, dot(r1_0.xyz, pos_0) + r1_0.w, dot(r2_0.xyz, pos_0) + r2_0.w);
    var a0_0 : vec3<f32> = vec3<f32>(r0_0.x, r1_0.x, r2_0.x);
    var a1_0 : vec3<f32> = vec3<f32>(r0_0.y, r1_0.y, r2_0.y);
    var a2_0 : vec3<f32> = vec3<f32>(r0_0.z, r1_0.z, r2_0.z);
    var c0_0 : vec3<f32> = cross(a1_0, a2_0);
    var _S9 : vec3<f32> = normalize(c0_0 * vec3<f32>(nrm_0.x) + cross(a2_0, a0_0) * vec3<f32>(nrm_0.y) + cross(a0_0, a1_0) * vec3<f32>(nrm_0.z));
    var _S10 : f32;
    if(((dot(a0_0, c0_0)) < 0.0f))
    {
        _S10 = -1.0f;
    }
    else
    {
        _S10 = 1.0f;
    }
    var n_0 : vec3<f32> = _S9 * vec3<f32>(_S10);
    o_0.clip_pos_0 = (((vec4<f32>(world_pos_0, 1.0f)) * (HgfxBuf_Load_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.camera_ubo_buf_id_0), g_pc_0.camera_ubo_offset_0).view_proj_0)));
    o_0.color_0 = saturate(vec3<f32>(f32((((color_1 >> (u32(0)))) & (u32(255)))) / 255.0f, f32((((color_1 >> (u32(8)))) & (u32(255)))) / 255.0f, f32((((color_1 >> (u32(16)))) & (u32(255)))) / 255.0f) * vec3<f32>((g_pc_0.ambient_0 + (1.0f - g_pc_0.ambient_0) * max(dot(n_0, normalize(vec3<f32>(g_pc_0.sun_dir_x_0, g_pc_0.sun_dir_y_0, g_pc_0.sun_dir_z_0))), 0.0f))));
    return o_0;
}

