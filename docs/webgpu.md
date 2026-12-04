# WebGPU backend

The browser backend runs the same `hgfx_*` resource model and command
stream as the Vulkan and Metal backends under WebGPU. Shaders keep their
native source. A build-time specialization maps the bindless heap onto
fixed WebGPU bindings.

## Shaders

`shaders/build_wgsl.py` compiles Slang entry points to WGSL with
`HGFX_WGSL` defined, plus `HGFX_WGSL_COMPUTE` for compute entries. With
`HGFX_WGSL` defined, `common.slang` imports `shaders/web/hgfx_web_heap.slang`
instead of declaring the native `BindlessHeap`. Native SPIR-V and MSL
output is byte-identical with and without this specialization, and CI
checks it.

```sh
python3 shaders/build_wgsl.py --out shaders/out/wgsl            # Gfx entries
python3 shaders/build_wgsl.py --out OUT --source GAME_SHADERS \
    --entry sky_fs=sky.slang:fragment:fs_sky ...                 # consumer entries
```

Each entry writes `<name>.wgsl` and adds a record to `manifest.json`. The
record holds the stage, the entry name, the immediate byte count
(`push_bytes`), the compute `workgroup_size`, the heap bindings the entry
reads, and the SHA-256 of the WGSL. The heap bindings come from Slang
reflection. The build refuses a heap binding placed anywhere other than
its slot in the contract below.

Every module starts with `diagnostic(off, derivative_uniformity);`.
Native shaders call `ddx`, `ddy`, `fwidth` and implicit-LOD `Sample`
under per-pixel branches. Vulkan and Metal define these results per quad,
and this directive keeps the same semantics.

Push constants lower to WGSL immediates (`var<immediate>`, set with
`setImmediates`). A pipeline whose `push_const_bytes` exceeds the device's
`maxImmediateSize` is refused with `HGFX_ERR_UNSUPPORTED`. The native
limit is 128 bytes. Chrome 158 reports 64, which covers every current
consumer pipeline (at most 40 bytes).

## Bindings

Group 0 holds the whole heap:

| Binding | Resource | Stages |
| --- | --- | --- |
| 0 | `hgfx_arena`: compute sees the general region read-write, graphics sees the whole arena read-only | all |
| 1 | `hgfx_buf_base`: `u32` byte base of each logical buffer ID. Entry 0 holds the start of the atomic region | all |
| 2 | `hgfx_tex_slot`: `u32` sampled-texture slot (0..7) of each texture ID | all |
| 3..10 | `hgfx_t0..t7`: `texture_2d<f32>` | all |
| 11 | `hgfx_s0`: linear clamp sampler (native sampler ID 0) | all |
| 12 | `hgfx_s1`: nearest clamp sampler (native sampler ID 1) | all |
| 13 | `hgfx_arena_atomic`: the atomic region as `array<atomic<u32>>` | compute |

The arena is one `GPUBuffer` with two disjoint regions. Buffers created
with `HGFX_USAGE_INDIRECT` live in the atomic region. Their table entry has
bit 31 set and holds an offset relative to the region start. All other
buffers live in the general region. A shader reads `hgfx_buf_base[id]` and
adds the byte offset. WebGPU rejects a writable binding that overlaps
another binding of the same buffer, so compute binds the two regions
separately at bindings 0 and 13. In compute, `InterlockedAdd` and the `u32`
`Load` and `Store` forms reach the atomic region as atomic words. Generic
`Load<T>`, `Store<T>` and `Load2`..`Load4` are not lowered for atomic-region
buffers in compute. Atomics need `HGFX_USAGE_INDIRECT`, because Slang has no
WGSL lowering for `RWByteAddressBuffer.InterlockedAdd`. A texture ID switches
on `hgfx_tex_slot[id]` among the eight bindings. A sampler ID selects
binding 11 when it is 0, and binding 12 otherwise.

These bindings replace the native 4096-entry descriptor arrays. WGSL has
no arrays of resources, and Chrome exposes no bindless extension. A
context can therefore hold at most eight live textures created with
`HGFX_TEX_SAMPLED`. A ninth is refused with `HGFX_ERR_UNSUPPORTED`, and so
is a sampled texture that is also depth or multisampled. Each
slot keeps its texture until the texture is destroyed. During a render
pass, a placeholder texture fills the slot of any texture that pass writes
as an attachment, so a pass cannot sample its own attachment.
