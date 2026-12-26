# hirsel.ai/gfx

Direct **Metal 3 + Cocoa** (macOS `aarch64`) and **Vulkan 1.3 + Wayland** (Linux `x86_64`) GPU, windowing, and raw input library for Hirsel.

- **Zero SDL3 / SDL_gpu**, **zero `dlopen`/`dlsym`**, **zero runtime shader compilers**, **zero callbacks into Hirsel (FFI-1)**, and **zero `CAMetalDisplayLink`**.
- **41 exported C symbols** (`c/hgfx.h`), all `hgfx_`-prefixed and audited for FFI-3 ELF and Mach-O hygiene.
- **Single-loan binary command stream** (`cmd.hirsel` ↔ `c/hgfx_cmd.c`): 18 8-byte-aligned opcodes covering barriers, buffer copies/zero-fills, compute dispatches, dynamic-rendering passes, dynamic state, indexed/indirect draws, face-aligned instanced SDF decals (`HGFX_OP_DRAW_SDF_DECALS`), timestamps, and texture readback. Every packet, vertex, instance and push-constant layout shared by Hirsel, C and the shaders is in [`docs/layouts.md`](docs/layouts.md).
- **Caller-configurable forward rendering**: caller controls resolution, refresh period, MSAA sample count (including memoryless tile attachments on Metal), depth polarity, alpha-to-coverage cutouts, instanced face-aligned SDF decals with slope-scaled depth bias over memoryless depth (caller-supplied single-channel SDF atlas; zero shipped glyphs or icons), and buffer capacities.
- **Pipelines**: paged voxel forward (caller `voxel_size` and RGBA8 material palette), hirsel.ai/ui_im immediate-mode UI (24-byte vertex with per-vertex mode flags), instanced SDF decals, and an instanced static-mesh pipeline (per-instance affine transform and color, flat face normals; `cmd.draw_mesh_instances`).
- **Low-latency submission**: late-latched 64-byte view uniform (`hgfx_frame_latch_and_submit`) overwritten after encode and before submit, paired with a shared in-engine empty-queue pacer (`c/hgfx_pacer.h` / `pacer.hirsel`).
- **Build-time Slang shader pipeline** (`shaders/`): pinned `slangc` `2026.23` emitting SPIR-V 1.6 and Metal 3.1 MSL, checked by a gfx law for Metal portability and opaque no-discard rules.

## Repository Layout

| Path | Description |
| --- | --- |
| `hirsel.hdata`, `gfx.hirsel`, `cmd.hirsel`, `pacer.hirsel`, `voxel.hirsel`, `native.hirsel`, `tests.hirsel` | Hirsel 1.0.0 package, native interface, command-stream encoder/decoder, pacer, packed geometry helpers, and pure-Hirsel laws |
| `c/hgfx.h` | Public 39-symbol C ABI |
| `c/hgfx_clipboard.c` | Clipboard entry points and the headless per-process clipboard; the windowed backends read and write the system clipboard in their window shims |
| `c/hgfx_display.c`, `c/hgfx_display_layout.h` | Display and mode records, mode ordering, placement checks and the headless display; the layout header restates `gfx.hirsel`'s layout constants and a law checks it |
| `c/hgfx_cmd.h`, `c/hgfx_cmd.c` | Bounds-checked 18-opcode binary command-stream decoder |
| `c/hgfx_pacer.h`, `c/hgfx_internal.h` | Shared empty-queue pacer and lock-free raw mouse/event ring |
| `c/hgfx_vulkan.c`, `c/hgfx_win_wayland.c`, `c/wayland_gen/` | Direct Vulkan 1.3 (6 bootstrap symbols) + Wayland + `xkbcommon` backend |
| `c/hgfx_metal.m`, `c/hgfx_win_macos.m` | Direct Metal 3 (Tier-2 argument buffer, `MTLBinaryArchive`, memoryless MSAA/depth) + Cocoa + `GCMouse` backend (zero `@implementation`, dynamic `objc_allocateClassPair`) |
| `shaders/` | Slang sources (`common.slang`, `voxel_cull.slang`, `voxel_forward.slang`, `ui_im.slang`, `sdf_decal.slang`, `mesh_instanced.slang`), `build_shaders.sh`, and precompiled `.spv`/`.metal` outputs |
| `docs/layouts.md` | The one binary layout table: command packets, UI vertex, Quad8, voxel and mesh push constants, mesh vertex and instance |
| `tools/` | `cmd-stream.sh` (Hirsel command stream for `tests/c/test_cmd_stream.c`), `ui-frame.sh` (a real ui_im frame for the UI shader smoke test), `weston-law.sh` (runs `tests/c/test_wayland_weston.c` on weston's headless backend) and `sway-law.sh` (runs `tests/c/test_wayland_clipboard.c` on sway's headless backend) |
| `tests/c/` | Headless Linux Vulkan + lavapipe + `VK_LAYER_KHRONOS_validation` + SyncVal smoke suite (with independent C99 CPU rasterizer oracle) and Darwin Metal smoke test |
| `bench/bench_p4.c` | Linux Vulkan submission benchmark comparing paged single instanced draw vs indirect-count vs CPU draw loop |
| `build.sh` | Reproducible static archive builder (`libhgfx.a`) with FFI-3 ELF/Mach-O symbol & section verification |

## Tested platforms

| Platform | Backend | What CI does |
| --- | --- | --- |
| Linux `x86_64`, Wayland | Vulkan 1.3 | Runs it on Mesa lavapipe, a software driver: headless rendering through Hirsel and C, and windowed frames against weston, sway and an in-process compositor. No hardware GPU |
| macOS `aarch64` | Metal 3 | Runs the C API on the hosted runner's virtual GPU, headless and windowed. The Hirsel package is not run there |
| Web | WebGPU | Replays the Vulkan suite's recorded C calls in Chrome on SwiftShader, a software driver, and tests resize, refused streams and device loss. Safari and Firefox are not run |
| Linux `aarch64` | Vulkan 1.3 | Neither compiled nor run, and no archive is shipped |
| Windows | None | No backend |

## Native package support

The package pins `libhgfx.a` for Linux `x86_64` and macOS `aarch64`.
Linux links Vulkan, Wayland and xkbcommon. macOS links the frameworks and
Objective-C runtime listed in `hirsel.hdata`. Hirsel dispatches the native
interface on the process's initial thread. Scalar array loans carry
element counts, and byte loans carry byte counts.

### Public frame API

Use `gfx.frame_begin` to acquire a frame. A `Ready(timing)` result allows
`gfx.frame_encode` and `gfx.frame_latch_and_submit`. After `Occluded` or
`Resized`, wait or refresh surface information and begin again. An empty
camera list submits without changing the view uniform.

Since 1.6.0, `gfx.present_counts(ctx)` returns cumulative `queued` and
`rejected` counts for that context. The C call `hgfx_present_counts` writes
them in that order as two uint64_t values. Both start at zero and wrap
modulo 2^64. Queued counts Metal drawable presents and Vulkan success or
suboptimal results. It does not guarantee display. Rejected counts only
Vulkan out-of-date presents. Both suboptimal and out-of-date presents
still return a successful submit and request swapchain recreation.
Acquisition, headless frames and submissions without an image count neither.

The context allocates its scratch lists in `gfx.create`. Pass `mut ctx` to
`gfx.get_surface_info`, `gfx.poll_input`, `gfx.drain_raw_mouse`, and
`gfx.frame_begin` to reuse them. With the command, camera, and event buffers
prepared in advance, a frame loop can run inside Hirsel's `bound bytes 0`.
Hirsel's byte bound accounts for Hirsel heap allocations.

Use `gfx.pipeline_id` for the slot assigned by either pipeline constructor.
`gfx.poll_input` returns the raw mouse state and the number of packed
16-byte events written into the caller's initialized event buffer. Key
events carry a Linux evdev scancode or a macOS virtual key code; auto-repeat
sends no further presses. On macOS, left and right Shift, Control, Option,
and Command each produce press and release events. `EVENT_TEXT_CHAR` carries
one committed Unicode scalar as `value` (control characters dropped) and the
key's code as `code`: xkbcommon's text on Wayland, and on macOS the text
input system's (`NSTextInputClient`), so dead keys, keyboard layouts and
input-method composition commit text there too. `EVENT_MOUSE_POS` carries the
pointer's position while the cursor is unlocked, in logical units from the
surface's top-left corner, as signed 32-bit `code` = x and `value` = y;
multiply by the surface scale for pixels. `EVENT_FOCUS` carries 1 when the
window gains keyboard focus and 0 when it loses it (Wayland's keyboard enter
and leave, macOS key-window status, the page's `focus` and `blur`); keys held
across a loss send no release. On macOS a locked cursor is released while the
window is not key and locked again when it is. The raw wheel sums are positive
down and right on every backend; on macOS they follow the user's scrolling
direction setting, as libinput's do on Wayland. On macOS, Quit (Command-Q, the
app menu, the Dock) sends `EVENT_CLOSE` instead of ending the process, and the
app and Window menus' commands are not key events. Pass an empty output buffer
to `gfx.save_pso_cache` to query its size.

Uploads to `gfx.USAGE_DEVICE_ONLY` buffers and to textures may be as large as
the resource. A buffer upload takes effect before the next submitted frame, also
when a command stream is rejected first. On Vulkan it stays queued through a
failed submit too. Vulkan uploads share 16 MiB of staging memory. When it
fills, the upload call waits for earlier frames or submits the queue early.
Uploads made between `frame_encode` and submit cannot do that while the encoded
frame carries uploads of its own, so they return `ERR_OOM` when the staging
memory is full. Buffers, textures and pipelines may be dropped while a frame
still uses them. The backend frees them when the frame finishes.

After `ERR_DEVICE_LOST`,
drop the context and create a new one.

For CPU readback, create a buffer with `gfx.USAGE_READBACK` and encode a GPU
copy into it. After submission, `gfx.download_u8` waits for queued GPU work
and fills the initialized bytes of the caller's destination from the given
offset. A buffer from another context, a buffer without readback usage, or
an out-of-range byte span returns `ERR_INVALID_ARG`.

### Scatter directly into mapped frame buffers

For sparse FX on Vulkan and Metal, `upload_scatter` makes **one native call**
for all nonempty spans. It copies directly from three borrowed byte lists
and one borrowed `u32` list into coherent Vulkan mappings or Metal shared
storage. It creates no payload buffer, GPU copies, barriers or idle waits.
The existing `upload_u8` and `upload_u32` calls remain available.

For the 12- and 64-shot cases, allocate `let mut writes = gfx.new_scatter(ctx, 6)?`
once. This reserves 288 bytes of descriptors for lights, three record spans,
indices and contacts. Create these four buffers **for each** zero-based
`slot` in `0u64 .. gfx.FRAME_SLOTS` (two slots on both backends).

```hirsel
let usage = gfx.USAGE_STORAGE
let lights = gfx.create_scatter_buffer(mut ctx, 256, usage, slot)?
let records = gfx.create_scatter_buffer(mut ctx, FX_SLOTS * 64, usage, slot)?
let indices = gfx.create_scatter_buffer(mut ctx, FX_SLOTS * 4, usage, slot)?
let contacts = gfx.create_scatter_buffer(mut ctx, FX_SLOTS * 8, usage, slot)?
```

The constructor adds `USAGE_HOST_RING` and rejects `USAGE_DEVICE_ONLY`.
Add `USAGE_INDEX` if binding a hardware index buffer. On `Ready(timing)`
select `(timing.frame_id - 1) % gfx.FRAME_SLOTS` for **both** the writes
and the buffer IDs used by the draws. A renderer with one set of Metal
resources can rotate just these four buffers independently. Keep any
synchronization needed by other shared resources.

```hirsel
gfx.begin_scatter(ctx, mut writes)?
let light_bytes = (int.widen(fx.light_count) : u64) * 32
gfx.scatter_span(mut writes, lights, 0, gfx.SourceA, 0, light_bytes)?
let count: u64 = int.widen(fx.solid_count + fx.alpha_count)
if count > 0 {
    for i in 0u64 .. fx.record_span_count {
        let span = fx.record_spans[i]
        let off = span.start * 64
        let size = (span.end - span.start) * 64
        gfx.scatter_span(mut writes, records, off, gfx.SourceB, off, size)?
    }
    gfx.scatter_span(mut writes, indices, 0, gfx.SourceU32, 0, count)?
    if fx.contact_span.end > 0 {
        let off = fx.contact_span.start * 8
        let size = fx.contact_span.end * 8 - off
        gfx.scatter_span(mut writes, contacts, off, gfx.SourceC, off, size)?
    }
}
gfx.upload_scatter(mut ctx, mut writes, fx.lights, fx.records, fx.contacts, fx.indices)?
```

Source offsets and counts use elements, including words for `SourceU32`.
Destination offsets always use bytes. Pass empty lists for unused sources.
Source values are read during `upload_scatter` and can be reused on return.
Valid writes take effect immediately in list order. Overlaps keep the last
write and gaps retain that slot's previous contents. Encode the ordinary
stream unchanged and submit normally. The GPU sees the data on submission.
Keep destinations alive through submission and use them only in their
assigned slot. The next acquisition of that slot waits for its previous use.

Capacity is 1–64 nonempty spans. Empty spans cost no capacity and an empty
upload skips the native call. Exceeding capacity returns `ERR_OOM`. An
invalid range, dropped destination, ordinary buffer, wrong context, stale
frame or wrong slot returns `ERR_INVALID_ARG`. The whole set is validated
before the first write. Restart with `begin_scatter` after any error or
completed upload. Complete each set between acquisition and `frame_encode`.
To measure the result, alternate direct and scatter runs using identical
frame slots, input spans and draws, including submission and final completion.

### Stage sparse writes for GPU copies

Use one `gfx.UploadBatch` per context for a group of frame updates. For
2,645 FX slots, reserve 201,276 payload bytes (256 for lights and 76 per
slot) and six writes (lights, up to three record spans, indices and
contacts). At setup, call
`let mut batch = gfx.create_upload_batch(mut ctx, 201276, 6)?`.
Leave **264 spare bytes** in the frame command buffer for six 40-byte
copies and a 24-byte barrier. The batch owns a reusable CPU pack, command
prefix and a host-ring buffer with two 201,276-byte slots.

After `Ready` from either begin API, build the normal commands for this
frame. Use the current frame's destination buffers. With a prepared FX
stream, replace the individual uploads as follows.

```hirsel
gfx.begin_uploads(ctx, mut batch)?
let light_bytes = (int.widen(fx.light_count) : u64) * 32
gfx.batch_u8(mut batch, lights, 0, list.slice(fx.lights, 0, light_bytes))?
let count: u64 = int.widen(fx.solid_count + fx.alpha_count)
if count > 0 {
    for i in 0u64 .. fx.record_span_count {
        let span = fx.record_spans[i]
        let off = span.start * 64
        gfx.batch_u8(mut batch, records, off, list.slice(fx.records, off, span.end * 64))?
    }
    gfx.batch_u32(mut batch, indices, 0, list.slice(fx.indices, 0, count))?
    if fx.contact_span.end > 0 {
        let off = fx.contact_span.start * 8
        let end = fx.contact_span.end * 8
        gfx.batch_u8(mut batch, contacts, off, list.slice(fx.contacts, off, end))?
    }
}
gfx.prepend_uploads(mut ctx, mut batch, mut commands)?
gfx.frame_encode(mut ctx, commands)?
```

Each write snapshots its source immediately. Offsets are bytes, including
for little-endian `u32` words. Writes run in order, so later writes win on
overlap and gaps keep their previous contents. Empty slices at valid offsets
consume no capacity. A bad range, foreign destination or capacity overrun
cancels the pending batch. Restart with `begin_uploads`. If the command buffer
lacks space, `prepend_uploads` returns `ERR_OOM` before uploading or changing
the stream. Retry with enough room or restart the batch.

An empty batch does nothing. A nonempty prepend makes **one waiting upload**
to staging and moves the existing commands behind the copies and full
barrier. Destinations change when the GPU executes those copies after
`frame_latch_and_submit`. Subsequent shader, index and copy reads in that
stream see the writes. For CPU inspection use `download_u8` after submission.

Keep the batch and destinations alive through encoding and submission.
Prepend once per batch per acquired frame. Retry a rejected encode with
the same prefix intact. Clear the command stream before the next frame and
never replay a prefix in a later frame. The batch selects the staging slot by
acquired frame ID. The next `Ready` for that slot protects its reuse, including
when some frames skipped FX. Avoid concurrent direct writes to the same ranges.

For 12- and 64-shot comparisons, keep `upload_u8` and `upload_u32` as the
direct path. Replay the same spans and frame slots on both paths. Include
packing, prepending, encoding, submission and GPU completion in the comparison.
Timing staging alone omits the GPU copies and barrier.

### Displays and window placement

`gfx.displays` lists the displays as `DisplayInfo` records: an id, the
top-left corner in the desktop's logical coordinates, the logical and pixel
size, the scale in 1/120 steps, the refresh rate in mHz (0 when unknown),
and whether the display is the primary one and whether the window is on it.
`gfx.display_modes` lists a display's modes as pixel size and refresh rate,
the native mode first and then largest first, with no repeats.

`gfx.place_window` takes a display id and a `WindowPlacement`:
`Windowed(w, h)` for a window of that logical size, `Borderless` to cover
the display at its desktop mode, or `Exclusive(mode)` to switch the display
to one of its listed modes. The new surface size arrives as an
`EVENT_RESIZE` input event. On error the window is left as it was: an
unknown display id, a zero windowed size or an unlisted mode returns
`ERR_INVALID_ARG`. Windows open windowed.

The records cross the C ABI as `u32` words: 11 per display and 3 per mode.
The `DISPLAY_*`, `MODE_*` and `PLACE_*` constants in `gfx.hirsel` are the one
statement of that layout. `c/hgfx_display_layout.h` restates them for C, and
`law_display_layout_header_matches_gfx` fails, printing the header to commit, when
the two differ.

| Backend | Displays | Modes | Placement |
| --- | --- | --- | --- |
| macOS | Every `NSScreen`; position and logical size from CoreGraphics bounds | All CoreGraphics modes, including low-resolution duplicates | All three kinds. `Exclusive` captures the display and switches its mode, and `gfx` restores the mode when the window leaves exclusive or the context is destroyed. If the capture or the mode switch is refused, the result is `ERR_UNSUPPORTED`. In `Windowed` the green button and the Window menu's Enter Full Screen give macOS full screen; a placement asked for there leaves full screen first and applies when the exit finishes |
| Wayland | Every `wl_output`; the id is its registry name. Positions are the compositor's and may be virtual. No display is primary | The current mode only | `Windowed` and `Borderless` (`xdg_toplevel` fullscreen on that output). The compositor chooses where a window goes. `Exclusive` returns `ERR_UNSUPPORTED` |
| Headless | One fixed display (id 7, 1600×900 logical at scale 240) with five modes, declared in `c/hgfx_display.c` for the laws | Those modes | All three kinds. Each accepted placement queues one resize |
| WebGPU | `ERR_UNSUPPORTED` | `ERR_UNSUPPORTED` | `Borderless` asks the canvas to go fullscreen, and `Windowed` leaves fullscreen. `Exclusive` returns `ERR_UNSUPPORTED` |

On Wayland, present a frame at the new size before the next placement.
The compositor applies a configured state only when the client commits a
frame. It checks a request against the state already committed, so a
placement sent between the acknowledgement and the commit is lost.

### Clipboard text

`gfx.set_clipboard_text(ctx, text)` puts `text` on the system clipboard.
`gfx.get_clipboard_text(ctx, out)` returns `Ok(true)` with the clipboard's
UTF-8 text in `out`, or `Ok(false)` when the clipboard holds no text or
text that is not valid UTF-8. `out` grows when the text does not fit.

| Backend | Set | Get |
| --- | --- | --- |
| macOS | `NSPasteboard.generalPasteboard`, cleared and given the string as `public.utf8-plain-text` (`NSPasteboardTypeString`) | `stringForType:` on that type |
| Wayland | A `wl_data_source` offering `text/plain;charset=utf-8` and `text/plain`, set as the selection with the window's latest keyboard or pointer-button serial. Without keyboard focus or a serial the result is `ERR_NO_FOCUS`; without `wl_data_device_manager` it is `ERR_UNSUPPORTED` | The selection offer the compositor sent while the window had keyboard focus, read through a pipe. Without focus the result is `ERR_NO_FOCUS`; an owner that stops sending for 2 s gives `ERR_TIMEOUT` |
| Headless | One in-memory clipboard per process, shared by every headless context | `Ok(false)` before the first set |
| WebGPU | `navigator.clipboard.writeText`; a refusal is `ERR_UNSUPPORTED` | `navigator.clipboard.readText`; a refusal is `ERR_UNSUPPORTED` |

On Wayland the window serves the text it set from `gfx.poll_input`, so
other clients can paste only while the application keeps polling input.
The text stays on offer after the window loses focus, until another
client sets the selection or the context is destroyed.

### Render targets and viewport depth

Until a command stream sets them, the viewport and scissor cover the whole render
target, a counter-clockwise triangle faces front, depth bias is zero, and each
pipeline's `PSO_CULL_BACK` or `PSO_CULL_FRONT` flag chooses the culled faces. Set
dynamic state again in each render pass that needs it.

Emit `cmd.BARRIER_RENDER_TO_SAMPLED` after `cmd.end_render` to make the just-written
color image available to fragment shaders in later passes. Create the stored
color or MSAA resolve target with `gfx.TEX_SAMPLED`.

`cmd.set_dynamic_state_with_depth_range` writes a 56-byte packet to set an explicit
viewport depth range. It requires `cmd.DYN_VIEWPORT` and finite endpoints ordered
within `[0, 1]`. `cmd.set_dynamic_state` keeps its 48-byte format and uses `[0, 1]`
when setting a viewport.

### Vulkan validation counts

Create a context with `gfx.FLAG_VALIDATION` to capture error and warning messages. Use
`gfx.FLAG_VALIDATION_INFO` to enable validation and capture INFO as well. The C flags
are `HGFX_FLAG_VALIDATION` and `HGFX_FLAG_VALIDATION_INFO`. The messenger subscribes
to general, validation, and performance messages at those severities. Each delivered
message increments its severity counter and goes to stderr. Layer settings may filter
messages before delivery.

Read `gfx.validation_counts(ctx)` or `hgfx_validation_counts` on a live context.
The counters start when Vulkan installs the context's messenger, after instance creation.
They include messages emitted during subsequent setup, so take a baseline after
`create` and compare deltas after the operation under test. Wait for any submitted work
under test before taking the second reading. Each counter is read atomically on its
own and wraps modulo 2^64. Reads do not reset counters. Instance creation and final
destruction are outside the query lifetime.

The API returns `ERR_UNSUPPORTED` when validation was disabled, the Khronos validation
layer or debug-utils messenger is unavailable, or the backend is Metal. The WebGPU
backend has no Vulkan validation messenger. `info_enabled` reports the messenger's INFO
subscription. When it is false, `info` is zero.

### Native threads in the shipped archives

- **Linux (`Vulkan 1.3 + Wayland`):** The archive creates no native threads and registers no background callbacks. Wayland events are polled synchronously inside `hgfx_poll_input`.
- **macOS (`Metal 3 + Cocoa`):** `hgfx_create` (non-headless) creates a serial GCD queue (`ai.hirsel.gfx.gcmouse`) for `GCMouse` `mouseMovedHandler` callbacks, which atomically update archive-owned `HgfxInputState` deltas and timestamps (`memory_order_acq_rel`/`release`) without touching Hirsel loans; `hgfx_destroy` (when the last handle releases the context) clears the handler and releases the queue. `hgfx_frame_latch_and_submit` registers Metal `addCompletedHandler:` and `addPresentedHandler:` blocks that atomically record timestamps and signal `in_flight_sem`; `hgfx_destroy` calls `hgfx_wait_idle` so all submitted command buffers complete before context teardown.

## Building & Testing

```bash
# Build precompiled shaders (requires slangc 2026.23)
./shaders/build_shaders.sh

# Refresh the generated C ABI after a change to native.hirsel or its thread declaration
hirsel inspect . --foreign-header hirsel.ai/gfx@1/native > c/hgfx_abi.h

# Build FFI-3 verified libhgfx.a (Linux or macOS)
./build.sh

# Run Hirsel verification gates
hirsel fmt --check cmd.hirsel gfx.hirsel pacer.hirsel tests.hirsel voxel.hirsel tests/headless/readback.hirsel tests/headless/render.hirsel
hirsel fmt --check --signatures native.hirsel
hirsel check . --frozen
hirsel audit . --frozen
hirsel test . --all --frozen --grant Fs --fixture package=. -j 2
tools/headless.sh hirsel -j 2
hirsel pack . --frozen -o build/gfx.hpack

# Cross-language layout checks (docs/layouts.md)
tools/cmd-stream.sh hirsel build/hirsel_cmd.bin
cc -std=c11 -Wall -Wextra -Werror -Ic tests/c/test_cmd_stream.c c/hgfx_cmd.c -o build/test_cmd_stream
./build/test_cmd_stream build/hirsel_cmd.bin
tools/ui-frame.sh hirsel build/ui
./build/test_vulkan_smoke shaders/out build/ui

# Display listing and placement on a real compositor (weston's headless backend)
cc -std=c11 -Wall -Wextra -Werror -Ic tests/c/test_wayland_weston.c build/libhgfx.a \
  -lvulkan -lwayland-client -lxkbcommon -pthread -lm -o build/test_wayland_weston
tools/weston-law.sh build/test_wayland_weston

# Clipboard text read back by a second client (sway's headless backend and a virtual keyboard)
cc -std=c11 -Wall -Wextra -Werror -Ic -Ic/wayland_gen -Itests/c/wayland_gen \
  tests/c/test_wayland_clipboard.c tests/c/wayland_gen/virtual-keyboard-unstable-v1-protocol.c \
  c/wayland_gen/xdg-shell-protocol.c \
  build/libhgfx.a -lvulkan -lwayland-client -lxkbcommon -pthread -lm -o build/test_wayland_clipboard
tools/sway-law.sh build/test_wayland_clipboard
```

## P4 Linux Benchmark (software driver: Mesa lavapipe, 2,048 blocks / 65,536 quads, 256×256)

| Variant | Draws | Cmd Stream | CPU Encode (µs) | Frame (ms, SW lavapipe) |
| --- | ---: | ---: | ---: | ---: |
| Paged single instanced draw (shipped) | 1 | 200 B | 19.1 µs | 77.66 ms |
| Indirect-count (`bench/` only) | 1 | 216 B | 18.7 µs | 53.16 ms |
| CPU draw loop (`bench/` only) | 2,048 | 49,328 B | 125.6 µs | 53.71 ms |

These frame times are CPU rasterization and say nothing about GPU speed. No hardware GPU result is recorded. The paged single instanced draw is the sole shipped voxel render path so Metal 3 and Vulkan 1.3 share one uniform command stream.

### Ordered pointer samples

Use `poll_pointer_samples` for relative motion and button edges in one delivery
order. It writes up to 512 retained 48-byte records. A short buffer drains a
prefix. Compare the returned cumulative drop count with the last poll to
detect overflow. A focus, capture or input-source transition starts a new epoch.
Each record carries its epoch and flags, even when overflow drops the boundary
record.

Use `poll_input` or `drain_raw_mouse` for scroll: the wheel sums in `RawMouse`
are the only source of it. On macOS, while the pointer isn't locked, their
motion sums also carry a GCMouse's raw deltas, where pointer samples carry
AppKit's accelerated ones. Each call returns the sums since the last one and
resets them.

On Wayland, `pointer_clock(sample)` identifies `WaylandRelativeClock` for
relative motion and `WaylandButtonClock` for button edges. The former converts
the compositor's 64-bit microseconds to nanoseconds. The latter extends the
32-bit millisecond clock using preceding button timestamps, independently of
motion and capture changes. Its first sample starts at the reported raw
millisecond value. Wrap reconstruction assumes adjacent button edges are
less than half a 32-bit cycle apart. Consume the samples in delivery order.
Cross-clock timestamp comparisons require an independently established
relationship. Wayland epoch markers have an unspecified clock and time zero.
The native record stays 48 bytes and the new bits appear only in sample flags.

Cocoa records captured GCMouse motion and buttons on one serial handler queue,
stamped when delivered. Outside raw capture, Cocoa uses ordered NSEvent motion
and button timestamps. The raw flag distinguishes unaccelerated samples from
AppKit deltas. Cocoa reports `UnspecifiedClock` through the new accessor.

### Frame availability

Use `try_frame_begin` when input must keep moving under rendering pressure.
`Busy` leaves the context ready to poll input and try again. A Vulkan
`NeedsRecreate` means a regular `frame_begin` must perform swapchain
recreation, which may wait for the device. Metal acquires at most one drawable
on a serial queue. Only a ready frame owns a slot and drawable on the
window thread. Finish that frame with the usual encode and submit calls.
