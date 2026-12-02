#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
struct Quad8_0
{
    uint word0_0;
    uint word1_0;
};

float3 unpack_quad8_corner_0(const Quad8_0 thread* q_0, int3 chunk_origin_0, uint local_corner_0, float3 thread* out_normal_0, float thread* out_ao_0, uint thread* out_mat_id_0, float thread* out_sky_0)
{
    uint x_0 = (q_0->word0_0) & 31U;
    uint y_0 = ((q_0->word0_0) >> 5U) & 31U;
    uint z_0 = ((q_0->word0_0) >> 10U) & 31U;
    uint w_0 = (((q_0->word0_0) >> 15U) & 31U) + 1U;
    uint h_0 = (((q_0->word0_0) >> 20U) & 31U) + 1U;
    uint dir_0 = ((q_0->word0_0) >> 25U) & 7U;
    uint _S1 = q_0->word1_0;
    uint ao0_0 = (q_0->word1_0) & 3U;
    uint ao1_0 = ((q_0->word1_0) >> 2U) & 3U;
    uint ao2_0 = ((q_0->word1_0) >> 4U) & 3U;
    uint ao3_0 = ((q_0->word1_0) >> 6U) & 3U;
    *out_mat_id_0 = ((q_0->word1_0) >> 8U) & 4095U;
    *out_sky_0 = float((_S1 >> 20U) & 15U) / 15.0f;
    uint flip_0;
    if((ao0_0 + ao2_0) < (ao1_0 + ao3_0))
    {
        flip_0 = 1U;
    }
    else
    {
        flip_0 = 0U;
    }
    uint c_0 = (local_corner_0 + flip_0) & 3U;
    bool _S2 = c_0 == 1U;
    bool _S3;
    if(_S2)
    {
        _S3 = true;
    }
    else
    {
        _S3 = c_0 == 2U;
    }
    float u_0;
    if(_S3)
    {
        u_0 = float(w_0);
    }
    else
    {
        u_0 = 0.0f;
    }
    bool _S4 = c_0 == 2U;
    if(_S4)
    {
        _S3 = true;
    }
    else
    {
        _S3 = c_0 == 3U;
    }
    float v_0;
    if(_S3)
    {
        v_0 = float(h_0);
    }
    else
    {
        v_0 = 0.0f;
    }
    uint ao_val_0;
    if(c_0 == 0U)
    {
        ao_val_0 = ao0_0;
    }
    else
    {
        if(_S2)
        {
            flip_0 = ao1_0;
        }
        else
        {
            if(_S4)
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
    *out_ao_0 = 0.25f + 0.25f * float(ao_val_0);
    float3 base_0 = float3(float(chunk_origin_0.x) + float(x_0), float(chunk_origin_0.y) + float(y_0), float(chunk_origin_0.z) + float(z_0));
    float3 pos_0;
    if(dir_0 == 0U)
    {
        *out_normal_0 = float3(0.0f, 1.0f, 0.0f);
        pos_0 = base_0 + float3(u_0, 1.0f, v_0);
    }
    else
    {
        if(dir_0 == 1U)
        {
            *out_normal_0 = float3(0.0f, -1.0f, 0.0f);
            pos_0 = base_0 + float3(u_0, 0.0f, float(h_0) - v_0);
        }
        else
        {
            if(dir_0 == 2U)
            {
                *out_normal_0 = float3(1.0f, 0.0f, 0.0f);
                pos_0 = base_0 + float3(1.0f, v_0, u_0);
            }
            else
            {
                if(dir_0 == 3U)
                {
                    *out_normal_0 = float3(-1.0f, 0.0f, 0.0f);
                    pos_0 = base_0 + float3(0.0f, v_0, float(w_0) - u_0);
                }
                else
                {
                    if(dir_0 == 4U)
                    {
                        *out_normal_0 = float3(0.0f, 0.0f, 1.0f);
                        pos_0 = base_0 + float3(u_0, v_0, 1.0f);
                    }
                    else
                    {
                        *out_normal_0 = float3(0.0f, 0.0f, -1.0f);
                        pos_0 = base_0 + float3(float(w_0) - u_0, v_0, 0.0f);
                    }
                }
            }
        }
    }
    return pos_0;
}

float4 unpack_rgba8_0(uint c_1)
{
    return float4(float((c_1 >> 0U) & 255U) / 255.0f, float((c_1 >> 8U) & 255U) / 255.0f, float((c_1 >> 16U) & 255U) / 255.0f, float((c_1 >> 24U) & 255U) / 255.0f);
}

struct vs_voxel_Result_0
{
    float4 clip_pos_0 [[position]];
    float3 color_0 [[user(COLOR)]];
    float alpha_0 [[user(TEXCOORD)]];
};

struct _Array_default_RWByteAddressBuffer4096_0
{
    array<uint32_t device*, int(4096)> data_0;
};

struct _Array_default_Texture2D4096_0
{
    array<texture2d<float, access::sample>, int(4096)> data_1;
};

struct _Array_default_SamplerState32_0
{
    array<sampler, int(32)> data_2;
};

struct BindlessHeap_default_0
{
    _Array_default_RWByteAddressBuffer4096_0 buffers_0;
    _Array_default_Texture2D4096_0 textures_0;
    _Array_default_SamplerState32_0 samplers_0;
};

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
    uint palette_buf_id_0;
    float voxel_size_0;
};

struct VsOut_0
{
    float4 clip_pos_1;
    float3 color_1;
    float alpha_1;
};

struct KernelContext_0
{
    BindlessHeap_default_0 constant* g_heap_0;
    VoxelPush_0 constant* g_pc_0;
};

[[vertex]] vs_voxel_Result_0 vs_voxel(uint vertex_id_0 [[vertex_id]], uint instance_id_0 [[instance_id]], BindlessHeap_default_0 constant* g_heap_1 [[buffer(1)]], VoxelPush_0 constant* g_pc_1 [[buffer(0)]])
{
    VsOut_0 _S5;
    thread KernelContext_0 kernelContext_0;
    (&kernelContext_0)->g_heap_0 = g_heap_1;
    (&kernelContext_0)->g_pc_0 = g_pc_1;
    for(;;)
    {
        thread VsOut_0 o_0;
        uint block_idx_0 = instance_id_0 >> 6U;
        uint local_quad_0 = instance_id_0 & 63U;
        uint32_t device* _S6 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->visible_buf_id_0];
        uint _S7 = block_idx_0 * 32U;
        uint _S8 = as_type<uint>(_S6[(_S7)>>2]);
        int _S9 = as_type<int>(_S6[(_S7 + 8U)>>2]);
        int _S10 = as_type<int>(_S6[(_S7 + 12U)>>2]);
        int _S11 = as_type<int>(_S6[(_S7 + 16U)>>2]);
        if(local_quad_0 >= as_type<uint>(_S6[(_S7 + 4U)>>2]))
        {
            (&o_0)->clip_pos_1 = float4(0.0f, 0.0f, 0.0f, 1.0f);
            (&o_0)->color_1 = float3(0.0f, 0.0f, 0.0f);
            (&o_0)->alpha_1 = 0.0f;
            _S5 = o_0;
            break;
        }
        uint quad_index_0 = _S8 + local_quad_0;
        uint32_t device* _S12 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->quad_pool_buf_id_0];
        uint _S13 = quad_index_0 * 8U;
        uint _S14 = as_type<uint>(_S12[(_S13 + 4U)>>2]);
        float _S15 = (&kernelContext_0)->g_pc_0->voxel_size_0;
        int3 _S16 = int3(_S9, _S10, _S11);
        uint _S17 = vertex_id_0 & 3U;
        thread Quad8_0 _S18;
        (&_S18)->word0_0 = as_type<uint>(_S12[(_S13)>>2]);
        (&_S18)->word1_0 = _S14;
        thread float3 normal_0;
        thread float ao_0;
        thread uint mat_id_0;
        thread float sky_0;
        float3 _S19 = unpack_quad8_corner_0(&_S18, _S16, _S17, &normal_0, &ao_0, &mat_id_0, &sky_0);
        float3 world_pos_0 = float3(_S15)  * _S19;
        uint32_t device* _S20 = (&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->camera_ubo_buf_id_0];
        (&o_0)->clip_pos_1 = (((float4(world_pos_0, 1.0f)) * (matrix<float,int(4),int(4)> (as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 16U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 32U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 48U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 4U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 20U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 36U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 52U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 8U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 24U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 40U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 56U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 12U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 28U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 44U)>>2]), as_type<float>(_S20[((&kernelContext_0)->g_pc_0->camera_ubo_offset_0 + 60U)>>2])))));
        (&o_0)->color_1 = saturate(unpack_rgba8_0(as_type<uint>((&(&kernelContext_0)->g_heap_0->buffers_0)->data_0[(&kernelContext_0)->g_pc_0->palette_buf_id_0][(mat_id_0 * 4U)>>2])).xyz * float3((((&kernelContext_0)->g_pc_0->ambient_scale_0 * (0.5f + 0.5f * sky_0) + 0.64999997615814209f * max(dot(normal_0, normalize(float3((&kernelContext_0)->g_pc_0->sun_dir_x_0, (&kernelContext_0)->g_pc_0->sun_dir_y_0, (&kernelContext_0)->g_pc_0->sun_dir_z_0))), 0.0f)) * ao_0)) );
        (&o_0)->alpha_1 = 1.0f;
        _S5 = o_0;
        break;
    }
    thread vs_voxel_Result_0 _S21;
    (&_S21)->clip_pos_0 = _S5.clip_pos_1;
    (&_S21)->color_0 = _S5.color_1;
    (&_S21)->alpha_0 = _S5.alpha_1;
    return _S21;
}

