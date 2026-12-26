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

## Window and input

A non-headless context opens a Wayland window and uses xkbcommon for keyboard
translation. `poll_input`, `poll_pointer_samples`, and `drain_raw_mouse` pump
Wayland synchronously. Pointer records preserve compositor timestamps and
include monotonic receipt timestamps in the timed record helpers. Relative
mouse capture is exposed by `set_cursor_locked`.

Clipboard and display enumeration are currently unsupported on this Linux
System path and return `ERR_UNSUPPORTED`. The API does not synthesize values
for those operations.

## Checks

Use the shared Hirsel kit and cache. The package law is

```text
hirsel test . --all --exact hirsel.ai/gfx@1/vulkan/native_frame
```

A live consumer can bind the package and run
`local/gfx_headless_law@0/readback/headless_frame_readback` with real Vulkan.
The Ramshoot game run is owned by the consumer repository.
