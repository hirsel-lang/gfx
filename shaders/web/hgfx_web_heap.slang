// Browser (WebGPU/WGSL) bindless heap. Imported by common.slang only when
// HGFX_WGSL is defined (shaders/build_wgsl.py); native SPIR-V/MSL never see it.
//
// Logical buffer IDs index hgfx_buf_base, which holds the byte base of that
// buffer inside one storage arena. Compute stages see the general region
// read-write and the atomic region as atomic u32 words; graphics stages see
// the whole arena read-only. Texture IDs select one of 8 fixed sampled-texture bindings
// through hgfx_tex_slot. Sampler IDs 0 (linear clamp) and 1 (nearest clamp)
// are the two native default samplers.

module hgfx_web_heap;

__exported import hgfx_wgsl_res;

// hgfx_buf_base[id] is the arena byte base of buffer `id`. Bit 31 marks a
// buffer in the atomic region (INDIRECT usage): its base is relative to the
// region start, which hgfx_buf_base[0] holds (native buffer IDs start at 1).
// Compute stages reach that region only through the atomic u32 view, since
// WebGPU forbids a writable binding overlapping another binding of the same
// buffer; graphics stages read the whole arena through binding 0.
static const uint HGFX_ATOMIC_TAG = 0x80000000u;

public struct HgfxBuf {
    public uint base;
#ifdef HGFX_WGSL_COMPUTE
    bool atomic_region() { return (base & HGFX_ATOMIC_TAG) != 0u; }
    uint word(uint off) { return ((base & ~HGFX_ATOMIC_TAG) + off) >> 2; }
    // Generic loads/stores of atomic-region buffers are not lowered
    // (docs/webgpu.md#bindings); only the u32 forms below reach them.
    public T Load<T>(uint off) { return hgfx_arena.Load<T>(base + off); }
    public uint Load(uint off) {
        if (atomic_region()) return hgfx_arena_atomic[word(off)].load();
        return hgfx_arena.Load(base + off);
    }
    public uint2 Load2(uint off) { return hgfx_arena.Load2(base + off); }
    public uint3 Load3(uint off) { return hgfx_arena.Load3(base + off); }
    public uint4 Load4(uint off) { return hgfx_arena.Load4(base + off); }
    public void Store<T>(uint off, T v) { hgfx_arena.Store<T>(base + off, v); }
    public void Store(uint off, uint v) {
        if (atomic_region()) { hgfx_arena_atomic[word(off)].store(v); return; }
        hgfx_arena.Store(base + off, v);
    }
    // Hirsel gap: Slang 2026.23 has no WGSL lowering for
    // RWByteAddressBuffer.InterlockedAdd. Atomics require INDIRECT usage.
    public void InterlockedAdd(uint off, uint v, out uint orig) {
        orig = hgfx_arena_atomic[word(off)].add(v);
    }
#else
    uint addr(uint off) {
        uint b = base;
        if ((b & HGFX_ATOMIC_TAG) != 0u) b = hgfx_buf_base[0] + (b & ~HGFX_ATOMIC_TAG);
        return b + off;
    }
    public T Load<T>(uint off) { return hgfx_arena.Load<T>(addr(off)); }
    public uint Load(uint off) { return hgfx_arena.Load(addr(off)); }
    public uint2 Load2(uint off) { return hgfx_arena.Load2(addr(off)); }
    public uint3 Load3(uint off) { return hgfx_arena.Load3(addr(off)); }
    public uint4 Load4(uint off) { return hgfx_arena.Load4(addr(off)); }
#endif
};

public struct HgfxSampler { public uint id; };

public struct HgfxTex<T> {
    public uint id;
    public float4 Load(int3 c) {
        switch (hgfx_tex_slot[id]) {
        case 0: return hgfx_t0.Load(c);
        case 1: return hgfx_t1.Load(c);
        case 2: return hgfx_t2.Load(c);
        case 3: return hgfx_t3.Load(c);
        case 4: return hgfx_t4.Load(c);
        case 5: return hgfx_t5.Load(c);
        case 6: return hgfx_t6.Load(c);
        default: return hgfx_t7.Load(c);
        }
    }
    public float4 SampleLevel(HgfxSampler s, float2 uv, float lod) {
        if (s.id == 0) {
            switch (hgfx_tex_slot[id]) {
            case 0: return hgfx_t0.SampleLevel(hgfx_s0, uv, lod);
            case 1: return hgfx_t1.SampleLevel(hgfx_s0, uv, lod);
            case 2: return hgfx_t2.SampleLevel(hgfx_s0, uv, lod);
            case 3: return hgfx_t3.SampleLevel(hgfx_s0, uv, lod);
            case 4: return hgfx_t4.SampleLevel(hgfx_s0, uv, lod);
            case 5: return hgfx_t5.SampleLevel(hgfx_s0, uv, lod);
            case 6: return hgfx_t6.SampleLevel(hgfx_s0, uv, lod);
            default: return hgfx_t7.SampleLevel(hgfx_s0, uv, lod);
            }
        }
        switch (hgfx_tex_slot[id]) {
        case 0: return hgfx_t0.SampleLevel(hgfx_s1, uv, lod);
        case 1: return hgfx_t1.SampleLevel(hgfx_s1, uv, lod);
        case 2: return hgfx_t2.SampleLevel(hgfx_s1, uv, lod);
        case 3: return hgfx_t3.SampleLevel(hgfx_s1, uv, lod);
        case 4: return hgfx_t4.SampleLevel(hgfx_s1, uv, lod);
        case 5: return hgfx_t5.SampleLevel(hgfx_s1, uv, lod);
        case 6: return hgfx_t6.SampleLevel(hgfx_s1, uv, lod);
        default: return hgfx_t7.SampleLevel(hgfx_s1, uv, lod);
        }
    }
    public float4 Sample(HgfxSampler s, float2 uv) {
        if (s.id == 0) {
            switch (hgfx_tex_slot[id]) {
            case 0: return hgfx_t0.Sample(hgfx_s0, uv);
            case 1: return hgfx_t1.Sample(hgfx_s0, uv);
            case 2: return hgfx_t2.Sample(hgfx_s0, uv);
            case 3: return hgfx_t3.Sample(hgfx_s0, uv);
            case 4: return hgfx_t4.Sample(hgfx_s0, uv);
            case 5: return hgfx_t5.Sample(hgfx_s0, uv);
            case 6: return hgfx_t6.Sample(hgfx_s0, uv);
            default: return hgfx_t7.Sample(hgfx_s0, uv);
            }
        }
        switch (hgfx_tex_slot[id]) {
        case 0: return hgfx_t0.Sample(hgfx_s1, uv);
        case 1: return hgfx_t1.Sample(hgfx_s1, uv);
        case 2: return hgfx_t2.Sample(hgfx_s1, uv);
        case 3: return hgfx_t3.Sample(hgfx_s1, uv);
        case 4: return hgfx_t4.Sample(hgfx_s1, uv);
        case 5: return hgfx_t5.Sample(hgfx_s1, uv);
        case 6: return hgfx_t6.Sample(hgfx_s1, uv);
        default: return hgfx_t7.Sample(hgfx_s1, uv);
        }
    }
};

public struct HgfxBufTable { public __subscript(uint i) -> HgfxBuf { get { return HgfxBuf(hgfx_buf_base[i]); } } };
public struct HgfxTexTable { public __subscript(uint i) -> HgfxTex<float4> { get { return HgfxTex<float4>(i); } } };
public struct HgfxSmpTable { public __subscript(uint i) -> HgfxSampler { get { return HgfxSampler(i); } } };

public struct BindlessHeap {
    public HgfxBufTable buffers;
    public HgfxTexTable textures;
    public HgfxSmpTable samplers;
};

// Shader sources name the native resource types; these aliases route them to
// the arena/slot views above for every module that imports common.
public typealias RWByteAddressBuffer = HgfxBuf;
public typealias SamplerState = HgfxSampler;
public typealias Texture2D<T> = HgfxTex<T>;
