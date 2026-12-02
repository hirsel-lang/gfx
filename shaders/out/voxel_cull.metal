#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;

#line 46 "/tmp/hirsel-gfx-4227/shaders/voxel_cull.slang"
bool face_visible_0(uint face_dir_0, float3 bmin_0, float3 bmax_0, float3 cam_pos_0)
{

#line 47
    if(face_dir_0 == 0U)
    {

#line 47
        return (cam_pos_0.y) >= (bmin_0.y);
    }

#line 48
    if(face_dir_0 == 1U)
    {

#line 48
        return (cam_pos_0.y) <= (bmax_0.y);
    }

#line 49
    if(face_dir_0 == 2U)
    {

#line 49
        return (cam_pos_0.x) >= (bmin_0.x);
    }

#line 50
    if(face_dir_0 == 3U)
    {

#line 50
        return (cam_pos_0.x) <= (bmax_0.x);
    }

#line 51
    if(face_dir_0 == 4U)
    {

#line 51
        return (cam_pos_0.z) >= (bmin_0.z);
    }

#line 52
    if(face_dir_0 == 5U)
    {

#line 52
        return (cam_pos_0.z) <= (bmax_0.z);
    }

#line 53
    return true;
}


#line 53 "/tmp/hirsel-gfx-4227/shaders/common.slang"
struct CullUniforms_0
{
    array<float4, int(6)> planes_0;
    float4 cam_pos_1;
    uint block_count_0;
    uint pad0_0;
    uint pad1_0;
    uint pad2_0;
};


#line 31 "/tmp/hirsel-gfx-4227/shaders/voxel_cull.slang"
bool aabb_in_frustum_0(float3 bmin_1, float3 bmax_1, const CullUniforms_0 thread* u_0)
{

#line 31
    uint i_0 = 0U;

    for(;;)
    {

#line 33
        if(i_0 < 6U)
        {
        }
        else
        {

#line 33
            break;
        }

#line 33
        float4 _S1 = u_0->planes_0[i_0];

#line 33
        float _S2;


        if((u_0->planes_0[i_0].x) >= 0.0f)
        {

#line 36
            _S2 = bmax_1.x;

#line 36
        }
        else
        {

#line 36
            _S2 = bmin_1.x;

#line 36
        }

#line 36
        float _S3;
        if((_S1.y) >= 0.0f)
        {

#line 37
            _S3 = bmax_1.y;

#line 37
        }
        else
        {

#line 37
            _S3 = bmin_1.y;

#line 37
        }

#line 37
        float _S4;
        if((_S1.z) >= 0.0f)
        {

#line 38
            _S4 = bmax_1.z;

#line 38
        }
        else
        {

#line 38
            _S4 = bmin_1.z;

#line 38
        }
        if((dot(_S1.xyz, float3(_S2, _S3, _S4)) + _S1.w) < 0.0f)
        {

#line 40
            return false;
        }

#line 33
        i_0 = i_0 + 1U;

#line 33
    }

#line 43
    return true;
}


#line 12
struct CullPush_0
{
    uint blocks_buf_id_0;
    uint cull_ubo_buf_id_0;
    uint visible_buf_id_0;
    uint indirect_buf_id_0;
    uint block_count_1;
    uint pad0_1;
    uint pad1_1;
    uint pad2_1;
};


#line 6608 "hlsl.meta.slang"
struct _Array_default_RWByteAddressBuffer4096_0
{
    array<uint32_t device*, int(4096)> data_0;
};


#line 13 "/tmp/hirsel-gfx-4227/shaders/common.slang"
struct _Array_default_Texture2D4096_0
{
    array<texture2d<float, access::sample>, int(4096)> data_1;
};


#line 13
struct _Array_default_SamplerState32_0
{
    array<sampler, int(32)> data_2;
};


#line 13
struct BindlessHeap_default_0
{
    _Array_default_RWByteAddressBuffer4096_0 buffers_0;
    _Array_default_Texture2D4096_0 textures_0;
    _Array_default_SamplerState32_0 samplers_0;
};


#line 29 "/tmp/hirsel-gfx-4227/shaders/voxel_cull.slang"
struct KernelContext_0
{
    CullPush_0 constant* g_pc_0;
    BindlessHeap_default_0 constant* g_heap_0;
    uint threadgroup* gs_group_count_0;
    uint threadgroup* gs_group_base_0;
};


#line 26 "/tmp/hirsel-gfx-4227/shaders/common.slang"
struct BlockDesc_0
{
    float3 aabb_min_0;
    uint quad_offset_0;
    float3 aabb_max_0;
    uint quad_count_and_dir_0;
    int3 chunk_origin_0;
    uint flags_0;
};

struct VisibleBlock_0
{
    uint quad_offset_1;
    uint quad_count_0;
    int chunk_x_0;
    int chunk_y_0;
    int chunk_z_0;
    uint face_dir_1;
    uint pad0_2;
    uint pad1_2;
};


#line 58 "/tmp/hirsel-gfx-4227/shaders/voxel_cull.slang"
[[kernel]] void cs_voxel_cull(uint3 sv_groupthreadid_0 [[thread_position_in_threadgroup]], uint3 tid_0 [[thread_position_in_grid]], CullPush_0 constant* g_pc_1 [[buffer(0)]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]])
{

#line 58
    thread KernelContext_0 kernelContext_0;

#line 58
    (&kernelContext_0)->g_pc_0 = g_pc_1;

#line 58
    (&kernelContext_0)->g_heap_0 = g_heap_1;

#line 58
    threadgroup uint gs_group_count_1;

#line 58
    (&kernelContext_0)->gs_group_count_0 = &gs_group_count_1;

#line 58
    threadgroup uint gs_group_base_1;

#line 58
    (&kernelContext_0)->gs_group_base_0 = &gs_group_base_1;
    bool _S5 = ((sv_groupthreadid_0[int(2)] + sv_groupthreadid_0[int(1)]) * 64U + sv_groupthreadid_0[int(0)]) == 0U;

#line 59
    if(_S5)
    {

#line 60
        *(&kernelContext_0)->gs_group_count_0 = 0U;

#line 59
    }


    threadgroup_barrier(mem_flags::mem_threadgroup);

    uint idx_0 = tid_0.x;

    float3 _S6 = float3(0.0f) ;

#line 66
    int3 _S7 = int3(int(0)) ;

#line 66
    bool keep_0;

#line 66
    BlockDesc_0 blk_0;

#line 66
    uint quad_count_1;

#line 66
    uint face_dir_2;



    if(idx_0 < ((&kernelContext_0)->g_pc_0->block_count_1))
    {

#line 70
        uint32_t device* _S8 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->blocks_buf_id_0];
        uint _S9 = idx_0 * 48U;

#line 71
        float3 _S10 = float3(as_type<float>(_S8[(_S9)>>2]), as_type<float>(_S8[(_S9 + 4U)>>2]), as_type<float>(_S8[(_S9 + 8U)>>2]));

#line 71
        uint _S11 = as_type<uint>(_S8[(_S9 + 12U)>>2]);

#line 71
        float3 _S12 = float3(as_type<float>(_S8[(_S9 + 16U)>>2]), as_type<float>(_S8[(_S9 + 20U)>>2]), as_type<float>(_S8[(_S9 + 24U)>>2]));

#line 71
        uint _S13 = as_type<uint>(_S8[(_S9 + 28U)>>2]);

#line 71
        int3 _S14 = int3(as_type<int>(_S8[(_S9 + 32U)>>2]), as_type<int>(_S8[(_S9 + 36U)>>2]), as_type<int>(_S8[(_S9 + 40U)>>2]));

#line 71
        uint _S15 = as_type<uint>(_S8[(_S9 + 44U)>>2]);

#line 71
        uint32_t device* _S16 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->cull_ubo_buf_id_0];

#line 71
        array<float4, int(6)> _S17 = { { float4(as_type<float>(_S16[(0U)>>2]), as_type<float>(_S16[(4U)>>2]), as_type<float>(_S16[(8U)>>2]), as_type<float>(_S16[(12U)>>2])), float4(as_type<float>(_S16[(16U)>>2]), as_type<float>(_S16[(20U)>>2]), as_type<float>(_S16[(24U)>>2]), as_type<float>(_S16[(28U)>>2])), float4(as_type<float>(_S16[(32U)>>2]), as_type<float>(_S16[(36U)>>2]), as_type<float>(_S16[(40U)>>2]), as_type<float>(_S16[(44U)>>2])), float4(as_type<float>(_S16[(48U)>>2]), as_type<float>(_S16[(52U)>>2]), as_type<float>(_S16[(56U)>>2]), as_type<float>(_S16[(60U)>>2])), float4(as_type<float>(_S16[(64U)>>2]), as_type<float>(_S16[(68U)>>2]), as_type<float>(_S16[(72U)>>2]), as_type<float>(_S16[(76U)>>2])), float4(as_type<float>(_S16[(80U)>>2]), as_type<float>(_S16[(84U)>>2]), as_type<float>(_S16[(88U)>>2]), as_type<float>(_S16[(92U)>>2])) } };

#line 71
        float _S18 = as_type<float>(_S16[(96U)>>2]);

#line 71
        float _S19 = as_type<float>(_S16[(100U)>>2]);

#line 71
        float _S20 = as_type<float>(_S16[(104U)>>2]);

#line 71
        float4 _S21 = float4(_S18, _S19, _S20, as_type<float>(_S16[(108U)>>2]));

#line 71
        uint _S22 = as_type<uint>(_S16[(112U)>>2]);

#line 71
        uint _S23 = as_type<uint>(_S16[(116U)>>2]);

#line 71
        uint _S24 = as_type<uint>(_S16[(120U)>>2]);

#line 71
        uint _S25 = as_type<uint>(_S16[(124U)>>2]);

        uint quad_count_2 = _S13 & 255U;
        uint face_dir_3 = (_S13 >> 8U) & 7U;
        if(quad_count_2 > 0U)
        {

#line 75
            keep_0 = face_visible_0(face_dir_3, _S10, _S12, float3(_S18, _S19, _S20));

#line 75
        }
        else
        {

#line 75
            keep_0 = false;

#line 75
        }
        if(keep_0)
        {

#line 76
            thread CullUniforms_0 _S26;

#line 76
            (&_S26)->planes_0 = _S17;

#line 76
            (&_S26)->cam_pos_1 = _S21;

#line 76
            (&_S26)->block_count_0 = _S22;

#line 76
            (&_S26)->pad0_0 = _S23;

#line 76
            (&_S26)->pad1_0 = _S24;

#line 76
            (&_S26)->pad2_0 = _S25;

#line 76
            bool _S27 = aabb_in_frustum_0(_S10, _S12, &_S26);

#line 76
            keep_0 = _S27;

#line 76
        }
        else
        {

#line 76
            keep_0 = false;

#line 76
        }

#line 76
        (&blk_0)->aabb_min_0 = _S10;

#line 76
        (&blk_0)->quad_offset_0 = _S11;

#line 76
        (&blk_0)->aabb_max_0 = _S12;

#line 76
        (&blk_0)->quad_count_and_dir_0 = _S13;

#line 76
        (&blk_0)->chunk_origin_0 = _S14;

#line 76
        (&blk_0)->flags_0 = _S15;

#line 76
        quad_count_1 = quad_count_2;

#line 76
        face_dir_2 = face_dir_3;

#line 70
    }
    else
    {

#line 70
        keep_0 = false;

#line 70
        (&blk_0)->aabb_min_0 = _S6;

#line 70
        (&blk_0)->quad_offset_0 = 0U;

#line 70
        (&blk_0)->aabb_max_0 = _S6;

#line 70
        (&blk_0)->quad_count_and_dir_0 = 0U;

#line 70
        (&blk_0)->chunk_origin_0 = _S7;

#line 70
        (&blk_0)->flags_0 = 0U;

#line 70
        quad_count_1 = 0U;

#line 70
        face_dir_2 = 6U;

#line 70
    }

#line 70
    uint local_slot_0;

#line 84
    if(keep_0)
    {

#line 85
        uint _S28 = atomic_fetch_add_explicit(((atomic_uint threadgroup*)((&kernelContext_0)->gs_group_count_0)), 1U, memory_order_relaxed);

#line 85
        local_slot_0 = _S28;

#line 84
    }
    else
    {

#line 84
        local_slot_0 = 0U;

#line 84
    }


    threadgroup_barrier(mem_flags::mem_threadgroup);

#line 87
    bool _S29;

    if(_S5)
    {

#line 89
        _S29 = (*(&kernelContext_0)->gs_group_count_0) > 0U;

#line 89
    }
    else
    {

#line 89
        _S29 = false;

#line 89
    }

#line 89
    if(_S29)
    {

        uint prev_instances_0 = atomic_fetch_add_explicit(((atomic_uint device*)((&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->indirect_buf_id_0]+1U)), *(&kernelContext_0)->gs_group_count_0 * 64U, memory_order_relaxed);

        (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->indirect_buf_id_0][(0U)>>2] = as_type<uint32_t>(6U);
        *(&kernelContext_0)->gs_group_base_0 = prev_instances_0 >> 6U;

#line 89
    }

#line 97
    threadgroup_barrier(mem_flags::mem_threadgroup);

    if(keep_0)
    {

#line 100
        uint out_slot_0 = *(&kernelContext_0)->gs_group_base_0 + local_slot_0;
        thread VisibleBlock_0 vb_0;
        (&vb_0)->quad_offset_1 = blk_0.quad_offset_0;
        (&vb_0)->quad_count_0 = quad_count_1;
        (&vb_0)->chunk_x_0 = blk_0.chunk_origin_0.x;
        (&vb_0)->chunk_y_0 = blk_0.chunk_origin_0.y;
        (&vb_0)->chunk_z_0 = blk_0.chunk_origin_0.z;
        (&vb_0)->face_dir_1 = face_dir_2;
        (&vb_0)->pad0_2 = 0U;
        (&vb_0)->pad1_2 = 0U;

#line 109
        uint32_t device* _S30 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->visible_buf_id_0];
        uint _S31 = out_slot_0 * 32U;

#line 110
        VisibleBlock_0 _S32 = vb_0;

#line 110
        _S30[(_S31)>>2] = as_type<uint32_t>(vb_0.quad_offset_1);

#line 110
        _S30[(_S31 + 4U)>>2] = as_type<uint32_t>(_S32.quad_count_0);

#line 110
        _S30[(_S31 + 8U)>>2] = as_type<uint32_t>(_S32.chunk_x_0);

#line 110
        _S30[(_S31 + 12U)>>2] = as_type<uint32_t>(_S32.chunk_y_0);

#line 110
        _S30[(_S31 + 16U)>>2] = as_type<uint32_t>(_S32.chunk_z_0);

#line 110
        _S30[(_S31 + 20U)>>2] = as_type<uint32_t>(_S32.face_dir_1);

#line 110
        _S30[(_S31 + 24U)>>2] = as_type<uint32_t>(_S32.pad0_2);

#line 110
        _S30[(_S31 + 28U)>>2] = as_type<uint32_t>(_S32.pad1_2);

#line 99
    }

#line 112
    return;
}

