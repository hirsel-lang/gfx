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
    [[flat]] float3 color_0 [[user(COLOR)]];
};

[[fragment]] pixelOutput_0 fs_mesh(pixelInput_0 _S1 [[stage_in]], float4 clip_pos_0 [[position]])
{
    pixelOutput_0 _S2 = { float4(_S1.color_0, 1.0f) };
    return _S2;
}

