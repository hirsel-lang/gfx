// Browser (WebGPU/WGSL) resource bindings behind the bindless heap.
// Kept in its own module: a typealias named like a builtin resource type
// shadows that builtin inside the module that declares it, so these globals
// must be declared where RWByteAddressBuffer/Texture2D/SamplerState still
// name the builtins. Layout contract: docs/webgpu.md#bindings.

module hgfx_wgsl_res;

#ifdef HGFX_WGSL_COMPUTE
[[vk::binding(0, 0)]] public RWByteAddressBuffer hgfx_arena;
[[vk::binding(13, 0)]] public RWStructuredBuffer<Atomic<uint>> hgfx_arena_atomic;
#else
[[vk::binding(0, 0)]] public ByteAddressBuffer hgfx_arena;
#endif
[[vk::binding(1, 0)]] public StructuredBuffer<uint> hgfx_buf_base;
[[vk::binding(2, 0)]] public StructuredBuffer<uint> hgfx_tex_slot;
[[vk::binding(3, 0)]] public Texture2D<float4> hgfx_t0;
[[vk::binding(4, 0)]] public Texture2D<float4> hgfx_t1;
[[vk::binding(5, 0)]] public Texture2D<float4> hgfx_t2;
[[vk::binding(6, 0)]] public Texture2D<float4> hgfx_t3;
[[vk::binding(7, 0)]] public Texture2D<float4> hgfx_t4;
[[vk::binding(8, 0)]] public Texture2D<float4> hgfx_t5;
[[vk::binding(9, 0)]] public Texture2D<float4> hgfx_t6;
[[vk::binding(10, 0)]] public Texture2D<float4> hgfx_t7;
[[vk::binding(11, 0)]] public SamplerState hgfx_s0;
[[vk::binding(12, 0)]] public SamplerState hgfx_s1;
