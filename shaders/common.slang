// Common GPU structures for hirsel.ai/gfx (Vulkan 1.3 SPIR-V 1.6 + Metal 3.1).
// Strictly adheres to PROSPECT-DIRECT-METAL-VULKAN §5 Metal guardrails:
//   - No RWTexture2D (use WTexture2D)
//   - No SV_InstanceID (use SV_VulkanInstanceID)
//   - Portable wave/threadgroup ops only
//   - Explicit 32-bit packing; zero 64-bit atomics

module common;

// Global bindless resource heap:
//   - Vulkan 1.3: Descriptor Set 0 (binding 0 = storage buffers, binding 1 = textures, binding 2 = samplers)
//   - Metal 3:    Tier-2 Argument Buffer passed at [[buffer(1)]] (push constants at [[buffer(0)]])
//   - WebGPU:   shaders/web/hgfx_web_heap.slang (arena + fixed slots, docs/webgpu.md)
#ifdef HGFX_WGSL
__exported import hgfx_web_heap;
#else
public struct BindlessHeap {
    public RWByteAddressBuffer buffers[4096];
    public Texture2D<float4>   textures[4096];
    public SamplerState        samplers[32];
};
#endif

// 8-byte packed voxel quad (PROSPECT-VOXEL-GFX §3)
public struct Quad8 {
    public uint word0; // [0..4]x [5..9]y [10..14]z [15..19]w_m1 [20..24]h_m1 [25..27]dir [28..29]dmg [30]emissive
    public uint word1; // [0..1]ao0 [2..3]ao1 [4..5]ao2 [6..7]ao3 [8..19]mat_id [20..23]sky_vis [24..27]tint_id
};

// 48-byte input block descriptor (each block holds 1..64 Quad8 entries)
public struct BlockDesc {
    public float3 aabb_min;
    public uint   quad_offset;
    public float3 aabb_max;
    public uint   quad_count_and_dir; // [0..7] count (1..64), [8..10] face_dir (0..5, 6=mixed)
    public int3   chunk_origin;
    public uint   flags;
};

// 32-byte compacted visible block emitted by P4 compute cull
public struct VisibleBlock {
    public uint quad_offset;
    public uint quad_count;
    public int  chunk_x;
    public int  chunk_y;
    public int  chunk_z;
    public uint face_dir;
    public uint pad0;
    public uint pad1;
};

// 64-byte late-latched camera uniform (A6: overwritten right before submit)
public struct CameraUbo {
    public float4x4 view_proj;
};

// 128-byte widened frustum cull uniform (A6: widened by max turn in encode window)
public struct CullUniforms {
    public float4 planes[6]; // inward-facing plane equations: dot(p.xyz, pos) + p.w >= 0
    public float4 cam_pos;
    public uint   block_count;
    public uint   pad0;
    public uint   pad1;
    public uint   pad2;
};

// 20-byte indirect indexed draw args (identical layout on Vulkan 1.3 and Metal 3)
public struct DrawIndexedIndirectArgs {
    public uint index_count;
    public uint instance_count;
    public uint first_index;
    public int  vertex_offset;
    public uint first_instance;
};

// 24-byte hirsel.ai/ui_im vertex record (docs/layouts.md#ui-vertex)
public struct UiVertex {
    public float2 pos;
    public float2 uv;
    public uint   color_rgba;
    public uint   flags;      // bits 0..1 pipeline mode, bits 16..31 SDF px_range (8.8)
};

// 80-byte face-aligned instanced SDF decal descriptor (drawn after opaque passes; depth stays memoryless)
public struct SdfDecal {
    public float3 origin;         // world-space quad corner (su=0, sv=0)
    public float  normal_offset;  // caller offset along face normal
    public float3 edge_u;         // world-space U axis scaled by quad width
    public uint   color_rgba;     // packed RGBA8 tint (r in low byte)
    public float3 edge_v;         // world-space V axis scaled by quad height
    public float  edge_threshold; // SDF edge threshold in [0, 1] (typically 0.5)
    public float4 uv_rect;        // caller atlas sub-rectangle [u0, v0, u1, v1]
    public float  edge_softness;  // SDF half-width softness (>0 explicit, <=0 auto fwidth)
    public uint   flags;
    public uint   pad0;
    public uint   pad1;
};

// Decode Quad8 corner position in world space (exact match to CPU rasterizer oracle)
public float3 unpack_quad8_corner(
    Quad8 q, int3 chunk_origin, uint local_corner,
    out float3 out_normal, out float out_ao, out uint out_mat_id, out float out_sky)
{
    uint x    =  q.word0        & 31u;
    uint y    = (q.word0 >>  5) & 31u;
    uint z    = (q.word0 >> 10) & 31u;
    uint w    = ((q.word0 >> 15) & 31u) + 1u;
    uint h    = ((q.word0 >> 20) & 31u) + 1u;
    uint dir  = (q.word0 >> 25) & 7u;

    uint ao0  =  q.word1        & 3u;
    uint ao1  = (q.word1 >>  2) & 3u;
    uint ao2  = (q.word1 >>  4) & 3u;
    uint ao3  = (q.word1 >>  6) & 3u;
    out_mat_id = (q.word1 >> 8) & 4095u;
    uint sky_u = (q.word1 >> 20) & 15u;
    out_sky    = float(sky_u) / 15.0;

    // Anisotropy-free AO diagonal flip (PROSPECT-VOXEL-GFX §3)
    uint flip = ((ao0 + ao2) < (ao1 + ao3)) ? 1u : 0u;
    uint c = (local_corner + flip) & 3u;

    float u = (c == 1u || c == 2u) ? float(w) : 0.0;
    float v = (c == 2u || c == 3u) ? float(h) : 0.0;

    uint ao_val = (c == 0u) ? ao0 : ((c == 1u) ? ao1 : ((c == 2u) ? ao2 : ao3));
    out_ao = 0.25 + 0.25 * float(ao_val); // maps 0..3 -> 0.25, 0.50, 0.75, 1.00

    float3 base = float3(
        float(chunk_origin.x) + float(x),
        float(chunk_origin.y) + float(y),
        float(chunk_origin.z) + float(z));

    float3 pos = base;
    if (dir == 0u) { // +Y
        out_normal = float3(0.0, 1.0, 0.0);
        pos += float3(u, 1.0, v);
    } else if (dir == 1u) { // -Y
        out_normal = float3(0.0, -1.0, 0.0);
        pos += float3(u, 0.0, float(h) - v);
    } else if (dir == 2u) { // +X
        out_normal = float3(1.0, 0.0, 0.0);
        pos += float3(1.0, v, u);
    } else if (dir == 3u) { // -X
        out_normal = float3(-1.0, 0.0, 0.0);
        pos += float3(0.0, v, float(w) - u);
    } else if (dir == 4u) { // +Z
        out_normal = float3(0.0, 0.0, 1.0);
        pos += float3(u, v, 1.0);
    } else { // -Z (dir == 5)
        out_normal = float3(0.0, 0.0, -1.0);
        pos += float3(float(w) - u, v, 0.0);
    }
    return pos;
}

// Unpacks a little-endian RGBA8 word (byte 0 = R) to normalized floats.
[ForceInline]
public float4 unpack_rgba8(uint c) {
    return float4(
        float((c >>  0) & 255u) / 255.0,
        float((c >>  8) & 255u) / 255.0,
        float((c >> 16) & 255u) / 255.0,
        float((c >> 24) & 255u) / 255.0);
}

// hirsel.ai/ui_im ring (mode 3, docs/layouts.md#ui-vertex): `offset` is the pixel centre minus
// the ring centre, `radii` is (inner, outer). Returns the colour blended from `inner_color` at
// the inner radius to `outer_color` at the outer one, with alpha scaled by the one-pixel
// antialiased coverage clamp(0.5 + outer - d) * clamp(0.5 + d - inner) (inner factor 1 when
// inner <= 0). The colours stay in the encoding of the vertex colour.
public float4 ui_ring(float2 offset, float4 inner_color, float4 outer_color, float2 radii) {
    float d = length(offset);
    float t = saturate((d - radii.x) / (radii.y - radii.x));
    float cover = saturate(0.5 + radii.y - d);
    if (radii.x > 0.0) {
        cover *= saturate(0.5 + d - radii.x);
    }
    float4 c = lerp(inner_color, outer_color, t);
    return float4(c.rgb, c.a * cover);
}
