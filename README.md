# hirsel.ai/gfx

Direct **Metal 3 + Cocoa** (macOS `aarch64`) and **Vulkan 1.3 + Wayland** (Linux `x86_64`/`aarch64`) GPU, windowing, and raw input library for Hirsel.

- **Zero SDL3 / SDL_gpu**, **zero `dlopen`/`dlsym`**, **zero runtime shader compilers**, **zero callbacks into Hirsel (FFI-1)**, and **zero `CAMetalDisplayLink`**.
- **Exact 32 exported C symbols** (`c/hgfx.h`), all `hgfx_`-prefixed and audited for FFI-3 ELF and Mach-O hygiene.
- **Single-loan binary command stream** (`cmd.hirsel` ↔ `c/hgfx_cmd.c`): 18 8-byte-aligned opcodes covering barriers, buffer copies/zero-fills, compute dispatches, dynamic-rendering passes, dynamic state, indexed/indirect draws, face-aligned instanced SDF decals (`HGFX_OP_DRAW_SDF_DECALS`), timestamps, and texture readback. Every packet, vertex, instance and push-constant layout shared by Hirsel, C and the shaders is in [`docs/layouts.md`](docs/layouts.md).
- **Caller-configurable forward rendering**: caller controls resolution, refresh period, MSAA sample count (including memoryless tile attachments on Metal), depth polarity, alpha-to-coverage cutouts, instanced face-aligned SDF decals with slope-scaled depth bias over memoryless depth (caller-supplied single-channel SDF atlas; zero shipped glyphs or icons), and buffer capacities.
- **Pipelines**: paged voxel forward (caller `voxel_size` and RGBA8 material palette), hirsel.ai/ui_im immediate-mode UI (24-byte vertex with per-vertex mode flags), instanced SDF decals, and an instanced static-mesh pipeline (per-instance affine transform and color, flat face normals; `cmd.draw_mesh_instances`).
- **Low-latency submission**: late-latched 64-byte view uniform (`hgfx_frame_latch_and_submit`) overwritten after encode and before submit, paired with a shared in-engine empty-queue pacer (`c/hgfx_pacer.h` / `pacer.hirsel`).
- **Build-time Slang shader pipeline** (`shaders/`): pinned `slangc` `2026.23` emitting SPIR-V 1.6 and Metal 3.1 MSL, checked by `shaders/check_metal_rules.py` for Metal portability and opaque no-discard rules.

## Repository Layout

| Path | Description |
| --- | --- |
| `hirsel.hcfg`, `gfx.hirsel`, `cmd.hirsel`, `pacer.hirsel`, `voxel.hirsel`, `native.hirsel`, `tests.hirsel` | Hirsel 1.0.0 package, native interface, command-stream encoder/decoder, pacer, packed geometry helpers, and pure-Hirsel laws |
| `c/hgfx.h` | Public 32-symbol C ABI |
| `c/hgfx_cmd.h`, `c/hgfx_cmd.c` | Bounds-checked 18-opcode binary command-stream decoder |
| `c/hgfx_pacer.h`, `c/hgfx_internal.h` | Shared empty-queue pacer and lock-free raw mouse/event ring |
| `c/hgfx_vulkan.c`, `c/hgfx_win_wayland.c`, `c/wayland_gen/` | Direct Vulkan 1.3 (6 bootstrap symbols) + Wayland + `xkbcommon` backend |
| `c/hgfx_metal.m`, `c/hgfx_win_macos.m` | Direct Metal 3 (Tier-2 argument buffer, `MTLBinaryArchive`, memoryless MSAA/depth) + Cocoa + `GCMouse` backend (zero `@implementation`, dynamic `objc_allocateClassPair`) |
| `shaders/` | Slang sources (`common.slang`, `voxel_cull.slang`, `voxel_forward.slang`, `ui_im.slang`, `sdf_decal.slang`, `mesh_instanced.slang`), `build_shaders.sh`, `check_metal_rules.py`, and precompiled `.spv`/`.metal` outputs |
| `docs/layouts.md` | The one binary layout table: command packets, UI vertex, Quad8, voxel and mesh push constants, mesh vertex and instance |
| `tools/` | `cmd-stream.sh` (Hirsel command stream for `tests/c/test_cmd_stream.c`) and `ui-frame.sh` (a real ui_im frame for the UI shader smoke test) |
| `tests/c/` | Headless Linux Vulkan + lavapipe + `VK_LAYER_KHRONOS_validation` + SyncVal smoke suite (with independent C99 CPU rasterizer oracle) and Darwin Metal smoke test |
| `bench/bench_p4.c` | Linux Vulkan submission benchmark comparing paged single instanced draw vs indirect-count vs CPU draw loop |
| `build.sh` | Reproducible static archive builder (`libhgfx.a`) with FFI-3 ELF/Mach-O symbol & section verification |

## Native package support

The package pins `libhgfx.a` for Linux `x86_64` and macOS `aarch64`.
Linux links Vulkan, Wayland and xkbcommon. macOS links the frameworks and
Objective-C runtime listed in `hirsel.hcfg`. Hirsel dispatches the native
interface on the process's initial thread. Scalar array loans carry
element counts, and byte loans carry byte counts.

### Public frame API

Use `gfx.frame_begin` to acquire a frame. A `Ready(timing)` result allows
`gfx.frame_encode` and `gfx.frame_latch_and_submit`. After `Occluded` or
`Resized`, wait or refresh surface information and begin again. An empty
camera list submits without changing the view uniform.

The context allocates its scratch lists in `gfx.create`. Pass `mut ctx` to
`gfx.get_surface_info`, `gfx.poll_input`, `gfx.drain_raw_mouse`, and
`gfx.frame_begin` to reuse them. With the command, camera, and event buffers
prepared in advance, a frame loop can run inside Hirsel's `bound bytes 0`.
Hirsel's byte bound accounts for Hirsel heap allocations.

Use `gfx.pipeline_id` for the slot assigned by either pipeline constructor.
`gfx.poll_input` returns the raw mouse state and the number of packed
16-byte events written into the caller's initialized event buffer. Key
events carry a Linux evdev scancode or a macOS virtual key code. On macOS,
left and right Shift, Control, Option, and Command each produce press and
release events. Pass an empty output buffer to `gfx.save_pso_cache` to query
its size.

For CPU readback, create a buffer with `gfx.USAGE_READBACK` and encode a GPU
copy into it. After submission, `gfx.download_u8` waits for queued GPU work
and fills the initialized bytes of the caller's destination from the given
offset. A buffer from another context, a buffer without readback usage, or
an out-of-range byte span returns `ERR_INVALID_ARG`.

### Render targets and viewport depth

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
hirsel fmt --check cmd.hirsel gfx.hirsel pacer.hirsel tests.hirsel voxel.hirsel tests/headless/readback.hirsel
hirsel fmt --check --signatures native.hirsel
hirsel check . --frozen
hirsel audit . --frozen
hirsel test . --frozen --backend cranelift,llvm -j 2
tools/headless.sh hirsel --backend cranelift,llvm -j 2
hirsel pack . --frozen -o build/gfx.hpack

# Cross-language layout checks (docs/layouts.md)
tools/cmd-stream.sh hirsel build/hirsel_cmd.bin
cc -std=c11 -Wall -Wextra -Werror -Ic tests/c/test_cmd_stream.c c/hgfx_cmd.c -o build/test_cmd_stream
./build/test_cmd_stream build/hirsel_cmd.bin
tools/ui-frame.sh hirsel build/ui
./build/test_vulkan_smoke shaders/out build/ui
```

## P4 Linux Benchmark (Mesa lavapipe, 2,048 blocks / 65,536 quads, 256×256)

| Variant | Draws | Cmd Stream | CPU Encode (µs) | Frame (ms, SW lavapipe) |
| --- | ---: | ---: | ---: | ---: |
| Paged single instanced draw (shipped) | 1 | 200 B | 19.1 µs | 77.66 ms |
| Indirect-count (`bench/` only) | 1 | 216 B | 18.7 µs | 53.16 ms |
| CPU draw loop (`bench/` only) | 2,048 | 49,328 B | 125.6 µs | 53.71 ms |

Hardware GPU numbers (including Apple Silicon Metal 3) are recorded on target hardware; the paged single instanced draw is the sole shipped voxel render path so Metal 3 and Vulkan 1.3 share one uniform command stream.

### Ordered pointer samples

Use `poll_pointer_samples` for relative motion and button edges in one delivery
order. It writes up to 512 retained 48-byte records. A short buffer drains a
prefix. Compare the returned cumulative drop count with the last poll to
detect overflow. A focus, capture or input-source transition starts a new epoch.
Each record carries its epoch and flags, even when overflow drops the boundary
record. The legacy input and accumulated delta calls retain their behavior.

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
