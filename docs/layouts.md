# Binary layouts

Every byte layout shared by Hirsel (`gfx_core/cmd.hirsel`, hirsel.ai/ui_im, hirsel.ai/voxel), C
(`c/hgfx_cmd.c`, `c/hgfx.h`) and the shaders (`shaders/*.slang`). All multi-byte fields are
little-endian. Offsets and sizes are in bytes. RGBA8 means one u32 with R in the low byte
(`unpack_rgba8` in `shaders/common.slang`).

Checked by:

- `tests/c/test_cmd_stream.c`: the Hirsel encoder's bytes (`tools/cmd-stream.sh`) through the C
  decoder, every field of every opcode and of one instanced-mesh draw.
- `tests/c/test_vulkan_smoke.c` test 7: a real ui_im frame (`tools/ui-frame.sh`) through the UI
  shader. Test 7b: ui_im rings (mode 3), hand-derived coverage and gradient pixels. Test 8:
  hand-packed Quad8 faces at `voxel_size` 0.5 with a caller palette. Test 9: the
  instanced-mesh pipeline.

## Command stream

Each packet starts with a 4-byte header, `u16 opcode` at 0 and `u16 byte_size` at 2. `byte_size`
counts the header, is a multiple of 8 and is at least 8. Pad bytes are written as zero.

| Op | Name | Size | Fields (offset: type name) |
| ---: | --- | ---: | --- |
| 1 | `BARRIER` | 24 | 4: u32 flags, 8: u32 src_stage, 12: u32 dst_stage, 16: u32 src_access, 20: u32 dst_access |
| 2 | `COPY_BUFFER` | 40 | 4: u32 src_buf, 8: u32 dst_buf, 12: u32 pad, 16: u64 src_off, 24: u64 dst_off, 32: u64 size |
| 3 | `FILL_ZERO` | 24 | 4: u32 dst_buf, 8: u64 dst_off, 16: u64 size |
| 4 | `BIND_COMPUTE` | 8 | 4: u32 pso_id |
| 5 | `PUSH_CONST` | 8 + len rounded up to 8 | 4: u16 stage_mask, 6: u8 offset, 7: u8 len, 8: len data bytes; offset + len <= 128 |
| 6 | `DISPATCH` | 16 | 4: u32 groups_x, 8: u32 groups_y, 12: u32 groups_z |
| 7 | `DISPATCH_INDIRECT` | 16 | 4: u32 buf, 8: u64 offset |
| 8 | `BEGIN_RENDER` | 48 | 4: u32 color_tex, 8: u32 resolve_tex, 12: u32 depth_tex, 16: u32 load_store_flags, 20: f32 clear_rgba[4], 36: f32 clear_depth, 40: u16 width, 42: u16 height, 44: u32 pad |
| 9 | `SET_DYNAMIC_STATE` | 48 or 56 | 4: u32 state_mask, 8: f32 vp_x, 12: f32 vp_y, 16: f32 vp_w, 20: f32 vp_h, 24: i32 sc_x, 28: i32 sc_y, 32: u32 sc_w, 36: u32 sc_h, 40: u32 cull_front_flags, 44: f32 depth_bias_const, 48: f32 min_depth and 52: f32 max_depth (56-byte form only) |
| 10 | `BIND_GRAPHICS` | 8 | 4: u32 pso_id |
| 11 | `BIND_INDEX` | 24 | 4: u32 buf, 8: u64 offset, 16: u32 index_type, 20: u32 pad |
| 12 | `DRAW_INDEXED` | 24 | 4: u32 index_count, 8: u32 instance_count, 12: u32 first_index, 16: i32 vertex_offset, 20: u32 first_instance |
| 13 | `DRAW_INDEXED_INDIRECT` | 24 | 4: u32 buf, 8: u64 offset, 16: u32 draw_count, 20: u32 stride |
| 14 | `DRAW_INDEXED_INDIRECT_COUNT` | 40 | 4: u32 draw_buf, 8: u64 draw_offset, 16: u32 count_buf, 20: u32 max_draw_count, 24: u64 count_offset, 32: u32 stride, 36: u32 pad |
| 15 | `END_RENDER` | 8 | 4: u32 pad |
| 16 | `TIMESTAMP` | 8 | 4: u32 query_slot |
| 17 | `COPY_TEXTURE_TO_BUFFER` | 32 | 4: u32 src_tex, 8: u32 dst_buf, 12: u32 mip_layer, 16: u64 dst_off, 24: u32 width, 28: u32 height |
| 18 | `DRAW_SDF_DECALS` | 48 | 4: u32 pso_id, 8: u32 decal_buf, 12: u32 atlas_tex, 16: u32 camera_ubo, 20: u32 camera_ubo_off, 24: u32 index_buf, 28: u32 first_decal, 32: u32 decal_count, 36: f32 depth_bias_const, 40: f32 depth_bias_slope, 44: u32 sampler_id |

Every u64 starts on an 8-byte boundary of the packet.

A 48-byte `SET_DYNAMIC_STATE` sets viewport depth to `[0, 1]` when the viewport
bit is set. The 56-byte form requires that bit and finite values satisfying
`0 <= min_depth <= max_depth <= 1`.

`BARRIER_RENDER_TO_SAMPLED` follows `END_RENDER` and publishes the most recent
completed pass's stored color image for fragment sampling. With `STORE_RESOLVE`,
the resolve target is the stored image. A publish consumes the pending image,
and a new completed render pass replaces it. Only sampleable, non-memoryless
textures with a color store or resolve are eligible.


| Enum | Values |
| --- | --- |
| barrier flags | 1 compute→draw, 2 transfer→shader, 4 render→transfer, 8 compute→compute, 16 render→sampled |
| `load_store_flags` | bits 0..1 color load, 2..3 color store, 4..5 depth load, 6..7 depth store, 8..11 sample count |
| load | 0 don't care, 1 load, 2 clear |
| store | 0 don't care, 1 store, 2 resolve |
| `state_mask` | 1 viewport, 2 scissor, 4 cull mode, 8 depth bias |
| `cull_front_flags` | bits 0..1 cull (0 none, 1 front, 2 back), bit 2 clockwise front face |
| `vertex_offset` | added to each index before the vertex shader reads it. Shaders take `SV_VulkanVertexID`; `SV_VertexID` drops the offset on Vulkan |
| `stage_mask` | 1 compute, 2 vertex, 4 fragment |
| `index_type` | 0 u16, 1 u32 |

## UI vertex

The hirsel.ai/ui_im draw-list vertex (`pack_draw_list`), read from a storage buffer by
`shaders/ui_im.slang`. 24 bytes.

| Offset | Type | Field |
| ---: | --- | --- |
| 0 | f32 ×2 | position, screen pixels |
| 8 | f32 ×2 | uv |
| 16 | u32 | color, RGBA8 |
| 20 | u32 | flags: bits 0..1 mode (0 solid or textured, 1 SDF text, 2 bitmap text, 3 ring), bits 16..31 SDF screen pixel range in unsigned 8.8 fixed point; mode 3: bits 2..31 radius as f32 bits 2..31 |

Modes 0 and 2 output `color * texture`. Mode 1 outputs `color` with alpha
`smoothstep(0.5 - w, 0.5 + w, sample.r)`, `w = 0.5 / max(px_range, 1)`.

Mode 3 (`ui_im.draw.ring`) uses one quad per ring. uv is the vertex offset from the ring
centre in pixels. Even vertices carry the inner colour and radius, odd vertices the outer ones,
and quads start on a multiple of four vertices. `common.slang`'s `ui_ring` gives the output: at
distance `d = length(uv)` the colour blends linearly from inner to outer, and alpha is scaled by
`clamp(0.5 + outer - d, 0, 1) * clamp(0.5 + d - inner, 0, 1)` (inner factor 1 when inner is 0).
A fragment shader paired with `vs_ui` declares the ring parameters after the original four
varyings, as `ui_im.slang` does (semantics `RING0..2`), so their locations stay put.

UI push constants, 20 bytes: 0: u32 vertex_buf, 4: u32 texture, 8: u32 sampler,
12: f32 1/screen_width, 16: f32 1/screen_height.

## Voxel

### Quad8

One greedy-meshed face rectangle, two u32 words (hirsel.ai/voxel `mesh`).

| Word | Bits | Field |
| --- | --- | --- |
| 0 | 0..4, 5..9, 10..14 | x, y, z, voxel within the chunk |
| 0 | 15..19, 20..24 | w − 1, h − 1 |
| 0 | 25..27 | dir: 0 +Y, 1 −Y, 2 +X, 3 −X, 4 +Z, 5 −Z |
| 0 | 28..29, 30 | damage, emissive |
| 1 | 0..7 | AO of corners 0..3, two bits each |
| 1 | 8..19 | material id |
| 1 | 20..23 | sky visibility, 0..15 |
| 1 | 24..27 | tint id |

Corner `c` has `u = w` for c in {1, 2} else 0, and `v = h` for c in {2, 3} else 0 (after the AO
diagonal flip). Relative to `chunk_origin + (x, y, z)`, in voxels:

| dir | Corner | u runs along | v runs along |
| --- | --- | --- | --- |
| +Y | (u, 1, v) | x | z |
| −Y | (u, 0, h − v) | x | z |
| +X | (1, v, u) | z | y |
| −X | (0, v, w − u) | z | y |
| +Z | (u, v, 1) | x | y |
| −Z | (w − u, v, 0) | x | y |

### Voxel push

`shaders/voxel_forward.slang`, 40 bytes.

| Offset | Type | Field |
| ---: | --- | --- |
| 0 | u32 | visible_buf (32-byte `VisibleBlock` records) |
| 4 | u32 | quad_pool_buf (Quad8 records) |
| 8 | u32 | camera_ubo_buf (64-byte column-major `view_proj`) |
| 12 | u32 | camera_ubo_offset |
| 16 | f32 ×3 | sun direction |
| 28 | f32 | ambient scale |
| 32 | u32 | palette_buf: one RGBA8 word per material id, at `material_id * 4` |
| 36 | f32 | voxel_size: world units per voxel |

World position = `voxel_size * corner`. The `BlockDesc` AABBs the cull pass reads are in world
units, so the caller scales them by the same `voxel_size`.

## Mesh

The instanced static-mesh pipeline, `shaders/mesh_instanced.slang` (`vs_mesh`, `fs_mesh`), drawn
by `cmd.draw_mesh_instances` as `BIND_GRAPHICS`, `PUSH_CONST` (vertex stage, offset 0, 32
bytes), `BIND_INDEX` and `DRAW_INDEXED`. The index buffer holds vertex numbers.

Vertex, 24 bytes: 0: f32 ×3 position, 12: f32 ×3 face normal. Vertices are not shared between
faces, so shading is flat.

Instance, 64 bytes:

| Offset | Type | Field |
| ---: | --- | --- |
| 0 | f32 ×4 | row 0 of the 3×4 affine transform |
| 16 | f32 ×4 | row 1 |
| 32 | f32 ×4 | row 2; world = M · (position, 1) |
| 48 | u32 | color, RGBA8 |
| 52 | u32 ×3 | pad |

Normals are transformed by the cofactor of M's 3×3 part times the sign of its determinant, so
non-uniform scale and mirroring keep them outward.

Mesh push, 32 bytes: 0: u32 vertex_buf, 4: u32 instance_buf, 8: u32 camera_ubo_buf,
12: u32 camera_ubo_offset, 16: f32 ×3 sun direction, 28: f32 ambient. Color =
`instance_color * (ambient + (1 − ambient) * max(dot(n, normalize(sun)), 0))`.
