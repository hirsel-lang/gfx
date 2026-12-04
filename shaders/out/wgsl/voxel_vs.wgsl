diagnostic(off, derivative_uniformity);
requires immediate_address_space;
struct VoxelPush_std430_0
{
    @align(4) visible_buf_id_0 : u32,
    @align(4) quad_pool_buf_id_0 : u32,
    @align(4) camera_ubo_buf_id_0 : u32,
    @align(4) camera_ubo_offset_0 : u32,
    @align(4) sun_dir_x_0 : f32,
    @align(4) sun_dir_y_0 : f32,
    @align(4) sun_dir_z_0 : f32,
    @align(4) ambient_scale_0 : f32,
    @align(4) palette_buf_id_0 : u32,
    @align(4) voxel_size_0 : f32,
};

var<immediate> g_pc_0 : VoxelPush_std430_0;
@binding(1) @group(0) var<storage, read> hgfx_buf_base_0 : array<u32>;

@binding(0) @group(0) var<storage, read> hgfx_arena_0 : array<u32>;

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

fn HgfxBuf_Load_0( this_1 : HgfxBuf_0,  off_1 : u32) -> u32
{
    return hgfx_arena_0[(HgfxBuf_addr_0(this_1, off_1))/4];
}

struct CameraUbo_0
{
     view_proj_0 : mat4x4<f32>,
};

fn HgfxBuf_Load_1( this_2 : HgfxBuf_0,  off_2 : u32) -> CameraUbo_0
{
    var _S1 : u32 = HgfxBuf_addr_0(this_2, off_2);
    var _S2 : CameraUbo_0 = CameraUbo_0( mat4x4<f32>(bitcast<f32>(hgfx_arena_0[(_S1)/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(16))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(32))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(48))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(20))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(36))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(52))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(8))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(24))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(40))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(56))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(12))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(28))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(44))/4]), bitcast<f32>(hgfx_arena_0[(_S1 + u32(60))/4])) );
    return _S2;
}

struct Quad8_0
{
     word0_0 : u32,
     word1_0 : u32,
};

fn HgfxBuf_Load_2( this_3 : HgfxBuf_0,  off_3 : u32) -> Quad8_0
{
    var _S3 : u32 = HgfxBuf_addr_0(this_3, off_3);
    var _S4 : Quad8_0 = Quad8_0( hgfx_arena_0[(_S3)/4], hgfx_arena_0[(_S3 + u32(4))/4] );
    return _S4;
}

struct VisibleBlock_0
{
     quad_offset_0 : u32,
     quad_count_0 : u32,
     chunk_x_0 : i32,
     chunk_y_0 : i32,
     chunk_z_0 : i32,
     face_dir_0 : u32,
     pad0_0 : u32,
     pad1_0 : u32,
};

fn HgfxBuf_Load_3( this_4 : HgfxBuf_0,  off_4 : u32) -> VisibleBlock_0
{
    var _S5 : u32 = HgfxBuf_addr_0(this_4, off_4);
    var _S6 : VisibleBlock_0 = VisibleBlock_0( hgfx_arena_0[(_S5)/4], hgfx_arena_0[(_S5 + u32(4))/4], bitcast<i32>(hgfx_arena_0[(_S5 + u32(8))/4]), bitcast<i32>(hgfx_arena_0[(_S5 + u32(12))/4]), bitcast<i32>(hgfx_arena_0[(_S5 + u32(16))/4]), hgfx_arena_0[(_S5 + u32(20))/4], hgfx_arena_0[(_S5 + u32(24))/4], hgfx_arena_0[(_S5 + u32(28))/4] );
    return _S6;
}

fn HgfxBuf_x24init_0( base_1 : u32) -> HgfxBuf_0
{
    var _S7 : HgfxBuf_0;
    _S7.base_0 = base_1;
    return _S7;
}

fn HgfxBufTable_operatorx5Bx5D_get_0( i_0 : u32) -> HgfxBuf_0
{
    return HgfxBuf_x24init_0(hgfx_buf_base_0[i_0]);
}

fn unpack_quad8_corner_0( q_0 : Quad8_0,  chunk_origin_0 : vec3<i32>,  local_corner_0 : u32,  out_normal_0 : ptr<function, vec3<f32>>,  out_ao_0 : ptr<function, f32>,  out_mat_id_0 : ptr<function, u32>,  out_sky_0 : ptr<function, f32>) -> vec3<f32>
{
    var x_0 : u32 = ((q_0.word0_0) & (u32(31)));
    var y_0 : u32 = ((((q_0.word0_0) >> (u32(5)))) & (u32(31)));
    var z_0 : u32 = ((((q_0.word0_0) >> (u32(10)))) & (u32(31)));
    var w_0 : u32 = (((((q_0.word0_0) >> (u32(15)))) & (u32(31)))) + u32(1);
    var h_0 : u32 = (((((q_0.word0_0) >> (u32(20)))) & (u32(31)))) + u32(1);
    var dir_0 : u32 = ((((q_0.word0_0) >> (u32(25)))) & (u32(7)));
    var ao0_0 : u32 = ((q_0.word1_0) & (u32(3)));
    var ao1_0 : u32 = ((((q_0.word1_0) >> (u32(2)))) & (u32(3)));
    var ao2_0 : u32 = ((((q_0.word1_0) >> (u32(4)))) & (u32(3)));
    var ao3_0 : u32 = ((((q_0.word1_0) >> (u32(6)))) & (u32(3)));
    (*out_mat_id_0) = ((((q_0.word1_0) >> (u32(8)))) & (u32(4095)));
    (*out_sky_0) = f32(((((q_0.word1_0) >> (u32(20)))) & (u32(15)))) / 15.0f;
    var flip_0 : u32;
    if(((ao0_0 + ao2_0) < (ao1_0 + ao3_0)))
    {
        flip_0 = u32(1);
    }
    else
    {
        flip_0 = u32(0);
    }
    var c_0 : u32 = ((local_corner_0 + flip_0) & (u32(3)));
    var _S8 : bool = c_0 == u32(1);
    var _S9 : bool;
    if(_S8)
    {
        _S9 = true;
    }
    else
    {
        _S9 = c_0 == u32(2);
    }
    var u_0 : f32;
    if(_S9)
    {
        u_0 = f32(w_0);
    }
    else
    {
        u_0 = 0.0f;
    }
    var _S10 : bool = c_0 == u32(2);
    if(_S10)
    {
        _S9 = true;
    }
    else
    {
        _S9 = c_0 == u32(3);
    }
    var v_0 : f32;
    if(_S9)
    {
        v_0 = f32(h_0);
    }
    else
    {
        v_0 = 0.0f;
    }
    var ao_val_0 : u32;
    if(c_0 == u32(0))
    {
        ao_val_0 = ao0_0;
    }
    else
    {
        if(_S8)
        {
            flip_0 = ao1_0;
        }
        else
        {
            if(_S10)
            {
                flip_0 = ao2_0;
            }
            else
            {
                flip_0 = ao3_0;
            }
        }
        ao_val_0 = flip_0;
    }
    (*out_ao_0) = 0.25f + 0.25f * f32(ao_val_0);
    var base_2 : vec3<f32> = vec3<f32>(f32(chunk_origin_0.x) + f32(x_0), f32(chunk_origin_0.y) + f32(y_0), f32(chunk_origin_0.z) + f32(z_0));
    var pos_0 : vec3<f32>;
    if(dir_0 == u32(0))
    {
        (*out_normal_0) = vec3<f32>(0.0f, 1.0f, 0.0f);
        pos_0 = base_2 + vec3<f32>(u_0, 1.0f, v_0);
    }
    else
    {
        if(dir_0 == u32(1))
        {
            (*out_normal_0) = vec3<f32>(0.0f, -1.0f, 0.0f);
            pos_0 = base_2 + vec3<f32>(u_0, 0.0f, f32(h_0) - v_0);
        }
        else
        {
            if(dir_0 == u32(2))
            {
                (*out_normal_0) = vec3<f32>(1.0f, 0.0f, 0.0f);
                pos_0 = base_2 + vec3<f32>(1.0f, v_0, u_0);
            }
            else
            {
                if(dir_0 == u32(3))
                {
                    (*out_normal_0) = vec3<f32>(-1.0f, 0.0f, 0.0f);
                    pos_0 = base_2 + vec3<f32>(0.0f, v_0, f32(w_0) - u_0);
                }
                else
                {
                    if(dir_0 == u32(4))
                    {
                        (*out_normal_0) = vec3<f32>(0.0f, 0.0f, 1.0f);
                        pos_0 = base_2 + vec3<f32>(u_0, v_0, 1.0f);
                    }
                    else
                    {
                        (*out_normal_0) = vec3<f32>(0.0f, 0.0f, -1.0f);
                        pos_0 = base_2 + vec3<f32>(f32(w_0) - u_0, v_0, 0.0f);
                    }
                }
            }
        }
    }
    return pos_0;
}

struct VsOut_0
{
    @builtin(position) clip_pos_0 : vec4<f32>,
    @location(0) color_0 : vec3<f32>,
    @location(1) alpha_0 : f32,
};

@vertex
fn vs_voxel(@builtin(vertex_index) vertex_id_0 : u32, @builtin(instance_index) instance_id_0 : u32) -> VsOut_0
{
    var o_0 : VsOut_0;
    var block_idx_0 : u32 = (instance_id_0 >> (u32(6)));
    var local_quad_0 : u32 = (instance_id_0 & (u32(63)));
    var vb_0 : VisibleBlock_0 = HgfxBuf_Load_3(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.visible_buf_id_0), block_idx_0 * u32(32));
    if((local_quad_0 >= (vb_0.quad_count_0)))
    {
        o_0.clip_pos_0 = vec4<f32>(0.0f, 0.0f, 0.0f, 1.0f);
        o_0.color_0 = vec3<f32>(0.0f, 0.0f, 0.0f);
        o_0.alpha_0 = 0.0f;
        return o_0;
    }
    var quad_index_0 : u32 = vb_0.quad_offset_0 + local_quad_0;
    var normal_0 : vec3<f32>;
    var ao_0 : f32;
    var mat_id_0 : u32;
    var sky_0 : f32;
    var _S11 : vec3<f32> = unpack_quad8_corner_0(HgfxBuf_Load_2(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.quad_pool_buf_id_0), quad_index_0 * u32(8)), vec3<i32>(vb_0.chunk_x_0, vb_0.chunk_y_0, vb_0.chunk_z_0), (vertex_id_0 & (u32(3))), &(normal_0), &(ao_0), &(mat_id_0), &(sky_0));
    var world_pos_0 : vec3<f32> = vec3<f32>(g_pc_0.voxel_size_0) * _S11;
    o_0.clip_pos_0 = (((vec4<f32>(world_pos_0, 1.0f)) * (HgfxBuf_Load_1(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.camera_ubo_buf_id_0), g_pc_0.camera_ubo_offset_0).view_proj_0)));
    var _S12 : u32 = HgfxBuf_Load_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.palette_buf_id_0), mat_id_0 * u32(4));
    o_0.color_0 = saturate(vec3<f32>(f32((((_S12 >> (u32(0)))) & (u32(255)))) / 255.0f, f32((((_S12 >> (u32(8)))) & (u32(255)))) / 255.0f, f32((((_S12 >> (u32(16)))) & (u32(255)))) / 255.0f) * vec3<f32>(((g_pc_0.ambient_scale_0 * (0.5f + 0.5f * sky_0) + 0.64999997615814209f * max(dot(normal_0, normalize(vec3<f32>(g_pc_0.sun_dir_x_0, g_pc_0.sun_dir_y_0, g_pc_0.sun_dir_z_0))), 0.0f)) * ao_0)));
    o_0.alpha_0 = 1.0f;
    return o_0;
}

