# Hirsel shaders for gfx

Bind `hirsel.ai/gfx/shader@1` from the gfx repository's `shader` directory under the alias `shader`. The library needs only `std@1`. Build a program once in Hirsel. Use `shader.artifact` for checked native dispatch, `shader.wgsl` for WebGPU, or `shader.hirsel_source` to generate static assets.

```hirsel
fn textured() -> shader.Program {
    let mut p = shader.program("fs_textured", Fragment, 2)
    let uv = shader.input(Smooth(0), shader.F2, mut p)
    let texture = shader.push(0, mut p)
    let sampler = shader.push(1, mut p)
    let color = shader.sample(texture, sampler, uv, mut p)
    shader.output(Color, color, mut p)
    take p
}

fn assets() -> String {
    result.unwrap(shader.hirsel_source(textured(), "textured_fs"))
}
```

Write the returned source into a consumer module. It needs only `std@1` and provides `shader_textured_fs(false)` for the Vulkan bytes, `msl_textured_fs()` for the Metal source, and `shader_textured_fs(true)` for the Metal entry name.

For in-memory use, `let asset = shader.embed(textured())` freezes the same data at initialization. Read the fields with `bytebuf.as_bytes(asset.spirv)`, `asset.metal` and `bytebuf.as_bytes(asset.entry)`. Hirsel constant evaluation cannot run this builder yet. The library never runs a compiler tool or loads a shader file.

Unsigned `Div` and `Rem` share one divisor rule. A scalar zero literal is rejected. Each dynamic zero lane uses a divisor of one, yielding the dividend for division and zero for remainder. The rules apply to SPIR-V, MSL and WGSL.

## Native dispatch and resource access

`let a = shader.artifact(p)?` validates the program and returns an opaque value containing the entry layout and native shader outputs. `shader.spirv_bytes(a)` returns little-endian SPIR-V 1.6 and `shader.msl(a)` returns Metal 3 source. For compute, pass `a` to `gfx.create_checked_compute_pipeline(mut ctx, a)?`. Load the matching library first on Metal.

`shader.layout(a)` returns a copy. `entry` and `stage` identify the entry point. `local_size` contains its three compute dimensions, or three zeros for graphics. `push_bytes` covers the full declared block. `shared_bytes` includes alignment between workgroup declarations and a 16-byte stride for three-lane vectors. Device limits apply at pipeline creation.

Each item in `uses` identifies the first instruction for a distinct push word and access. The possible accesses are `BufferRead`, `BufferWrite`, `BufferAtomic`, `TextureSample`, `TextureFetch` and `SamplerRead`. A buffer read followed by a write produces two items. A single word cannot select different resource classes. `Some(i)` identifies word `i` of the push block. An indirect selector gives `None`. Consumers must account for every possible resource of that class or reject the operation.

For code export, `shader.compile(p)?` exposes the entry, stage, SPIR-V words and Metal source. `shader.bytes_le` serializes the words for Vulkan.

## Direct Vulkan descriptors

`shader.emit_spirv_direct(p)?` returns little-endian SPIR-V 1.6 for Vulkan 1.3 pipelines with one descriptor per resource. Use set 0 and binding `i` for the resource selected by `shader.push(i, mut p)`. Supply a storage buffer, sampled image or separate sampler according to `shader.validated_layout(p)?.uses`. Scalar and four-word views of one buffer share a binding. Descriptor indexing is unnecessary.

Data at push word `i` keeps byte offset `4 * i`. The stage skips resource words, so they can be left unset. A stage with only resources has no push constant variable. A computed handle, a literal handle or a resource word also used as data produces `BadLayout` at the offending instruction. For the Gfx descriptor heap, use `shader.emit_spirv(p)?` or `shader.artifact(p)?`.

`shader.spirv_direct_mapped(p)?` returns the same binary and a list of `(instruction, start, end)` tuples. Each tuple maps one complete SPIR-V instruction to its one-based Gfx instruction. The zero-based byte range `[start, end)` counts from the beginning of the decoded little-endian module, including the 20-byte header. Ranges follow binary order. A Gfx instruction can appear several times and out of source order because annotations, constants and local declarations can precede their uses.

The map includes port decorations, strict math decorations, data push indices, workgroup array declarations, operation sequences, loop merges and conditional branches. Header and entry metadata, common types and constants, descriptor declarations, generated pointer types, function setup and teardown, labels, selection merges and unconditional branches have no source range. Resource-only push words, `otherwise` and `end` produce no separate entry. Leave a diagnostic in a gap unmapped.

## Direct Metal bindings

Use `shader.msl_direct_mapped(p)?` for a Metal 3 app that binds each resource on its render or compute encoder. The result contains MSL source and a list of `(instruction, start, end)` tuples. Look up the compiled function by its original entry name. The shader needs no argument buffer.

| Push word `i` selects | Metal binding | Valid word |
| --- | --- | --- |
| Data | Buffer 0, byte offset `4 * i` | 0–31 |
| Storage buffer | Buffer `i + 1` | 0–29 |
| Texture | Texture `i` | 0–31 |
| Sampler | Sampler `i` | 0–15 |

Use `shader.validated_layout(p)?.uses` to identify resources. Keep data at its original offsets and leave resource words unset. The shader omits buffer 0 when it reads no data words. The 32-word push block bounds texture indices even though Metal accepts indices through 127.

Each resource word gets one binding across all accesses, including scalar and four-word views of one buffer. On a buffer used by `atomic_add`, each lane of a four-word access uses a separate relaxed atomic operation. Indirect handles, mixed resource and data use, incompatible resource classes and out-of-range binding indices produce `BadLayout` at the offending instruction.

Ranges identify one-based instructions in order. Each range covers the code emitted for one instruction from `start` through the byte before `end`. Offsets count UTF-8 bytes from zero. The signature, hoisted array declarations, omitted temporaries, indentation, newlines and generated function return have no range.

## WebGPU

`shader.wgsl(p, false)?` binds each resource in group 0 at its push word index and reads the push block from group 1 binding 0. Use `shader.wgsl(p, true)?` only with immediate address space support. It reads the same words from immediates. Indirect resource selectors fail validation for this backend. Sampled textures require a filterable view. A fetch-only texture also accepts unfilterable floats.

`shader.wgsl_mapped(p, immediates)?` returns the same WGSL plus a list of `(instruction, start, end)` tuples. Each tuple maps the one-based instruction used in diagnostics to a zero-based, half-open UTF-8 byte range in the module. When a single-use left operand folds into the following infix expression, the operand and the operator with its right argument keep separate ranges in instruction order. Other ranges cover whole statements. Indentation, trailing newlines, signature declarations and generated glue are unmapped.

## Standalone backends

For multiple stages use a bundle. The [law](laws.hirsel) builds one for eleven entries. This smaller example takes a matching fullscreen vertex program and a culling kernel from the caller.

```hirsel
fn build(take vs: shader.Program, take cs: shader.Program) -> Result[shader.Bundle, shader.Diagnostic] {
    let fs = textured()
    shader.link(vs, fs)?
    shader.bundle([("screen_vs", take vs), ("textured_fs", take fs), ("cull", take cs)])
}
```

The `hirsel` field contains a complete module with the stage accessors and a `metal_library() -> Option[Bytes]` function. The `metal` field contains the same combined UTF-8 MSL that this function returns. Order follows the input list. The bundle rejects duplicate suffixes or entry names. Each compute entry can use its own group size.

* [Metal](../metal/README.md) accepts UTF-8 MSL. Load the combined bytes once with `gfx.load_shader_library(mut ctx, library)?`. A later call replaces the active library. Use `gfx.create_graphics_pipeline(mut ctx, shader_screen_vs(true), shader_textured_fs(true), desc)?` and `gfx.create_compute_pipeline(mut ctx, shader_cull(true), list.new(), 32, [64, 1, 1])?`. The stage arguments are UTF-8 function names.
* [Vulkan](../vulkan/README.md) takes little-endian SPIR-V bytes. Use `vulkan.create_graphics_pipeline(os, mut ctx, shader_screen_vs(false), shader_textured_fs(false), desc_bytes)?` and `vulkan.create_compute_pipeline(os, mut ctx, shader_cull(false), list.new(), 32, None)?`. With `None`, the backend reads the function name from the matching execution model's `OpEntryPoint`.
* Both examples assume a 32-byte cull push block, a 64×1×1 group and the corresponding platform service. Neither the shader package nor the generated module provides a platform service.

## Layout and values

* The third program argument is the push size in 32-bit words, up to 32. Push and storage offsets count words. Use `bits(Float, ...)` to read a packed float. `cast` converts numerically.
* Both native backends accept 128 push bytes. With the Gfx Metal heap, buffer 0 holds the push data. Buffer 1 points to a 65,792-byte Metal 3 argument buffer. Its 64-bit slots hold 4,096 GPU addresses starting at byte 0, 4,096 texture IDs starting at byte 32,768 and 32 sampler IDs starting at byte 65,536.
* The Gfx Vulkan heap binds 4,096 storage buffers at set 0 binding 0, 4,096 sampled float textures at binding 1 and 32 samplers at binding 2. On both heap backends sampler index 0 is linear and 1 is nearest. Indices may vary per invocation.
* Use `shader.link(vertex, fragment)` to check the interface. Vertex shaders emit `Position`. Fragments emit `Color` unless every path discards. `Smooth(n)` and `Flat(n)` share locations 0 through 15. Use flat interpolation for integers. Declare each port once at top level. `VertexId` and `InstanceId` include the draw base.
* `shader.discard(mut p)` ends a fragment block without writing color or depth. Close the block with `otherwise` or `end`, or finish the stage. A varying discard can leave a partial quad even after a branch merge or on the next loop iteration. Evaluate derivatives and implicit samples before that decision, or use explicit LOD. SPIR-V 1.6 uses `OpTerminateInvocation`.
* Values are local to the program that created them. Use equal shapes for arithmetic, `splat` for scalar broadcast and `scale` for vector times scalar. `Choose` selects already evaluated operands. Use `begin_if`, optional `otherwise` and `end` to guard memory operations. Validation errors identify the one-based instruction, or zero for the stage as a whole.
* `read_vector` reads consecutive 32-bit words. `read_mat4` reads four float4 columns. Feed these and a float4 into `transform`. For short tables such as a palette, `lookup` selects an already evaluated value and clamps the unsigned index to the last element.
* `field(word, start, width, mut p)` extracts an unsigned field from a uint. `signed_field` sign-extends the result into an int. Both count bits from the least significant bit and check the range during validation.
* `bounded_index(x, last, mut p)` truncates a scalar float and clamps it to the inclusive unsigned range `0..=last`. Negative values and NaNs yield zero. Positive overflow and positive infinity yield `last`. Supply the last legal index of a nonempty resource. For unsigned `binary(Rem, x, divisor, mut p)`, a literal scalar zero is invalid. A dynamic zero lane yields zero through a divisor of one.
* `sample` uses implicit derivatives in a fragment stage. `sample_lod` accepts a float level and `fetch` reads a texel by int2 coordinate and unsigned mip. The validator checks stages, types, lexical scope and uniform control flow at implicit samples, derivatives and group barriers. Callers must establish runtime address bounds.

## Compute and control flow

* `Compute(x: 8, y: 1, z: 1)` declares eight invocations per group. SPIR-V records the local size in the entry execution mode. Metal uses the pipeline's local size for direct and indirect dispatch. Read `GridId` as `shader.U3` and `LocalIndex` as `shader.U`.
* Use `local` with an initial value and `get` and `set` to carry values across branches and loop iterations. `begin_loop` repeats through `end`. Include a `break_if` for the innermost loop. `continue_if` jumps to its next iteration. A value defined in a branch or loop expires at its end.
* In 1.1, `shared_array(element, count, mut p)` declares a plain workgroup array of numeric scalars or vectors. Each has its own length. Use `shared_store_at(array, index, value, mut p)` and `shared_load_at(array, index, mut p)` in any block. Indices must be unsigned scalar words. Literal bounds are checked. The caller proves dynamic bounds.
* `shared_word` declares an independent atomic uint at entry. Initialize it with `shared_store` from one invocation before other invocations read it. `shared_add` and storage-buffer `atomic_add` are relaxed and return the previous value.
* `group_barrier` synchronizes workgroup memory. Place one after filling a tile and another before overwriting it. Every invocation must reach the same barriers in the same order. The validator checks branch conditions and loop exits for uniformity at each barrier.

## Floating point

`unary(Exp, x, mut p)` computes the natural exponential. `Log` computes the natural logarithm and `Tanh` computes hyperbolic tangent. All three accept float scalars and vectors. `fast(p)` permits contraction and is the default. `strict(p)` changes code generation for basic arithmetic.

* SPIR-V decorates float add, subtract, multiply and divide with `NoContraction`. The [Vulkan SPIR-V environment](https://docs.vulkan.org/spec/latest/appendices/spirvenv.html) says “If the NoContraction decoration is applied then operations may not be rearranged”. This covers the decorated operations, including the multiply and add of a possible fused operation. No rounding, denormal-preservation or signed-zero/infinity/NaN mode is requested. The device may flush denormals.
* Metal emits `#pragma STDC FP_CONTRACT OFF` at the start of the function. The [Metal Shading Language specification](https://developer.apple.com/metal/Metal-Shading-Language-Specification.pdf), section 1.6.3, says “Using off disables contractions”. Reassociation is a separate optimization. This API makes no Metal reassociation or cross-device bit identity guarantee.

The Vulkan single-precision tables give “Correctly rounded” for add, subtract and multiply, 2.5 ULP for division with a nonzero divisor magnitude in [2⁻¹²⁶, 2¹²⁶], 3 + 2|x| ULP for exp and 2 ULP for inverse square root. Log has “3 ULP outside the range [0.5, 2.0]” and absolute error below 2⁻²¹ inside it. Tanh inherits sinh/cosh using (exp(x) ± exp(−x))/2.

The [dispatch law](../tests/headless/compute.hirsel) checks log(1.5) against 2⁻²¹ and tanh(1) against a conservative absolute bound of 1.25 × 10⁻⁶. At ±1 the two exponential errors are bounded by 5 × 2⁻²² and 5 × 2⁻²⁵. Half their sum plus 2⁻²³ for rounding bounds each half-sum or half-difference. Propagating both errors through the ratio and adding 2.5 × 2⁻²⁴ for division gives less than the chosen bound. The strict test squares 1 + 2⁻²³ then subtracts 1 + 2⁻²². Separate rounding to nearest leaves zero, while a fused operation retains 2⁻⁴⁶. Scaling that residue and iterating an exact recurrence makes the readback distinguish the two paths.

## Backend law

[The public API examples](laws.hirsel) compile the 24-byte UI vertex layout and its linear-light fragment shader, including paired ring vertices, seven varyings, text coverage and texture lookups. The test checks deterministic embedding and malformed programs. To validate the generated binaries independently, run from this directory with SPIRV-Tools on the test host.

```bash
set -eo pipefail
mkdir -p .hirsel
out=$(mktemp -d .hirsel/shaders.XXXXXXXX)
hirsel test . --all --exact hirsel.ai/gfx/shader@1/laws/shader_contract --grant Stdout --test-outputs "$out"
while read -r entry data; do
    if [[ "$entry" == library ]]; then
        printf %s "$data" | base64 -d | gzip -dc > "$out/library.metal"
    else
        printf %s "$data" | base64 -d | gzip -dc > "$out/$entry.spv"
        spirv-val --target-env vulkan1.3 "$out/$entry.spv"
    fi
done < "$out/hirsel.ai/gfx/shader@1/laws/shader_contract.stdout"
```

On Apple hardware, pass `library.metal` to `MTLDevice.makeLibrary(source:options:)` with default options and look up each entry by name. Pair `vs_ui` with `fs_ui_srgb` on a BGRA8 sRGB target. The [compute example](cull_law.hirsel) compacts 48-byte block descriptors into 32-byte visible blocks and updates indirect draw arguments. It uses six frustum planes, face culling, a workgroup prefix allocation and a global atomic reservation.

`shader.compact_layout(p)` and generated `compact_<entry>()` carry the same eight unsigned words. In order they are the workgroup width, instance scale, record stride in words, output slot word, indirect slot word, count word, push word count and direct storage read mask. Bit `i` marks a storage read through push word `i` in the 128-byte push block. Compaction accepts direct storage inputs. Guard reads explicitly before computing the record, including lanes beyond the final item. Pass this descriptor and packed arguments to [Gfx submission](../README.md#compacting-an-indexed-draw), which resets all five command words and orders the producer and its indirect reader.

The [graphics examples](graphics_law.hirsel) also cover a full-screen triangle and display grade, a water vertex transform, a depth fragment and a filtered atlas fragment. The last combines a shadow texel read with a bit-mask loop and explicit-LOD distance-field sampling. It exercises shader operations in isolation from the full material and lighting passes.

The [voxel examples](voxel_law.hirsel) share packed Quad8 corner selection, ambient occlusion and face orientation across three instanced vertex programs. The sun pass reads full blocks, the main pass reads compacted blocks and the glass pass unpacks signed coordinates from translucent instance records.

For a scalar float, `shader.unary(RoundF16, x, mut p)` rounds to binary16
and returns that value in a float register. `shader.requires_f16(p)` reports
whether this stage needs half precision. WGSL then includes `enable f16;`
and SPIR-V declares Float16 and StorageBuffer16BitAccess. A program without
that operation requests neither capability. Before creating a Vulkan
device, combine the feature requirements of the stages that will run on
it and set `HGFX_FLAG_SHADER_F16` if any requires it. Pass stage requirements in `opts.shaders` when creating a
WebGPU command context. For a stage using `RoundF16`, include
`{ requiredFeatures: ['shader-f16'] }`. With a [direct pipeline](../docs/webgpu.md#native-hirsel-entries),
request that feature on the device yourself. An adapter missing a requested feature is rejected before use.
