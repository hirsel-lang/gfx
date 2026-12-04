diagnostic(off, derivative_uniformity);
struct pixelOutput_0
{
    @location(0) output_0 : vec4<f32>,
};

struct pixelInput_0
{
    @interpolate(flat) @location(0) color_0 : vec3<f32>,
};

@fragment
fn fs_mesh( _S1 : pixelInput_0, @builtin(position) clip_pos_0 : vec4<f32>) -> pixelOutput_0
{
    var _S2 : pixelOutput_0 = pixelOutput_0( vec4<f32>(_S1.color_0, 1.0f) );
    return _S2;
}

