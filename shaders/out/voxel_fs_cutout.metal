#include <metal_stdlib>
#include <metal_math>
#include <metal_texture>
using namespace metal;
struct pixelOutput_0
{
    float4 output_0 [[color(0)]];
};

struct pixelInput_0
{
    float3 color_0 [[user(COLOR)]];
    float alpha_0 [[user(TEXCOORD)]];
};

[[fragment]] pixelOutput_0 fs_voxel_cutout(pixelInput_0 _S1 [[stage_in]], float4 clip_pos_0 [[position]])
{
    pixelOutput_0 _S2 = { float4(_S1.color_0, saturate(_S1.alpha_0)) };
    return _S2;
}

