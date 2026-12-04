diagnostic(off, derivative_uniformity);
requires immediate_address_space;
struct CullPush_std430_0
{
    @align(4) blocks_buf_id_0 : u32,
    @align(4) cull_ubo_buf_id_0 : u32,
    @align(4) visible_buf_id_0 : u32,
    @align(4) indirect_buf_id_0 : u32,
    @align(4) block_count_0 : u32,
    @align(4) pad0_0 : u32,
    @align(4) pad1_0 : u32,
    @align(4) pad2_0 : u32,
};

var<immediate> g_pc_0 : CullPush_std430_0;
@binding(1) @group(0) var<storage, read> hgfx_buf_base_0 : array<u32>;

@binding(0) @group(0) var<storage, read_write> hgfx_arena_0 : array<u32>;

@binding(13) @group(0) var<storage, read_write> hgfx_arena_atomic_0 : array<atomic<u32>>;

struct HgfxBuf_0
{
     base_0 : u32,
};

struct VisibleBlock_0
{
     quad_offset_0 : u32,
     quad_count_0 : u32,
     chunk_x_0 : i32,
     chunk_y_0 : i32,
     chunk_z_0 : i32,
     face_dir_0 : u32,
     pad0_1 : u32,
     pad1_1 : u32,
};

fn HgfxBuf_Store_0( this_0 : HgfxBuf_0,  off_0 : u32,  v_0 : VisibleBlock_0)
{
    var _S1 : u32 = this_0.base_0 + off_0;
    hgfx_arena_0[(_S1)/4] = v_0.quad_offset_0;
    hgfx_arena_0[(_S1 + u32(4))/4] = v_0.quad_count_0;
    hgfx_arena_0[(_S1 + u32(8))/4] = bitcast<u32>(v_0.chunk_x_0);
    hgfx_arena_0[(_S1 + u32(12))/4] = bitcast<u32>(v_0.chunk_y_0);
    hgfx_arena_0[(_S1 + u32(16))/4] = bitcast<u32>(v_0.chunk_z_0);
    hgfx_arena_0[(_S1 + u32(20))/4] = v_0.face_dir_0;
    hgfx_arena_0[(_S1 + u32(24))/4] = v_0.pad0_1;
    hgfx_arena_0[(_S1 + u32(28))/4] = v_0.pad1_1;
    return;
}

struct CullUniforms_0
{
     planes_0 : array<vec4<f32>, i32(6)>,
     cam_pos_0 : vec4<f32>,
     block_count_1 : u32,
     pad0_2 : u32,
     pad1_2 : u32,
     pad2_1 : u32,
};

fn HgfxBuf_Load_0( this_1 : HgfxBuf_0,  off_1 : u32) -> CullUniforms_0
{
    var _S2 : u32 = this_1.base_0 + off_1;
    var _S3 : array<vec4<f32>, i32(6)> = array<vec4<f32>, i32(6)>( vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2)/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(8))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(12))/4])), vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2 + u32(16))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(20))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(24))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(28))/4])), vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2 + u32(32))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(36))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(40))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(44))/4])), vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2 + u32(48))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(52))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(56))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(60))/4])), vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2 + u32(64))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(68))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(72))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(76))/4])), vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2 + u32(80))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(84))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(88))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(92))/4])) );
    var _S4 : CullUniforms_0 = CullUniforms_0( _S3, vec4<f32>(bitcast<f32>(hgfx_arena_0[(_S2 + u32(96))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(100))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(104))/4]), bitcast<f32>(hgfx_arena_0[(_S2 + u32(108))/4])), hgfx_arena_0[(_S2 + u32(112))/4], hgfx_arena_0[(_S2 + u32(116))/4], hgfx_arena_0[(_S2 + u32(120))/4], hgfx_arena_0[(_S2 + u32(124))/4] );
    return _S4;
}

struct BlockDesc_0
{
     aabb_min_0 : vec3<f32>,
     quad_offset_1 : u32,
     aabb_max_0 : vec3<f32>,
     quad_count_and_dir_0 : u32,
     chunk_origin_0 : vec3<i32>,
     flags_0 : u32,
};

fn HgfxBuf_Load_1( this_2 : HgfxBuf_0,  off_2 : u32) -> BlockDesc_0
{
    var _S5 : u32 = this_2.base_0 + off_2;
    var _S6 : BlockDesc_0 = BlockDesc_0( vec3<f32>(bitcast<f32>(hgfx_arena_0[(_S5)/4]), bitcast<f32>(hgfx_arena_0[(_S5 + u32(4))/4]), bitcast<f32>(hgfx_arena_0[(_S5 + u32(8))/4])), hgfx_arena_0[(_S5 + u32(12))/4], vec3<f32>(bitcast<f32>(hgfx_arena_0[(_S5 + u32(16))/4]), bitcast<f32>(hgfx_arena_0[(_S5 + u32(20))/4]), bitcast<f32>(hgfx_arena_0[(_S5 + u32(24))/4])), hgfx_arena_0[(_S5 + u32(28))/4], vec3<i32>(bitcast<i32>(hgfx_arena_0[(_S5 + u32(32))/4]), bitcast<i32>(hgfx_arena_0[(_S5 + u32(36))/4]), bitcast<i32>(hgfx_arena_0[(_S5 + u32(40))/4])), hgfx_arena_0[(_S5 + u32(44))/4] );
    return _S6;
}

var<workgroup> gs_group_count_0 : atomic<u32>;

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

fn face_visible_0( face_dir_1 : u32,  bmin_0 : vec3<f32>,  bmax_0 : vec3<f32>,  cam_pos_1 : vec3<f32>) -> bool
{
    if(face_dir_1 == u32(0))
    {
        return ((cam_pos_1.y) >= (bmin_0.y));
    }
    if(face_dir_1 == u32(1))
    {
        return ((cam_pos_1.y) <= (bmax_0.y));
    }
    if(face_dir_1 == u32(2))
    {
        return ((cam_pos_1.x) >= (bmin_0.x));
    }
    if(face_dir_1 == u32(3))
    {
        return ((cam_pos_1.x) <= (bmax_0.x));
    }
    if(face_dir_1 == u32(4))
    {
        return ((cam_pos_1.z) >= (bmin_0.z));
    }
    if(face_dir_1 == u32(5))
    {
        return ((cam_pos_1.z) <= (bmax_0.z));
    }
    return true;
}

fn aabb_in_frustum_0( bmin_1 : vec3<f32>,  bmax_1 : vec3<f32>,  u_0 : CullUniforms_0) -> bool
{
    var i_1 : u32 = u32(0);
    loop
    {
        if((i_1 < u32(6)))
        {
        }
        else
        {
            break;
        }
        var _S8 : u32 = i_1;
        var _S9 : f32;
        if(((u_0.planes_0[i_1].x) >= 0.0f))
        {
            _S9 = bmax_1.x;
        }
        else
        {
            _S9 = bmin_1.x;
        }
        var _S10 : f32;
        if(((u_0.planes_0[_S8].y) >= 0.0f))
        {
            _S10 = bmax_1.y;
        }
        else
        {
            _S10 = bmin_1.y;
        }
        var _S11 : f32;
        if(((u_0.planes_0[_S8].z) >= 0.0f))
        {
            _S11 = bmax_1.z;
        }
        else
        {
            _S11 = bmin_1.z;
        }
        if(((dot(u_0.planes_0[_S8].xyz, vec3<f32>(_S9, _S10, _S11)) + u_0.planes_0[_S8].w) < 0.0f))
        {
            return false;
        }
        i_1 = i_1 + u32(1);
    }
    return true;
}

fn HgfxBuf_word_0( this_3 : HgfxBuf_0,  off_3 : u32) -> u32
{
    return (((((this_3.base_0) & (u32(2147483647)))) + off_3) >> (u32(2)));
}

fn HgfxBuf_InterlockedAdd_0( this_4 : HgfxBuf_0,  off_4 : u32,  v_1 : u32,  orig_0 : ptr<function, u32>)
{
    var _S12 : u32 = atomicAdd(&(hgfx_arena_atomic_0[HgfxBuf_word_0(this_4, off_4)]), v_1);
    (*orig_0) = _S12;
    return;
}

fn HgfxBuf_atomic_region_0( this_5 : HgfxBuf_0) -> bool
{
    return (((this_5.base_0) & (u32(2147483648)))) != u32(0);
}

fn HgfxBuf_Store_1( this_6 : HgfxBuf_0,  off_5 : u32,  v_2 : u32)
{
    if(HgfxBuf_atomic_region_0(this_6))
    {
        atomicStore(&(hgfx_arena_atomic_0[HgfxBuf_word_0(this_6, off_5)]), v_2);
        return;
    }
    hgfx_arena_0[(this_6.base_0 + off_5)/4] = v_2;
    return;
}

var<workgroup> gs_group_base_0 : u32;

@compute
@workgroup_size(64, 1, 1)
fn cs_voxel_cull(@builtin(global_invocation_id) tid_0 : vec3<u32>, @builtin(local_invocation_index) gtid_0 : u32)
{
    var _S13 : bool = gtid_0 == u32(0);
    if(_S13)
    {
        atomicStore(&(gs_group_count_0), u32(0));
    }
    workgroupBarrier();
    var idx_0 : u32 = tid_0.x;
    var _S14 : vec3<f32> = vec3<f32>(0.0f);
    var _S15 : vec3<i32> = vec3<i32>(i32(0));
    var keep_0 : bool;
    var blk_0 : BlockDesc_0;
    var quad_count_1 : u32;
    var face_dir_2 : u32;
    if((idx_0 < (g_pc_0.block_count_0)))
    {
        var blk_1 : BlockDesc_0 = HgfxBuf_Load_1(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.blocks_buf_id_0), idx_0 * u32(48));
        var u_1 : CullUniforms_0 = HgfxBuf_Load_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.cull_ubo_buf_id_0), u32(0));
        var quad_count_2 : u32 = ((blk_1.quad_count_and_dir_0) & (u32(255)));
        var face_dir_3 : u32 = ((((blk_1.quad_count_and_dir_0) >> (u32(8)))) & (u32(7)));
        if((quad_count_2 > u32(0)))
        {
            keep_0 = face_visible_0(face_dir_3, blk_1.aabb_min_0, blk_1.aabb_max_0, u_1.cam_pos_0.xyz);
        }
        else
        {
            keep_0 = false;
        }
        if(keep_0)
        {
            keep_0 = aabb_in_frustum_0(blk_1.aabb_min_0, blk_1.aabb_max_0, u_1);
        }
        else
        {
            keep_0 = false;
        }
        blk_0 = blk_1;
        quad_count_1 = quad_count_2;
        face_dir_2 = face_dir_3;
    }
    else
    {
        keep_0 = false;
        blk_0.aabb_min_0 = _S14;
        blk_0.quad_offset_1 = u32(0);
        blk_0.aabb_max_0 = _S14;
        blk_0.quad_count_and_dir_0 = u32(0);
        blk_0.chunk_origin_0 = _S15;
        blk_0.flags_0 = u32(0);
        quad_count_1 = u32(0);
        face_dir_2 = u32(6);
    }
    var local_slot_0 : u32;
    if(keep_0)
    {
        var _S16 : u32 = atomicAdd(&(gs_group_count_0), u32(1));
        local_slot_0 = _S16;
    }
    else
    {
        local_slot_0 = u32(0);
    }
    workgroupBarrier();
    var _S17 : bool;
    if(_S13)
    {
        var _S18 : u32 = atomicLoad(&(gs_group_count_0));
        _S17 = (_S18 > u32(0));
    }
    else
    {
        _S17 = false;
    }
    if(_S17)
    {
        var prev_instances_0 : u32 = u32(0);
        var _S19 : HgfxBuf_0 = HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.indirect_buf_id_0);
        var _S20 : u32 = atomicLoad(&(gs_group_count_0));
        HgfxBuf_InterlockedAdd_0(_S19, u32(4), _S20 * u32(64), &(prev_instances_0));
        HgfxBuf_Store_1(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.indirect_buf_id_0), u32(0), u32(6));
        gs_group_base_0 = (prev_instances_0 >> (u32(6)));
    }
    workgroupBarrier();
    if(keep_0)
    {
        var out_slot_0 : u32 = gs_group_base_0 + local_slot_0;
        var vb_0 : VisibleBlock_0;
        vb_0.quad_offset_0 = blk_0.quad_offset_1;
        vb_0.quad_count_0 = quad_count_1;
        vb_0.chunk_x_0 = blk_0.chunk_origin_0.x;
        vb_0.chunk_y_0 = blk_0.chunk_origin_0.y;
        vb_0.chunk_z_0 = blk_0.chunk_origin_0.z;
        vb_0.face_dir_0 = face_dir_2;
        vb_0.pad0_1 = u32(0);
        vb_0.pad1_1 = u32(0);
        HgfxBuf_Store_0(HgfxBufTable_operatorx5Bx5D_get_0(g_pc_0.visible_buf_id_0), out_slot_0 * u32(32), vb_0);
    }
    return;
}

