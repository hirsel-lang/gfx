# Hirsel shaders for gfx

Bind `hirsel.ai/gfx/shader@1` from the gfx repository's `shader` directory under the alias `shader`. The library needs only `std@1`. Build a program once in Hirsel. `shader.compile` returns the entry name, stage, SPIR-V 1.6 words and Metal 3 source. `shader.bytes_le` serializes the words for Vulkan.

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

Write the returned source into a consumer module. It needs only `std@1` and provides `shader_textured_fs(false)` for the Vulkan bytes, `msl_textured_fs()` for the Metal source, and `shader_textured_fs(true)` for the Metal entry name. Compile the Metal source into a library before looking up that name. gfx's binary library loader expects a metallib. The source also works with Metal's runtime source compiler.

For in-memory use, `let asset = shader.embed(textured())` freezes the same data at initialization. Read the fields with `bytebuf.as_bytes(asset.spirv)`, `asset.metal` and `bytebuf.as_bytes(asset.entry)`. Hirsel constant evaluation cannot run this builder yet. The library never runs a compiler tool or loads a shader file.

## Layout and values

* The third program argument is the push size in 32-bit words, up to 32. Push and storage offsets count words. Use `bits(Float, ...)` to read a packed float. `cast` converts numerically.
* Vulkan set 0 binds 4096 storage buffers at 0, 4096 sampled float textures at 1 and 32 samplers at 2. Metal uses the same arrays in that order at buffer 1 and push data at buffer 0. Indices may vary per invocation.
* Use `shader.link(vertex, fragment)` to check the interface. Vertex shaders emit `Position`, fragments emit `Color`. `Smooth(n)` and `Flat(n)` share locations 0 through 15. Use flat interpolation for integers. Declare each port once at top level. `VertexId` and `InstanceId` include the draw base.
* Values are local to the program that created them. Use equal shapes for arithmetic, `splat` for scalar broadcast and `scale` for vector times scalar. `Choose` selects already evaluated operands. Use `begin_if`, optional `otherwise` and `end` to guard memory operations. Validation errors identify the one-based instruction, or zero for the stage as a whole.
* `read_vector` reads consecutive 32-bit words. `read_mat4` reads four float4 columns. Feed these and a float4 into `transform`. For short tables such as a palette, `lookup` selects an already evaluated value and clamps the unsigned index to the last element.
* `field(word, start, width, mut p)` extracts an unsigned field from a uint. `signed_field` sign-extends the result into an int. Both count bits from the least significant bit and check the range during validation.
* `sample` uses implicit derivatives in a fragment stage. `sample_lod` accepts a float level and `fetch` reads a texel by int2 coordinate and unsigned mip. Keep derivative operations in uniform control flow where their values matter. The validator checks stages, types and lexical scope, without proving uniformity or runtime address bounds.

## Compute and control flow

* `Compute(x: 64, y: 1, z: 1)` matches the gfx Metal dispatch size. SPIR-V records the local size in the entry execution mode. Metal dispatch dimensions come from the host. Read `GridId` as `shader.U3` and `LocalIndex` as `shader.U`.
* Use `local` with an initial value and `get` and `set` to carry values across branches and loop iterations. `begin_loop` repeats through `end`. Include a `break_if` for the innermost loop. `continue_if` jumps to its next iteration. A value defined in a branch or loop expires at its end.
* `shared_word` allocates an uninitialized atomic uint. Initialize it with `shared_store` from a designated invocation, then call `group_barrier` at entry scope before other invocations read it. The barrier synchronizes workgroup memory. `shared_add` and storage-buffer `atomic_add` are relaxed and return the previous value.

## Backend law

[The public API examples](laws.hirsel) compile the 24-byte UI vertex layout and its linear-light fragment shader, including paired ring vertices, seven varyings, text coverage and texture lookups. The test checks deterministic embedding and malformed programs. To validate the generated binaries independently, run from this directory with SPIRV-Tools on the test host.

```bash
set -eo pipefail
out=$(mktemp -d)
hirsel test . --all --exact hirsel.ai/gfx/shader@1/laws/shader_contract --grant Stdout --test-outputs "$out"
while read -r entry words metal; do
    printf %s "$words" | base64 -d | gzip -dc > "$out/$entry.spv"
    printf %s "$metal" | base64 -d | gzip -dc > "$out/$entry.metal"
    spirv-val --target-env vulkan1.3 "$out/$entry.spv"
done < "$out/hirsel.ai/gfx/shader@1/laws/shader_contract.stdout"
```

On Apple hardware, pass each emitted source to `MTLDevice.makeLibrary(source:options:)` and look up its entry by name. Pair `vs_ui` with `fs_ui_srgb` on a BGRA8 sRGB target. The [compute example](cull_law.hirsel) compacts 48-byte block descriptors into 32-byte visible blocks and updates indirect draw arguments. It uses six frustum planes, face culling, a workgroup prefix allocation and a global atomic reservation.

The [graphics examples](graphics_law.hirsel) also cover a full-screen triangle and display grade, a water vertex transform, a depth fragment and a filtered atlas fragment. The last combines a shadow texel read with a bit-mask loop and explicit-LOD distance-field sampling. It exercises shader operations in isolation from the full material and lighting passes.

The [voxel examples](voxel_law.hirsel) share packed Quad8 corner selection, ambient occlusion and face orientation across three instanced vertex programs. The sun pass reads full blocks, the main pass reads compacted blocks and the glass pass unpacks signed coordinates from translucent instance records.
