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

const TEXTURED: shader.Embedded = shader.embed(textured())
```

Use `bytebuf.as_bytes(TEXTURED.spirv)` as the Vulkan shader argument. Metal needs the source in `TEXTURED.metal` compiled into a library, then `bytebuf.as_bytes(TEXTURED.entry)` as the pipeline argument. gfx's binary library loader expects a metallib. The source also works with Metal's runtime source compiler. The library never runs a compiler tool or loads a shader file.

## Layout and values

* The third program argument is the push size in 32-bit words, up to 32. Push and storage offsets count words. Use `bits(Float, ...)` to read a packed float. `cast` converts numerically.
* Vulkan set 0 binds 4096 storage buffers at 0, 4096 sampled float textures at 1 and 32 samplers at 2. Metal uses the same arrays in that order at buffer 1 and push data at buffer 0. Indices may vary per invocation.
* Use `shader.link(vertex, fragment)` to check the interface. Vertex shaders emit `Position`, fragments emit `Color`. `Smooth(n)` and `Flat(n)` share locations 0 through 15. Use flat interpolation for integers. Declare each port once at top level. `VertexId` and `InstanceId` include the draw base.
* Values are local to the program that created them. Use equal shapes for arithmetic, `splat` for scalar broadcast and `scale` for vector times scalar. `Choose` selects already evaluated operands. Use `begin_if`, optional `otherwise` and `end` to guard memory operations. Validation errors identify the one-based instruction, or zero for the stage as a whole.

## Backend law

[The public API examples](laws.hirsel) compile the 24-byte UI vertex layout and its linear-light fragment shader, including paired ring vertices, seven varyings, text coverage and texture lookups. The test checks deterministic embedding and malformed programs. To validate the generated binaries independently, run from this directory with SPIRV-Tools on the test host.

```bash
set -eo pipefail
out=$(mktemp -d)
hirsel test . --all --exact hirsel.ai/gfx/shader@1/laws/shader_contract --grant Stdout --test-outputs "$out"
while read -r entry words metal; do
    printf %s "$words" | base64 -d > "$out/$entry.spv"
    printf %s "$metal" | base64 -d > "$out/$entry.metal"
    spirv-val --target-env vulkan1.3 "$out/$entry.spv"
done < "$out/hirsel.ai/gfx/shader@1/laws/shader_contract.stdout"
```

On Apple hardware, pass each emitted source to `MTLDevice.makeLibrary(source:options:)` and look up its entry by name. Pair `vs_ui` with `fs_ui_srgb` on a BGRA8 sRGB target.
