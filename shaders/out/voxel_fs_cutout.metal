#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;

#line 13 "/tmp/hirsel-gfx-4227/shaders/common.slang"
struct pixelOutput_0
{
    float4 output_0 [[color(0)]];
};


#line 28 "/tmp/hirsel-gfx-4227/shaders/voxel_forward.slang"
struct pixelInput_0
{
    float3 color_0 [[user(COLOR)]];
    float alpha_0 [[user(TEXCOORD)]];
};


#line 83
[[fragment]] pixelOutput_0 fs_voxel_cutout(pixelInput_0 _S1 [[stage_in]], float4 clip_pos_0 [[position]])
{

#line 83
    pixelOutput_0 _S2 = { float4(_S1.color_0, saturate(_S1.alpha_0)) };
    return _S2;
}

