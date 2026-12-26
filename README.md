# hirsel.ai/gfx

Archive-free Vulkan 1.3 and Wayland graphics for Hirsel on Linux x86_64.
The package opens one checked System session on the process Initial thread and
keeps the Vulkan device, two-slot frame ring, mapped buffers, shader pipelines,
window, and input queue behind the reusable `gfx.Context` API.

## Package layout

| Path | Description |
| --- | --- |
| `gfx.hirsel` | Public context, resources, frame, input, and upload API |
| `vulkan/` | Vulkan packet projection, device, frame, pipeline, Wayland, and input implementation |
| `native.hirsel` | System bindings for Vulkan, Wayland, and xkbcommon |
| `cmd.hirsel`, `pacer.hirsel`, `voxel.hirsel` | Command stream, pacing, and packed geometry helpers |
| `tests.hirsel`, `vulkan/laws.hirsel` | Pure package laws and packet-level checks |

## Linux binding

Declare `Foreign("hirsel.ai/gfx@1/gfx/Gfx")` and launch with a matching
`Foreign` grant. The package links `libvulkan`, `libwayland-client`, and
`libxkbcommon` through the toolchain System provider. No `libhgfx.a`, generated
archive, or package build script is required.

Dropping a context waits for outstanding work, destroys Vulkan resources,
closes any Wayland window, then releases the System session. Setup failures
unwind the resources already acquired. A resource from an earlier context
stays invalid even if the device reuses its numeric ID.

On macOS the standalone package is `hirsel.ai/gfx/metal@1`, with grant
`Foreign=hirsel.ai/gfx/metal@1/metal/MetalService`. The combined root still
requires a compiler that discards foreign calls in inactive target branches.

## Frames and resources

Call `gfx.frame_begin` to acquire a frame. A `Ready(timing)` result permits
`gfx.frame_encode` followed by `gfx.frame_latch_and_submit`. Headless contexts
use the same path and expose `CAP_HEADLESS`. `try_frame_begin` reports `Busy`
without waiting. `Resized` or `NeedsRecreate` requires a regular frame begin.

Buffers, textures, and pipelines are tied to the context that created them.
Readback requires `USAGE_READBACK`. Out-of-range spans, foreign resources,
wrong frame slots, and invalid command streams return `ERR_INVALID_ARG` or
`ERR_INVALID_CMD`.

`create_scatter_buffer` creates a mapped destination for one of the two frame
slots. Select `(timing.frame_id - 1) % FRAME_SLOTS`, call `begin_scatter`, add
spans, and consume them with `upload_scatter` before `frame_encode`. Source
ranges are checked before the first write. The operation preserves list order
and rejects stale or wrong-slot destinations.

Use `gpu_time(mut ctx, frame_id, first, last)` to read elapsed time between
two timestamp commands. Handle `NotReady` before completion, `Expired` after
slot reuse and `Unsupported` on devices without the required counters.

## Window and input

A non-headless context opens a Wayland window and uses xkbcommon for keyboard
translation. `poll_input`, `poll_pointer_samples`, and `drain_raw_mouse` pump
Wayland synchronously. Pointer records preserve compositor timestamps and
include monotonic receipt timestamps in the timed record helpers. Relative
mouse capture is exposed by `set_cursor_locked`.

`displays` reads completed Wayland outputs. `display_modes` returns the current
mode for a known output. Headless contexts return `ERR_UNSUPPORTED` for both
queries and clipboard operations. On Wayland, an unfocused window reports
`ERR_NO_FOCUS`. A focused read with no text clears the output and returns
`Ok(false)`. Text transfers require System support for bounded descriptor I/O
and currently return `ERR_UNSUPPORTED`.

Window creation requires a System runtime that accepts the extended Wayland
protocol table and geometry events. Runtimes that only accept the original
seven interfaces reject setup before output discovery.

## Checks

Use the shared Hirsel kit and cache. The package law is

```text
hirsel test . --all --exact hirsel.ai/gfx@1/vulkan/native_frame
```

The headless consumer law `local/gfx_headless_law@0/session/session_lifetime`
reopens the device after dropping contexts at setup, resource creation,
acquisition, encoding and submission. It then verifies a 13 × 7 clear,
mapped upload, readback and delayed timestamp result.
The Ramshoot game run is owned by the consumer repository.
