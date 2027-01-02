# hirsel.ai/gfx

Use `gfx.Context` for Vulkan 1.3 with Wayland on Linux x86_64 or Win32 on
Windows x86_64, or for Metal and AppKit on Apple Silicon macOS. The target
selects the backend. All use a checked System session on the process Initial
thread and ship without native archives or a package build script.

## Package layout

| Path | Description |
| --- | --- |
| `gfx.hirsel` | Public context, resources, frame, input, and upload API |
| `compute.hirsel`, [shader](shader/README.md) | Checked headless dispatch and typed shader builder |
| `vulkan/` | Vulkan packet projection, device, frame, pipeline, Wayland, Win32, and input implementation |
| `metal/` | Metal commands, counters, resources, AppKit windowing, and input |
| `native.hirsel` | Target-specific System bindings |
| [`hirsel.ai/mesh`](https://github.com/hirsel-lang/mesh) | Pure CPU vertex deduplication, meshlets, and simplification |
| `frame_alloc.hirsel` | Aligned GPU memory ranges, reused once their last frame completes |
| `graph.hirsel` | Render-graph planning: pass culling, batches and transient memory |
| `gfx_core/cmd.hirsel`, `pacer.hirsel`, `voxel.hirsel` | Canonical command stream, pacing, and packed geometry helpers |
| `tests.hirsel`, `vulkan/laws.hirsel` | Pure package laws and packet-level checks |

## Client binding

Declare `Foreign("hirsel.ai/gfx@1/gfx/Gfx")` and launch with
`--grant Foreign=hirsel.ai/gfx@1/gfx/Gfx` on any target. Pass the grant
directly to `gfx.create(f, width, height, flags, title, pso_cache)`.
The root package requires a compiler that selects System bindings from
target-live calls and resource finalizers (Hirsel commit `637595e9`).

Linux links Vulkan, Wayland and xkbcommon. Windows links user32 and shcore and
loads `vulkan-1.dll` from System32 when a context is created, so a program starts
on a PC without a Vulkan driver and `create` returns `ERR_UNSUPPORTED`. On macOS, the root opens the
Objective-C session and binds Metal, QuartzCore and AppKit. The separate
`hirsel.ai/gfx/metal@1` package retains its own `MetalService` grant and
explicit `open_service` API.

Dropping a context retires outstanding work and releases graphics and window
resources before the System session. Setup failures unwind the resources
already acquired. A resource from an earlier context stays invalid even if
the device reuses its numeric ID.

## Frames and resources

Call `gfx.frame_begin` to acquire a frame. A `Ready(timing)` result permits
`gfx.frame_encode` followed by `gfx.frame_latch_and_submit`. Headless contexts
use the same path and expose `CAP_HEADLESS`. `try_frame_begin` reports `Busy`
without waiting. `Resized` or `NeedsRecreate` requires a regular frame begin.

Buffers, textures, and pipelines are tied to the context that created them.
Readback requires `USAGE_READBACK`. Out-of-range spans, foreign resources,
wrong frame slots, and invalid command streams return `ERR_INVALID_ARG` or
`ERR_INVALID_CMD`.

For a premultiplied fragment output, set `PSO_BLEND_ENABLE | PSO_PREMULTIPLIED_ALPHA`.
This keeps the source RGB contribution intact and scales the destination by
one minus source alpha. Straight-alpha output uses `PSO_BLEND_ENABLE` alone.
Alpha itself uses source factor one in both cases.

Use a single-sample `FORMAT_D32_FLOAT` texture with `TEX_DEPTH | TEX_TRANSFER_SRC`
to compare depth with a CPU reference. End the render pass before
`copy_texture_to_buffer` and preserve the depth attachment contents. Each
pixel occupies four bytes. WebGPU requires the full mip for a depth copy.

Between frames, including after `Resized`, call `gfx.destroy_texture(mut ctx, take old)`
and `gfx.destroy_pipeline(mut ctx, take old)` for superseded targets and pipelines.
These calls consume the handle, wait for prior GPU use and free the slot for reuse.
Discard command streams containing the old IDs. Dropping a handle alone leaves
the backend allocation in its context until shutdown. Call `gfx.destroy(take ctx)`
to drain pending GPU work and shut down the context and window cleanly; dropping
`Context` without `destroy` releases its session handles non-allocatingly.

Use `create_frame_buffer` for direct writes or `create_scatter_buffer` for a
buffer that also accepts scatter spans. Allocate one per slot and select
`(timing.frame_id - 1) % FRAME_SLOTS` after acquisition. Only reference these
buffers in their own slot, including bindless shader reads. Vulkan waits for
the slot fence at acquisition, so direct and scatter uploads before
`frame_encode` and the camera write in `frame_latch_and_submit` can overlap
the previous frame. Vulkan stages small shared writes made between acquisition
and encoding in the retired slot and orders them on the GPU. Readback,
late shared writes and overflow still drain outstanding work.
`idle_wait_count(ctx)` reports cumulative Vulkan device-wide waits.

Call `begin_scatter`, add spans, and consume them with `upload_scatter` before
`frame_encode`. Source ranges are checked before the first write. The operation
preserves list order and rejects stale or wrong-slot destinations.

Use `gpu_time(mut ctx, frame_id, first, last)` to read elapsed time between
two timestamp commands. Handle `NotReady` before completion, `Expired` after
slot reuse and `Unsupported` on devices without the required counters.

## Headless compute in 1.8

Create a context with `FLAG_HEADLESS`. Add `FLAG_GPU_REQUIRED` to exclude CPU
and unknown Vulkan devices. `compute_capabilities(ctx)` reports the adapter,
driver version (raw Vulkan word), workgroup limits, storage range and timestamp
support. Metal reports its device name and conservative backend limits. Its
vendor, device and driver numbers are unavailable and reported as zero.
Use `check_compute_capabilities` for plan requirements.

1. Build a [shader](shader/README.md) with `shader.artifact(program)`. On Metal
   first call `load_shader_library` with the matching MSL from `shader.msl(artifact)`.
   Pass the artifact to `create_checked_compute_pipeline(mut ctx, artifact)` on
   both platforms. Its validated layout supplies the entry, local size, shared
   storage and push block. Three-lane vectors reserve four lanes. Each Metal
   pipeline supplies its own size to direct and indirect dispatches. The backend
   advertises conservative ceilings of 256 threads per group and 256×256×64
   per axis until the Apple service exposes device and pipeline queries.
2. Allocate unmapped state with `create_compute_storage(mut ctx, words)`. Use
   `cmd.copy_buffer` to transfer to or from staging and readback buffers.
   `storage_words(ctx, buffer, first, count)` checks the buffer and word range
   and returns the binding. Check the entire address span of each strided view
   when building the plan. Vulkan [shader memory access rules](https://docs.vulkan.org/spec/latest/chapters/shaders.html#shaders-robust-buffer-access)
   require in-bounds access here. A dynamic index has no zero-fill guarantee.
3. `gfx.dispatch_checked(mut enc, pipeline, gx, gy, gz, push)` checks group
   counts and the exact push size before writing a bind, push and dispatch.
   Vulkan checks use [physical device limits](https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-maxComputeWorkGroupCount).
   The error names the exceeded limit. Insert `cmd.barrier` at dependencies.
4. `compute_submit(mut ctx, cmd.finish(take enc))` returns a ticket, or
   `STATUS_BUSY` when the next frame slot is occupied. Call
   `compute_wait(mut ctx, ticket, timeout_ns, pause)` with a scoped callback
   such as `scoped fn(ns: u64) { std.clock.sleep_ns(clock, ns) }`.
   Metal uses it between status checks. Vulkan waits on a fence. Zero polls.
   `TimedOut` preserves the ticket for a second wait. Reuse resources after
   `Completed`. A timeout does not cancel work.

Use `reload_compute_pipeline(mut ctx, mut active, next)` to replace a checked
compute shader. The entry name, dimensions, push byte count and direct binding
accesses must agree. Keep the host scalar semantics and packing unchanged.
The replacement compiles before the swap, using a temporary library on Metal.
A failure preserves the active pipeline. On success retain the returned old
pipeline until its last submission completes and then destroy it. Re-encode
subsequent dispatches with the new pipeline ID.

The caller splits long kernels into bounded tiles and batches, passing the tile
base through push constants. Only the plan knows which reductions, memory
dependencies and loop bounds permit a split. Keep buffers and pipelines across
submissions, and measure completed batches when choosing the tile budget.
The [Linux i915 heartbeat](https://github.com/torvalds/linux/blob/v7.0/drivers/gpu/drm/i915/gt/intel_engine_heartbeat.c)
detects stalled progress and failed preemption. It specifies no wall-clock
deadline for an individual submission. A legal workgroup count alone gives no
duration guarantee.

See [the headless law](tests/headless/compute.hirsel) for a complete example.
On Linux, set `VK_DRIVER_FILES` to one driver manifest, `GFX_ADAPTER` to `gpu`
or `software` and `GFX_VALIDATE_SPIRV=1` before running
`tools/headless.sh hirsel --test-timeout 300 -j 2` with SPIRV-Tools installed.
Use `GFX_COMPUTE_ONLY=1 tools/headless.sh hirsel` for the standalone GPU-required
program without the Linux test fixture. Set `GFX_METAL_OUT=compute.metal` to
save both kernels as one Metal source file.

On the macOS CI runner the pinned Hirsel seed reports `ERR_UNSUPPORTED` for
`initWithBytes:length:encoding:` while constructing the shader source string.
The standalone program reports this failure. CI also compiles its exact MSL
with `xcrun metal` and requires both dispatches and readback through the
[Metal smoke suite](tests/c/test_metal_smoke.m). This verifies the generated
kernels independently of the Hirsel Metal service.

## Window and input

On macOS, a windowed context owns an AppKit window with a Metal layer.
Use `load_shader_library` with a compiled Metal library before creating
pipelines by entry name. Display queries use AppKit screens. Clipboard text
uses the general pasteboard. Headless rendering skips window creation.

On Linux, a non-headless context opens a Wayland window and uses xkbcommon for keyboard
translation. `poll_input`, `poll_pointer_samples`, and `drain_raw_mouse` pump
Wayland synchronously. Pointer records preserve compositor timestamps and
include monotonic receipt timestamps in the timed record helpers. Relative
mouse capture is exposed by `set_cursor_locked`.

On Wayland, `place_window` requests `Borderless` fullscreen on the selected
output (ID zero lets the compositor choose). `Windowed(w, h)` leaves fullscreen
and requests the given logical size. Exclusive mode is unsupported. Both frame
begin calls pump configure events. A pending resize makes `try_frame_begin`
return `NeedsRecreate`. Call `frame_begin` to rebuild the swapchain. On
`Resized`, read the new surface dimensions and begin again.

`displays` reads completed Wayland outputs. `display_modes` returns the current
mode for a known output. Headless Linux contexts return `ERR_UNSUPPORTED` for both
queries and clipboard operations. On Wayland, an unfocused window reports
`ERR_NO_FOCUS`. A focused read with no text clears the output and returns
`Ok(false)`. Text transfers require System support for bounded descriptor I/O
and currently return `ERR_UNSUPPORTED`.

Window creation requires a System runtime that accepts the extended Wayland
protocol table and geometry events. Runtimes that only accept the original
seven interfaces reject setup before output discovery.

On Windows, a non-headless context opens one Win32 window with per-monitor DPI
awareness. Sizes, positions and display origins are logical units of 1/96 inch;
`pixel_w`, `pixel_h` and `EVENT_RESIZE` are pixels. Keys are scan codes, with
bit 8 set for the extended ones, and buttons count left, right, middle, back and
forward from 0. A wheel notch is 15 units. `set_cursor_locked` hides the cursor,
confines it to the window and reports raw mouse motion. The lock ends with the
focus and returns with it. A minimised window makes frame begin return `Occluded`.
While the user drags or resizes the window, polling does not return until the
button is released.

`place_window` moves the window to the given display (ID zero is the window's
own). `Windowed` centres it there, or keeps its place for ID zero. `Exclusive`
takes a mode that `display_modes` lists, where a `refresh_mhz` of 0 selects the
highest rate. It gives the desktop its mode back when the window loses focus,
which also minimises it, or closes. A mode the driver refuses returns
`ERR_UNSUPPORTED` and leaves the window borderless. Clipboard text converts
between UTF-8 and UTF-16; text with a NUL returns `ERR_INVALID_ARG`.

## GPU memory ranges

`gfx.frame_alloc` hands out aligned offsets in a buffer or heap the caller owns.
A retired range is reused only after the
last frame that reads it has completed.

```hirsel
let mut ranges = gfx.frame_alloc.new(67108864, 4096)?
let block = gfx.frame_alloc.alloc(mut ranges, 9000, 256)?
// Later, when the frame being recorded is the last one that uses the block:
gfx.frame_alloc.retire(mut ranges, block, timing.frame_id)?
// After each frame_begin that returns Ready(timing):
let done = int.saturating_sub(timing.frame_id, gfx.FRAME_SLOTS)
let _ = gfx.frame_alloc.reclaim_through(mut ranges, done)
```

`alloc`, `retire` and `reclaim_through` are `noalloc`. Retiring a handle twice
returns `DoubleRetire`. If every size is a power of two and its own alignment, a
capacity of `classes * peak + 2 * largest` never refuses a request that keeps
`used` within `peak`, where `classes` counts the different sizes.

## Render graph

`gfx.graph` plans the passes of a frame. Declare them in a valid order with the
resources they read and write.

```hirsel
let mut g = gfx.graph.new()
let screen = gfx.graph.external(mut g)
let color = gfx.graph.transient(mut g, color_bytes, 65536)?
let depth = gfx.graph.transient(mut g, depth_bytes, 65536)?
let scene = gfx.graph.pass(mut g, [], [color, depth], false)?
let post = gfx.graph.pass(mut g, [color], [screen], false)?
let plan = gfx.graph.plan(g)?
```

The plan leaves out passes whose results never reach an external resource or a
pass marked `keep`. `batch(plan, b)` lists passes that may run together. Put one
barrier between batches. `placement(plan, color)` gives the offset of a transient
in a heap of `heap_size(plan)` bytes and the first and last pass that uses it.
Transients share memory only when no batch uses both. Planning is pure.
`graph.encode(plan, mut enc, record)` emits the barriers and calls
`record(mut enc, pass_id, draw)` for the caller's passes.

### Compacting an indexed draw

Use the shader, packer and `compact_<entry>()` descriptor from the same build.
Register actual zero-based `graph.buffer` views. Bind every storage input with
a `graph.CompactRead` giving its push word, buffer view, fixed word count and
words per item. The shader must guard dynamic loads to this prefix. For example,
a guarded array of 48-byte records uses `fixed_words: 0, words_per_item: 12`.
`graph.allocation` contributes dependencies to the planner. A binding requires
the actual buffer and its usage flags.

`graph.compact(mut g, pipeline, layout, push, inputs, output, indirect)`
checks device identity, storage and indirect usage, view bounds, read and
write aliases, push slots, group size, dispatch limits and scaled counts. It
returns the reader pass ID. The graph records the 20-byte reset, dispatch
and barriers. In that pass, bind the graphics pipeline and index buffer and
call `gfx_core_cmd.draw_compacted(mut enc, option.unwrap(draw))`. The draw
starts at instance zero. Empty input clears all five argument words, skips
dispatch and suppresses the draw. A nonempty input with no survivors leaves
a zero indirect command.

For pure encoders with separately verified device bindings,
`gfx_core.cmd.compact(mut enc, pipeline_id, layout, push, (visible_id, visible_bytes), (args_id, args_bytes))`
uses the provided capacities. The host owns input bounds and device checks.
The returned draw can feed multiple render passes on this encoder. Reset or
a subsequent command that can write buffers invalidates it.

The [headless law](tests/headless/cull_draw.hirsel) checks poisoned tails,
mixed jobs and the last expected instance in a real offscreen render pass.
The benchmark's `cull_ns` interval includes the reset and visibility barriers.

## Mesh vertex order

`gfx.mesh` merges equal vertices and puts them in the order the indices use
them. It works on bytes and needs no window, device or runtime grant. The
dependency still declares `authority: [Foreign]` for gfx's native bindings.

```hirsel
let out = mesh.dedup_draws(vertices, 32, indices, U16, Buffer, draws)?
```

`draws` lists the index range and vertex range of each model, in buffer order
and without overlap. Pass `Buffer` when indices count from the start of the
vertex buffer and `Draw` when they count from the draw's first vertex. The
result has new vertex and index bytes and the new vertex range of each draw.
Index ranges, triangle order and index width do not change, and vertices never
move from one draw to another. `order_draws` reorders without merging.

Vertices are compared as bytes, so `-0.0` and `0.0` stay apart. Vertices no
index uses are left out. An index or count that does not fit is a `MeshError`.
For vertices in several streams, build a `VertexRemap` with `dedup_remap` or
`order_remap` and apply it with `remap_indices` and `remap_vertices`.

## Meshlets, simplification and occlusion

These parts of `gfx.mesh` also run on the CPU alone. A vertex position is three
32-bit floats at the start of its row.

```hirsel
let less = mesh.simplify(vertices, 32, indices, U32, target, max_error)?
let limits = mesh.MeshletLimits(vertices: 64, triangles: 124)
let parts = mesh.build_meshlets(vertex_count, less.indices, U32, limits)?
let bounds = mesh.meshlet_bounds(parts, vertices, 32)?
```

`simplify` merges vertices into their neighbours and never moves or adds one, so
levels of detail can share a vertex buffer. Borders, seams between vertices with
equal positions, and the topology of the surface stay. `error` estimates the
change in units of the positions.

`hirsel.ai/mesh` groups neighbouring triangles, each in exactly one meshlet.
`meshlet_bounds` gives each a sphere and a normal cone. `cone_culled` tells
whether a camera sees only back faces.

Hierarchical depth and CPU occlusion are owned by `hirsel.ai/math3d`; this
package keeps mesh construction and simplification independent of a graphics
backend.

## Deterministic UI fixture

With the gfx dependency named `gfx`, use `gfx.fixture` in a native test.
The dependency still declares `authority: [Foreign]` for gfx's native bindings.
The fixture needs no runtime grants, window, GPU or clock.

```hirsel
let mut f = gfx.fixture.new()
gfx.fixture.set_clipboard(mut f, Some("café"))
gfx.fixture.ctrl_v(mut f, 5000000)
let events = gfx.fixture.poll_input(mut f)
let mut text: Bytes = []
let present = gfx.fixture.get_clipboard_text(f, mut text)?
gfx.fixture.set_focus(mut f, 6000000, false)
```

Polling drains `gfx.TimedInputEvent` records in call order. Timestamps are
nanoseconds. Use `ctrl_v` for Linux or `cmd_v` for macOS. Each presses the
modifier and V, then releases both in reverse order. Use `key` for individual
transitions. Focus loss emits `EVENT_FOCUS` without key releases, suppresses
key input and makes clipboard reads clear the output and return `ERR_NO_FOCUS`.

Call `set_displays(mut f, at_ns, screens)` with `gfx.fixture.Screen` values
pairing each `gfx.DisplayInfo` with its `gfx.DisplayMode` list. Queries
`displays_at(f, now_ns)` and `display_modes_at(f, now_ns, id)` use the latest
snapshot at or before that time. The last registration wins ties.

For the [consumer law](tests/fixture/laws.hirsel), put the gfx package and
`tests/fixture` in a scratch workspace as sibling members `gfx` and `consumer`.
Run `hirsel test consumer --all --exact local/gfx_fixture_law@0/laws/external_fixture_consumer`.

## Checks

Use the shared Hirsel kit and cache. The package law is

```text
hirsel test . --all --exact hirsel.ai/gfx@1/vulkan/native_frame
```

The headless consumer law `local/gfx_headless_law@0/session/session_lifetime`
reopens the device after dropping contexts at setup, resource creation,
acquisition, encoding and submission. It then verifies a 13 × 7 clear,
mapped upload, readback and delayed timestamp result. It also checks that a
dropped scatter destination stays invalid when its table entry is reused.

The Linux placement law in `tests/wayland` runs against one isolated Wayland
output. In a scratch workspace with sibling members `gfx` and `wayland`, build
the latter with `hirsel build wayland --set build.root_limit=67108864 -o window`.
Launch the executable with the compositor’s `XDG_RUNTIME_DIR` and `WAYLAND_DISPLAY`.
It exercises three fullscreen cycles, windowed resizes and both acquire paths.

The Windows law in `tests/windows` needs an interactive session. Copy
`tests/windows` to a sibling of `gfx` named `window` in a scratch workspace
and rename its `fixture.hdata` to `hirsel.hdata`. Build the `window` member
for `x86_64-pc-windows-msvc` and start it as `driver.exe window.exe` from a directory with copies of `ui_vs.spv` and `ui_fs.spv` from
`shaders/out`. `driver.c` sends it keys, buttons, wheel and raw motion through
`SendInput`. The law compares a drawn image, the event order, focus loss, event
overflow, every placement and the clipboard. Without a Vulkan driver it exits
with status 3.
