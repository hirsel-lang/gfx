# WebGPU backend

The browser backend runs the same `hgfx_*` resource model and command
stream as the Vulkan and Metal backends under WebGPU. Shaders keep their
native source. A build-time specialization maps the bindless heap onto
fixed WebGPU bindings.

## Native Hirsel entries

`createDirectPipeline` in `web/hgfx_webgpu.js` takes a `GPUDevice` and
a linked graphics, compute or map product, or explicit WGSL stages. It sends each
source to WebGPU unchanged. Select the product before requesting the device.

| Profile | Reflected product | Raw stage | Push ABI |
| --- | --- | --- | --- |
| `storage` | `web` | `wgsl` | Group 1 binding 0, read-only storage |
| `immediate` | `web-immediate` | `wgsl-immediate` | `setImmediates` at byte offset 0 |

```sh
hirsel build . --gpu post.gpu.json --emit web -o post.json
hirsel build . --gpu post.gpu.json --emit web-immediate -o post-immediate.json
hirsel build . --gpu map.gpu.json --emit web -o map.json
hirsel build . --gpu copy.gpu.json --emit wgsl -o copy.wgsl
hirsel build . --gpu copy.gpu.json --emit wgsl-immediate -o copy-immediate.wgsl
```

Use the immediate profile when the browser supports the
`immediate_address_space` WGSL feature and the adapter's `maxImmediateSize`
covers the push block. Request that limit on the device. Both profiles
accept up to 128 bytes in whole words.

If creation reports a missing `immediate_address_space` feature, load the
storage product. If it reports a small device `maxImmediateSize`, compare
the requested bytes with the adapter limit. You can request a new device
with that limit when the adapter supports it. Otherwise use the storage
product. These errors occur before creating shader modules. Gfx leaves
the choice of product and device to the host.

### Linked graphics

Pass the parsed compiler product as `linked`, plus `targets` and optional
render state. The product supplies both entry points, the profile, field
order, types and per-stage resource uses. For a post pass with a scene
texture, sampler and grading parameters, use the Hirsel parameter names.

```js
import { createDirectPipeline } from './web/hgfx_webgpu.js';

const linked = await (await fetch('post.json')).json();
const requiredLimits = {};
if (linked.product === 'web-immediate') {
  const bytes = Math.max(linked.vertex.push_bytes, linked.fragment.push_bytes);
  if (!navigator.gpu.wgslLanguageFeatures.has('immediate_address_space') ||
      !(adapter.limits.maxImmediateSize >= bytes)) throw Error('Load the storage product');
  requiredLimits.maxImmediateSize = bytes;
}
const device = await adapter.requestDevice({ requiredLimits });
const post = await createDirectPipeline(device, { linked, targets: [{ format: 'rgba8unorm' }] });
const args = { texture: scene.createView(), sampler: device.createSampler(),
  gamma: 0.5, bearing: 0, dust: 0, strength: 0, pulse: 0, live: 0 };
await post.submit({ args }, (encoder, bind) => {
  const pass = encoder.beginRenderPass(renderPassDescriptor);
  bind(pass);
  pass.draw(3);
  pass.end();
});
```

Supply every named field once. Use numbers in range for `u32` and `i32`,
finite numbers representable as `f32`, and `GPUTextureView`, `GPUSampler`
or `GPUBuffer` objects for resources. Gfx binds only resources used by the
stages and rejects aliases involving a writable buffer. Explicit `entries`
and `push` belong to the raw WGSL form.

`await post.reload(nextProduct)` accepts compatible shader edits. Gfx
verifies the compiler's interface digest at creation and compares the full
interface on reload, including field order, stage ports and resource access.
Rebuild the host and pipeline when this interface changes. The caller owns
artifact and edition checks when loading a build.

For both linked and raw pipelines, `reload` returns `{ status, compiledStages }`.
Gfx compares the exact WGSL for each stage after checking the interface.
A fragment-only edit normally reports `{ status: 'rebuilt', compiledStages:
['fragment'] }`. Repeating the active sources reports `unchanged`. Returning
to the previous successful sources reports `restored`. Both reuse the
complete pipeline. A new combination of two cached stages still needs a
pipeline build and can report `rebuilt` with an empty list. Each pipeline
keeps only its active and previous successful variants on its own device.

Use an `AbortController` to supersede an edit still compiling. Pass
`{ signal: controller.signal }` as the second argument to `reload`, then
call `controller.abort()` before requesting the newer edit. WebGPU can
finish the old compilation in the background. Its promise rejects with
the abort reason and it cannot change the active or previous variant.
Overlapping requests without cancellation are rejected. Device loss
also rejects an unchanged edit or an undo.

### Device diagnostics

When creation or reload of a linked pipeline fails, Gfx asks only newly
compiled modules for compilation errors. If available, `error.diagnostics`
lists the failing `stage`, `entry`, product `edition` and WebGPU `message`,
`lineNum`, `linePos`, `offset` and `length` for each error. The device error
keeps its type and cause. If it cannot carry diagnostics, the wrapper's
`cause` is the original error. Raw WGSL keeps its usual device errors.

Each diagnostic's `site` points into the submitted Hirsel sources. Spans
carry `path`, `module`, `sha256`, half-open UTF-8 byte offsets `start` and
`end`, and one-based `line` and `column`. Check the digest against the file
before highlighting it. `site.generated` marks a generated operation.
`site.calls` runs from the innermost helper to the entry, with a `stack`
name, `declaration` span and `call` span per frame. The entry's call is null.
Missing positions, gaps in the WGSL map and invalid source references
leave `site` null.

### Linked compute and maps

A map returns one word per lane. For example, put this entry in
`map.hirsel` and select it from `map.gpu.json`.

```hirsel
pub fn project(i: u32, table: gpu.Read, scale: u32) -> u32 {
    int.wrapping_mul(gpu.load(table, i), scale)
}
```

```json
{"stage":"map","product":"web","entry":"project","workgroup":[64,1,1],"sources":["map.hirsel"]}
```

The compiler supplies the lane index. Allocate storage buffers on the
same device and pass the two added parameters by name.

```js
const linked = await (await fetch('map.json')).json();
const map = await createDirectPipeline(device, { linked });
await map.dispatch({ table, scale: 23, map_count: count, map_output: output });
```

Gfx checks the output can hold `count` words and rounds the dispatch up
using `linked.compute.workgroup`. The generated shader guards the tail.
The caller owns bounds for application-specific reads such as `table[i]`.
For a general compute entry use `await kernel.dispatch(args, [x, y, z])`
with explicit workgroup counts. Gfx checks both workgroup size and counts
against the device. A zero count in any dimension skips the submission,
including the encoding callback.

To include other commands, use `submit` with a synchronous callback.
For linked compute the callback's second argument binds **and dispatches**.
Omit `workgroups` for a map. Await the result before reusing a readback.

```js
await kernel.submit({ args, workgroups: [x, y, z] }, (encoder, dispatch) => {
  const pass = encoder.beginComputePass();
  dispatch(pass);
  pass.end();
  encoder.copyBufferToBuffer(output, 0, readback, 0, bytes);
});
```

Both forms support `reload` with the same checks as linked graphics.
Stage kind and workgroup size are part of the compute interface.
For `web-immediate`, use `linked.compute.push_bytes` as the required limit.

### Multiple pipelines on one encoder

Use `submitDirect` to feed one dispatch's output to the next without
waiting on the CPU. For example, run the map above twice in one compute
pass, alternating two storage buffers. Both must hold `count` words.
Give `table` the additional `COPY_SRC` usage and create `readback` with
`COPY_DST | MAP_READ`.

```js
import { submitDirect } from './web/hgfx_webgpu.js';

await submitDirect(device, (encoder, bind) => {
  const pass = encoder.beginComputePass();
  bind(pass, map, { args: { table, scale: 23, map_count: count, map_output: output } });
  const wrote = bind(pass, map, { args: { table: output, scale: 2, map_count: count, map_output: table } });
  pass.end();
  if (wrote) encoder.copyBufferToBuffer(table, 0, readback, 0, 4 * count);
});
```

Call `bind(pass, pipeline, input)` at least once during the synchronous
callback. Use pipelines and resources from the same device, open passes
on the supplied encoder and end each pass yourself. Each bind takes the
same input as `pipeline.submit`. Linked compute dispatches automatically,
including `bind(pass, kernel, { args, workgroups: [x, y, z] })`. For graphics,
call `draw` after binding in a render pass. For explicit WGSL compute,
call `dispatchWorkgroups` after binding.

A zero-sized linked dispatch returns `false` and leaves the pass unchanged.
Every other successful bind returns `true`. Gfx submits the encoder once
even if the only bind or all binds were empty. Copies and other commands
still run, so guard a copy as above if it depends on new output. The
single-pipeline `submit` and `dispatch` methods skip zero-sized work entirely.

Gfx discards the recording if the callback throws, returns a promise or
any bind fails, even if the callback catches that failure. The binder
expires when the callback returns. WebGPU can report validation errors
after submission. The returned promise waits for queue completion and
validation, then releases this submission's push buffers and reports any
failure. Callers own their resources throughout.

### Explicit WGSL

Use the single-stage products or `shader.wgsl(program, immediates)`.
Supply a typed array or DataView covering exactly `pushBytes` bytes.

Group 0 uses each resource's push word index as its binding number. Supply
WebGPU layout entries in `bindings` and matching bind group entries in
`submit`. Use `read-only-storage` for read buffers and `storage` for writable
or atomic buffers. A sampled float texture needs a filterable view and a
filtering sampler. A fetch-only binding accepts `unfilterable-float`.
The device validates actual resources against the pipeline's layouts.

For example, a compute entry with a source buffer, destination buffer and
count in that order can dispatch as follows. The resource slots remain in
the push block and the actual buffers come from group 0.

```js
import { createDirectPipeline } from './web/hgfx_webgpu.js';

const visibility = GPUShaderStage.COMPUTE;
const kernel = await createDirectPipeline(device, {
  profile: 'storage', pushBytes: 12,
  bindings: [
    { binding: 0, visibility, buffer: { type: 'read-only-storage' } },
    { binding: 1, visibility, buffer: { type: 'storage' } },
  ],
  compute: { entryPoint: 'copy_words', code: wgsl },
});
const entries = [
  { binding: 0, resource: { buffer: source } },
  { binding: 1, resource: { buffer: destination } },
];
await kernel.submit({ entries, push: new Uint32Array([0, 0, count]) }, (encoder, bind) => {
  const pass = encoder.beginComputePass();
  bind(pass);
  pass.dispatchWorkgroups(Math.ceil(count / localSizeX));
  pass.end();
});
```

For rendering, supply `vertex` and `fragment` stages with `code` and
`entryPoint`, plus the usual WebGPU state such as `fragment.targets`.
Call `bind(pass)` inside a synchronous recording callback. Gfx finishes
the encoder and submits the work. The returned promise settles after
queue completion and releases its own push buffer. Callers retain ownership
of their buffers, textures and device. Binding validation failures reject
with `GPUValidationError`.

`await kernel.reload({ compute: newSource })` replaces only WGSL. A render
reload takes both `vertex` and `fragment` source strings. Entry names,
layouts, profile and pipeline state stay fixed. Keep the workgroup and
push conventions compatible with the host. A failed reload leaves the last
valid pipeline active. In-flight submissions retain their original pipeline.

### Direct checks

Run `node --test tests/web/test_direct.mjs` for reflection, completion and
refusal cases. In a browser, `tests/web/direct.js` exports
`linkedPostProbe(adapter, linked, halfAlpha)` for the post pair above. Pass
a fresh adapter, the parsed product and a second product built for the
same profile with only the final fragment alpha changed from `1.0f32` to
`0.5f32`. The probe creates and destroys its device and checks three gamma
values, failed and cancelled edits, the changed pixel and undo.
`linkedMapProbe(device, linked)` checks the map above
at zero, one and around a workgroup boundary, including untouched tail words,
an undersized output and a forbidden alias. The caller owns this device.

The [3D histogram](../tests/compute/README.md) runs one Hirsel compute
entry through WebGPU, Vulkan and Metal. `linkedHistogramProbe(device, linked)`
checks the grid and local indices, atomic return values, unsigned counter
wraparound, alias rejection and untouched memory on both WebGPU profiles.

For `directProbe(device, profile, sources, width, pushWords)`, supply WGSL
strings keyed by `vs_post`, `fs_post` and `cs_voxel_cull`, the cull
workgroup width and the cull push length in words. The default 64 and 8
match the `wgsl_contract` shader law. Its stdout rows contain the profile,
entry name and base64-encoded gzip source. The probe checks readback pixels,
unordered records, draw arguments, incompatible bindings and pipeline reloads.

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

Every Slang heap module starts with `diagnostic(off, derivative_uniformity);`.
These shaders call `ddx`, `ddy`, `fwidth` and implicit-LOD `Sample`
under per-pixel branches. Vulkan and Metal define these results per quad,
and this directive keeps the same semantics. `build_wgsl.py` adds it only
when absent so compilers that emit it natively are never duplicated.

The command backend uses `var<immediate>` and `setImmediates` when WGSL
advertises `immediate_address_space` and the adapter reports a positive
`maxImmediateSize`. Both matter. Chrome 147 can report 64 bytes with
the language feature absent. In that case the backend rewrites the
library's immediate block to dynamic read-only storage at
`@group(1) @binding(0)`, which supports the full 128-byte native limit.
With immediate data enabled, the device limit applies. A larger push
block returns `HGFX_ERR_UNSUPPORTED`. Explicit direct products use the
profile chosen at build time.

## Bindings

For the Slang shaders, group 0 holds the whole heap.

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
is a sampled texture that is also depth or multisampled. When the adapter
lacks `float32-filterable`, slots 6 and 7 (`bindings 9..10`) are declared
`unfilterable-float` and `hgfx_s1` (nearest) is `non-filtering`, so up to
two sampled `R32_FLOAT` textures (read with `textureLoad`) remain usable
alongside filterable formats in slots 0..5. Each
slot keeps its texture until the texture is destroyed. During a render
pass, a placeholder texture fills the slot of any texture that pass writes
as an attachment, so a pass cannot sample its own attachment.

## Host library

`web/hgfx_webgpu.js` is an ES module with the `hgfx_*` API as methods on
a context. Its constants have the values in `c/hgfx.h`.
`hgfx.create({canvas | width, height, flags})` returns the context or
throws an `Error` whose `code` is the native status. `surfaceInfo` reports
`HGFX_BACKEND_WEBGPU` (3).

Calls that block natively return promises: `create`,
`createComputePipeline`, `createGraphicsPipeline`, `frameBegin`, `waitIdle`
and `download`. So does `loadShaderLibrary`, which has no native
counterpart. `tryFrameBegin` never waits. Every other call returns the
native status code, or a handle or `null`, and `ctx.lastError` names the
reason for the most recent refusal. A Hirsel consumer that runs in wasm
therefore needs an async boundary (JSPI or an async FFI) only for those
seven calls.

Pipelines are created from a shader library: the `manifest.json` written
by `shaders/build_wgsl.py` plus the WGSL sources, loaded with
`ctx.loadShaderLibrary({manifest, sources})`. Entries are named by their
WGSL entry function.

Command bytes are decoded by `web/hgfx_cmd.wasm`, which is
`c/hgfx_cmd.c` built for wasm32 by `web/build_wasm.sh`. Packet framing and
argument checks are therefore the native code. CI rebuilds the module with
LLVM 21 and checks that it matches the committed bytes. Another LLVM
release can emit other bytes.

The adapter must expose `indirect-first-instance`; without it `create`
fails with `HGFX_ERR_UNSUPPORTED`. When `maxImmediateSize` is 0 or
absent, push constants fall back to a dynamic read-only storage buffer at
`@group(1) @binding(0)`. `HGFX_FLAG_HDR` is refused with
`HGFX_ERR_UNSUPPORTED`.

## Refusals

Where the native backend returns a code, this backend returns the same
code: unknown buffers, pipelines and textures, a swapchain pass without
an acquired image, a render-to-sampled barrier inside a pass, and
`HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT` (`HGFX_ERR_UNSUPPORTED`; the
capability bit is clear). WebGPU validates more than Vulkan does, so
these streams are refused before they reach the device:

| Stream | Code |
| --- | --- |
| Draw outside a render pass, or a copy, fill or texture copy inside one | `HGFX_ERR_INVALID_CMD` |
| Copy, fill, index or indirect range outside its buffer | `HGFX_ERR_INVALID_CMD` |
| Fill offset or size not a multiple of 4 | `HGFX_ERR_INVALID_CMD` |
| Texture copy from a texture without `HGFX_TEX_TRANSFER_SRC` | `HGFX_ERR_INVALID_CMD` |
| Copy offset or size not a multiple of 4 | `HGFX_ERR_UNSUPPORTED` |
| Render area smaller than the attachments | `HGFX_ERR_UNSUPPORTED` |
| Resolve of an `HGFX_FORMAT_R32_FLOAT` attachment (WebGPU cannot resolve `r32float`) | `HGFX_ERR_UNSUPPORTED` |
| Texture copy row pitch or offset not a multiple of 4 | `HGFX_ERR_UNSUPPORTED` |
| Viewport outside the render target, or depth range outside 0 <= min <= max <= 1 | `HGFX_ERR_UNSUPPORTED` |
| Depth bias constant that is not an integer | `HGFX_ERR_UNSUPPORTED` |
| Camera latch offset not a multiple of 4 | `HGFX_ERR_UNSUPPORTED` |

WebGPU writes whole 4-byte words, so an upload whose offset is not a
multiple of 4 is refused with `HGFX_ERR_UNSUPPORTED`. So is an upload whose
length is not a multiple of 4, unless it ends at the buffer end. That
last word is padded into the allocation slack.

A refused stream leaves the frame active and unencoded, as it does
natively.

`DISPATCH_INDIRECT` cannot read arguments from the arena while the arena
is bound to the same compute pass. The encoder therefore copies the 12
argument bytes to a per-frame ring buffer first. A copy within one buffer
goes through a scratch buffer. A pipeline that uses dynamic cull or depth
bias gets a variant per state, created synchronously the first time a
frame uses it.

## Frames, canvas and loss

A canvas context sizes its drawable from a `ResizeObserver`
(`devicePixelContentBoxSize`), or from `ctx.resize(w, h)`. After a size
change, `tryFrameBegin` returns `HGFX_STATUS_RECREATE` and leaves the
surface as it was. `frameBegin` applies the new size and returns
`HGFX_STATUS_RESIZED`, and the next begin acquires an image of the new
size. A hidden document returns `HGFX_STATUS_OCCLUDED`. `tryFrameBegin`
returns `HGFX_STATUS_BUSY` while the frame slot's previous submission is
still on the GPU. There are two frames in flight. The swapchain image is
acquired at begin and presented when the task that submitted it ends.

After the device is lost (`device.lost`, or `ctx.forceLoss()` in tests),
every call returns `HGFX_ERR_DEVICE_LOST` or `null`. To recover, destroy
the context and create a new one. A handle from the old context passed to
the new one is refused with `HGFX_ERR_INVALID_ARG`.

## Input

A canvas context feeds the native input model from DOM events.
`pollInput`, `pollPointerSamples` and `drainRawMouse` write the native
16-byte event and 48-byte pointer-sample records into caller storage. As
in `c/hgfx_internal.h`, the event ring keeps 511 events and the sample
queue keeps 512 samples. Both drop the oldest entry on overflow, and the
sample queue's metadata word 0 counts every drop. A headless context has
no input.

- **Motion** comes from one source: `pointermove`, with each of its
  coalesced events consumed once. `movementX` and `movementY` become
  signed 16.16 counts, so fractional movement is kept. A pointermove
  without movement (a chorded button change) queues no motion sample.
- **Button edges** come from the `buttons` mask of every pointer event, so
  a press while another button is held keeps its place among the motion
  samples. A button's code is its bit index: 0 primary, 1 secondary,
  2 auxiliary, 3 back, 4 forward. This is the Cocoa numbering and the
  bit order of `buttons_mask`. Wayland reports evdev codes (0x110 and up)
  instead.
- **Keys** arrive as `HGFX_EVENT_KEY_DOWN` and `HGFX_EVENT_KEY_UP`, with
  the USB HID keyboard usage of `KeyboardEvent.code` (page 0x07). A code
  outside the table arrives as 0. A printable key also produces
  `HGFX_EVENT_TEXT_CHAR` with its code point. Auto-repeat and keys typed
  into editable elements are skipped.
- **Focus** sends `HGFX_EVENT_FOCUS` on window focus and blur. Resizes send
  `HGFX_EVENT_RESIZE` with the drawable size in pixels. The page owns
  closing, so `HGFX_EVENT_CLOSE` is never sent.
- **Epoch boundaries:** `HGFX_POINTER_FOCUSED` means the document is
  visible and focused, and the pointer is over the canvas or locked to it.
  `HGFX_POINTER_CAPTURED` means pointer lock on the canvas.
  `HGFX_POINTER_RAW` means that lock was granted with unadjusted movement.
  Any change starts a new epoch and queues an `HGFX_POINTER_EPOCH` sample,
  and motion and edges are queued only while focused. Lock loss, blur and
  a hidden tab are therefore all boundaries.
- **Lock and placement:** `setCursorLocked(1)` requests pointer lock,
  unadjusted when supported, and returns `HGFX_OK`. The outcome arrives at
  the next boundary. A denied request leaves the flags unchanged.
  `setWindowPlacement` with kind 1 (borderless) needs transient user
  activation, as both browser APIs do. A page cannot list displays or
  switch modes, so `getDisplays`, `getDisplayModes` and kind 2 return
  `HGFX_ERR_UNSUPPORTED`.
- **Clipboard:** `setClipboardText(bytes)` and `getClipboardText()` are
  async and use `navigator.clipboard.writeText` and `readText`. The page
  must be focused, a write usually needs transient user activation and a
  read needs the clipboard-read permission; a refusal is
  `HGFX_ERR_UNSUPPORTED`. Text that is not UTF-8 is `HGFX_ERR_INVALID_ARG`.
  `getClipboardText()` resolves to `{ status, bytes }`, with status
  `HGFX_STATUS_NO_TEXT` when there is no text. A headless context keeps one
  clipboard per realm.

Motion and edge samples carry `HGFX_POINTER_CLOCK_BROWSER` (24, the
combination of both clock bits). Their `time_ns` is the DOM event
timestamp: nanoseconds since `performance.timeOrigin` of the page, at the
browser's timer precision. `ctx.clockOriginNs()` returns that origin in
Unix-epoch nanoseconds. A worker calibrates page times into its own
origin as `t + pageOrigin - workerOrigin`. A consumer built before this
constant reads clock 24 as `UnspecifiedClock`.

## Qualification

The native smoke suite is the oracle. `tests/c/hgfx_trace.h` is
force-included into `tests/c/test_vulkan_smoke.c`. It records every
`hgfx_*` call as one JSON line: arguments, command bytes, the returned
code and readback bytes. `tests/web/run_replay.py` serves the repository,
starts Chrome for Testing through chromedriver, and replays the trace
through `web/hgfx_webgpu.js` (`tests/web/replay.js`). It compares every
return code, resource ID and readback with the native run. Readbacks may
differ by 1 per channel. In a multisampled frame, up to 2% of pixels may
differ by more, because sample positions and alpha-to-coverage dithering
are implementation-defined.

CI replays two traces: the smoke suite, and `tests/c/test_render_targets.c`
(render-to-sampled R32F targets and viewport depth bands). The second
trace resolves a 4× R32F target, which this backend refuses. Its replay
names that refusal with `--refused`: the frame must be refused, and its
readback is skipped. The smoke trace is replayed three times. The plain replay comes first. In the
second, every `DISPATCH` becomes a `DISPATCH_INDIRECT` reading the same
counts from an indirect buffer. In the third, every push longer than 16
bytes is split into two packets, delivered in reverse order. These two
variants must produce the same bytes. Then `tests/web/invalid.js` runs:

- the refusal table above, plus the native-equivalent codes;
- the frame-state refusals and `HGFX_STATUS_BUSY`;
- forced loss and recovery;
- a canvas context that clears, resizes through the `ResizeObserver`
  (`RECREATE`, then `RESIZED`) and renders at the new size.

Then `run_replay.py` drives a canvas context with trusted WebDriver pointer
and key actions, and checks the queues against the action script:

- the order of motion, chorded edges and the leave and re-enter epochs;
- exact 16.16 deltas, the clock, the flags and the epoch stamps;
- nondecreasing times;
- button codes, HID usages and text;
- the raw mouse sums;
- overflow of 600 samples (the newest 512 are kept, 88 counted as dropped);
- draining through bounded caller storage;
- pointer lock and release.

After each refused stream, the case re-encodes a valid stream in the same
frame and checks its pixels. A failure therefore cannot hide behind a
refusal that left the context broken.

```sh
cc ... -include tests/c/hgfx_trace.h tests/c/test_vulkan_smoke.c build/hgfx_combined.o ... -o build/test_vulkan_smoke_trace
HGFX_TRACE=build/web/vulkan_smoke.jsonl HGFX_TRACE_SHADERS=shaders/out \
    VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json ./build/test_vulkan_smoke_trace shaders/out UI_DIR
python3 tests/web/run_replay.py CHROME CHROMEDRIVER build/web/vulkan_smoke.jsonl [--wgsl DIR] [--refused TEXT] [--no-table]
```

On a host without a GPU, Chrome must composite through SwiftShader Vulkan
(`--use-vulkan=swiftshader --enable-features=Vulkan --use-angle=vulkan`).
The default GL compositor has no shared-image backing for WebGPU canvas
textures, and the device is lost at the first present.
`run_replay.py` passes these flags.
