#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;

#line 20 "/tmp/hirsel-gfx-4227/shaders/common.slang"
struct Quad8_0
{
    uint word0_0;
    uint word1_0;
};


#line 94
float3 unpack_quad8_corner_0(const Quad8_0 thread* q_0, int3 chunk_origin_0, uint local_corner_0, float3 thread* out_normal_0, float thread* out_ao_0, uint thread* out_mat_id_0, float thread* out_sky_0)
{


    uint x_0 = (q_0->word0_0) & 31U;
    uint y_0 = ((q_0->word0_0) >> 5U) & 31U;
    uint z_0 = ((q_0->word0_0) >> 10U) & 31U;
    uint w_0 = (((q_0->word0_0) >> 15U) & 31U) + 1U;
    uint h_0 = (((q_0->word0_0) >> 20U) & 31U) + 1U;
    uint dir_0 = ((q_0->word0_0) >> 25U) & 7U;

#line 103
    uint _S1 = q_0->word1_0;

    uint ao0_0 = (q_0->word1_0) & 3U;
    uint ao1_0 = ((q_0->word1_0) >> 2U) & 3U;
    uint ao2_0 = ((q_0->word1_0) >> 4U) & 3U;
    uint ao3_0 = ((q_0->word1_0) >> 6U) & 3U;
    *out_mat_id_0 = ((q_0->word1_0) >> 8U) & 4095U;

    *out_sky_0 = float((_S1 >> 20U) & 15U) / 15.0f;

#line 111
    uint flip_0;


    if((ao0_0 + ao2_0) < (ao1_0 + ao3_0))
    {

#line 114
        flip_0 = 1U;

#line 114
    }
    else
    {

#line 114
        flip_0 = 0U;

#line 114
    }
    uint c_0 = (local_corner_0 + flip_0) & 3U;

    bool _S2 = c_0 == 1U;

#line 117
    bool _S3;

#line 117
    if(_S2)
    {

#line 117
        _S3 = true;

#line 117
    }
    else
    {

#line 117
        _S3 = c_0 == 2U;

#line 117
    }

#line 117
    float u_0;

#line 117
    if(_S3)
    {

#line 117
        u_0 = float(w_0);

#line 117
    }
    else
    {

#line 117
        u_0 = 0.0f;

#line 117
    }
    bool _S4 = c_0 == 2U;

#line 118
    if(_S4)
    {

#line 118
        _S3 = true;

#line 118
    }
    else
    {

#line 118
        _S3 = c_0 == 3U;

#line 118
    }

#line 118
    float v_0;

#line 118
    if(_S3)
    {

#line 118
        v_0 = float(h_0);

#line 118
    }
    else
    {

#line 118
        v_0 = 0.0f;

#line 118
    }

#line 118
    uint ao_val_0;

    if(c_0 == 0U)
    {

#line 120
        ao_val_0 = ao0_0;

#line 120
    }
    else
    {

#line 120
        if(_S2)
        {

#line 120
            flip_0 = ao1_0;

#line 120
        }
        else
        {

#line 120
            if(_S4)
            {

#line 120
                flip_0 = ao2_0;

#line 120
            }
            else
            {

#line 120
                flip_0 = ao3_0;

#line 120
            }

#line 120
        }

#line 120
        ao_val_0 = flip_0;

#line 120
    }
    *out_ao_0 = 0.25f + 0.25f * float(ao_val_0);

    float3 base_0 = float3(float(chunk_origin_0.x) + float(x_0), float(chunk_origin_0.y) + float(y_0), float(chunk_origin_0.z) + float(z_0));

#line 123
    float3 pos_0;

#line 129
    if(dir_0 == 0U)
    {

#line 130
        *out_normal_0 = float3(0.0f, 1.0f, 0.0f);

#line 130
        pos_0 = base_0 + float3(u_0, 1.0f, v_0);

#line 129
    }
    else
    {
        if(dir_0 == 1U)
        {

#line 133
            *out_normal_0 = float3(0.0f, -1.0f, 0.0f);

#line 133
            pos_0 = base_0 + float3(u_0, 0.0f, float(h_0) - v_0);

#line 132
        }
        else
        {
            if(dir_0 == 2U)
            {

#line 136
                *out_normal_0 = float3(1.0f, 0.0f, 0.0f);

#line 136
                pos_0 = base_0 + float3(1.0f, v_0, u_0);

#line 135
            }
            else
            {
                if(dir_0 == 3U)
                {

#line 139
                    *out_normal_0 = float3(-1.0f, 0.0f, 0.0f);

#line 139
                    pos_0 = base_0 + float3(0.0f, v_0, float(w_0) - u_0);

#line 138
                }
                else
                {
                    if(dir_0 == 4U)
                    {

#line 142
                        *out_normal_0 = float3(0.0f, 0.0f, 1.0f);

#line 142
                        pos_0 = base_0 + float3(u_0, v_0, 1.0f);

#line 141
                    }
                    else
                    {

                        *out_normal_0 = float3(0.0f, 0.0f, -1.0f);

#line 145
                        pos_0 = base_0 + float3(float(w_0) - u_0, v_0, 0.0f);

#line 141
                    }

#line 138
                }

#line 135
            }

#line 132
        }

#line 129
    }

#line 148
    return pos_0;
}


float3 material_albedo_0(uint mat_id_0)
{

#line 153
    uint m_0 = mat_id_0 & 7U;
    if(m_0 == 1U)
    {

#line 154
        return float3(0.85000002384185791f, 0.20000000298023224f, 0.20000000298023224f);
    }

#line 155
    if(m_0 == 2U)
    {

#line 155
        return float3(0.20000000298023224f, 0.75f, 0.30000001192092896f);
    }

#line 156
    if(m_0 == 3U)
    {

#line 156
        return float3(0.20000000298023224f, 0.40000000596046448f, 0.85000002384185791f);
    }

#line 157
    if(m_0 == 4U)
    {

#line 157
        return float3(0.85000002384185791f, 0.75f, 0.25f);
    }

#line 158
    if(m_0 == 5U)
    {

#line 158
        return float3(0.75f, 0.75f, 0.77999997138977051f);
    }

#line 159
    if(m_0 == 6U)
    {

#line 159
        return float3(0.60000002384185791f, 0.34999999403953552f, 0.20000000298023224f);
    }

#line 160
    if(m_0 == 7U)
    {

#line 160
        return float3(0.85000002384185791f, 0.30000001192092896f, 0.80000001192092896f);
    }

#line 161
    return float3(0.5f, 0.5f, 0.5f);
}


#line 578 "hlsl.meta.slang"
struct vs_voxel_Result_0
{
    float4 clip_pos_0 [[position]];
    float3 color_0 [[user(COLOR)]];
    float alpha_0 [[user(TEXCOORD)]];
};


#line 6608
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


#line 12 "/tmp/hirsel-gfx-4227/shaders/voxel_forward.slang"
struct VoxelPush_0
{
    uint visible_buf_id_0;
    uint quad_pool_buf_id_0;
    uint camera_ubo_buf_id_0;
    uint camera_ubo_offset_0;
    float sun_dir_x_0;
    float sun_dir_y_0;
    float sun_dir_z_0;
    float ambient_scale_0;
};


#line 28
struct VsOut_0
{
    float4 clip_pos_1;
    float3 color_1;
    float alpha_1;
};


#line 24
struct KernelContext_0
{
    BindlessHeap_default_0 constant* g_heap_0;
    VoxelPush_0 constant* g_pc_0;
};


#line 24
[[vertex]] vs_voxel_Result_0 vs_voxel(uint vertex_id_0 [[vertex_id]], uint instance_id_0 [[instance_id]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], VoxelPush_0 constant* g_pc_1 [[buffer(0)]])
{

#line 24
    VsOut_0 _S5;

#line 24
    thread KernelContext_0 kernelContext_0;

#line 24
    (&kernelContext_0)->g_heap_0 = g_heap_1;

#line 24
    (&kernelContext_0)->g_pc_0 = g_pc_1;

#line 24
    for(;;)
    {

#line 39
        thread VsOut_0 o_0;
        uint block_idx_0 = instance_id_0 >> 6U;
        uint local_quad_0 = instance_id_0 & 63U;

#line 41
        uint32_t device* _S6 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->visible_buf_id_0];

        uint _S7 = block_idx_0 * 32U;

#line 43
        uint _S8 = as_type<uint>(_S6[(_S7)>>2]);

#line 43
        int _S9 = as_type<int>(_S6[(_S7 + 8U)>>2]);

#line 43
        int _S10 = as_type<int>(_S6[(_S7 + 12U)>>2]);

#line 43
        int _S11 = as_type<int>(_S6[(_S7 + 16U)>>2]);
        if(local_quad_0 >= as_type<uint>(_S6[(_S7 + 4U)>>2]))
        {
            (&o_0)->clip_pos_1 = float4(0.0f, 0.0f, 0.0f, 1.0f);
            (&o_0)->color_1 = float3(0.0f, 0.0f, 0.0f);
            (&o_0)->alpha_1 = 0.0f;

#line 48
            _S5 = o_0;
            break;
        }

        uint quad_index_0 = _S8 + local_quad_0;

#line 52
        uint32_t device* _S12 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->quad_pool_buf_id_0];
        uint _S13 = quad_index_0 * 8U;

#line 53
        uint _S14 = as_type<uint>(_S12[(_S13 + 4U)>>2]);

#line 60
        int3 _S15 = int3(_S9, _S10, _S11);

#line 60
        uint _S16 = vertex_id_0 & 3U;

#line 60
        thread Quad8_0 _S17;

#line 60
        (&_S17)->word0_0 = as_type<uint>(_S12[(_S13)>>2]);

#line 60
        (&_S17)->word1_0 = _S14;

#line 55
        thread float3 normal_0;
        thread float ao_0;
        thread uint mat_id_1;
        thread float sky_0;

#line 58
        float3 _S18 = unpack_quad8_corner_0(&_S17, _S15, _S16, &normal_0, &ao_0, &mat_id_1, &sky_0);

#line 58
        uint32_t device* _S19 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->camera_ubo_buf_id_0];

#line 64
        (&o_0)->clip_pos_1 = (((float4(_S18, 1.0f)) * (matrix<float,int(4),int(4)> (as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 16U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 32U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 48U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 4U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 20U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 36U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 52U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 8U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 24U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 40U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 56U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 12U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 28U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 44U)>>2]), as_type<float>(_S19[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 60U)>>2])))));

#line 70
        (&o_0)->color_1 = saturate(material_albedo_0(mat_id_1) * float3((((&kernelContext_0)->g_pc_0->ambient_scale_0 * (0.5f + 0.5f * sky_0) + 0.64999997615814209f * max(dot(normal_0, normalize(float3((&kernelContext_0)->g_pc_0->sun_dir_x_0, (&kernelContext_0)->g_pc_0->sun_dir_y_0, (&kernelContext_0)->g_pc_0->sun_dir_z_0))), 0.0f)) * ao_0)) );
        (&o_0)->alpha_1 = 1.0f;

#line 71
        _S5 = o_0;
        break;
    }

#line 72
    thread vs_voxel_Result_0 _S20;

#line 72
    (&_S20)->clip_pos_0 = _S5.clip_pos_1;

#line 72
    (&_S20)->color_0 = _S5.color_1;

#line 72
    (&_S20)->alpha_0 = _S5.alpha_1;

#line 72
    return _S20;
}

