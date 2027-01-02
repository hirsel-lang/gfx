# Vulkan for Linux and Windows

Use the `vulkan` module of `hirsel.ai/gfx@1` from the repository root.
It shares the `gfx.Gfx` System grant with the top-level graphics API.

## First use

Open the live service once on the Initial thread. The toolchain's System
provider binds libvulkan, libwayland-client and libxkbcommon at link time on
Linux. On Windows it binds user32 and shcore and loads `vulkan-1.dll` from
System32 at the first `vkCreateInstance`.

```hirsel
pub fn main(f: Foreign[gfx.Gfx]) -> Result[(), Exit] {
    let Ok(os) = vulkan.open_service(f) else { fail("no Vulkan service") }
    let Ok((adapter, time)) = vulkan.probe(os) else { fail("no Vulkan 1.3 device") }
    Ok(())
}
```

Declare `Foreign("hirsel.ai/gfx@1/gfx/Gfx")` in the program's
grants and launch it with
`--grant Foreign=hirsel.ai/gfx@1/gfx/Gfx`. The launcher's
`foreign:` line lists the system libraries, and an archive would show there.
The service owns one session for the GPU, window, event queue and all dependent
tokens. Destroy contexts and close the window before the service drops. On
macOS `open_service` returns `Unsupported`. Laws inject
`vulkan.Virtual(invoke, optional_wayland)` instead. Its callbacks cannot
capture a foreign grant or session resource. The checked operation table
follows the `gfx/vulkan@0` catalog in
`tools/native-toolchain/system-abi.json`.

Start with `vulkan.probe(os)`. It creates an offscreen Vulkan device, clears
a 13 by 7 RGBA8 target, submits a copy, checks every pixel for opaque magenta,
and returns adapter information and the elapsed GPU time between marks 0
and 63. It requires a working Vulkan driver and no shaders or compositor.

For a window, call `open_window(os, width, height, title)` and
`create_windowed(os, window, 0)`. Keep both objects on the service thread.
Use `create(os, width, height, 0, 0, 0)` for offscreen use. Resource creation
returns the u32 ids encoded directly into the gfx stream. Texture and
graphics pipeline descriptors take the existing little-endian bytes from
`encode_texture_desc` and `encode_graphics_pipeline_desc`. Shader inputs are
SPIR-V. Bindless set zero has 4096 storage buffers, 4096 sampled images and
32 samplers, with linear and nearest at indices 0 and 1. Push constants
cover 128 bytes.

1. Call `prepare_window(os, mut window, mut ctx)` to pump events and apply
   pending dimensions before each acquire. Drain `poll_input` and
   `poll_pointer_samples` for input. Input records are 16 bytes, pointer
   samples are 48 bytes and raw deltas use 16.16 fixed point.
2. Call `frame_begin(os, mut ctx, nonblocking)`. A successful frame id
   starts at 1. Select resources with `(id - 1) % 2`. Retry Busy later
   and retry Recreate with a blocking begin. A blocking begin rebuilds
   the swapchain before reporting Recreate, retaining the preferred mode
   (0 low latency, 1 immediate, 2 FIFO).
3. Upload the frame resources, call `frame_encode` with the gfx stream,
   then `frame_latch_and_submit(os, mut ctx, camera_id, offset, floats)`.
   An empty float list skips the latch. A rejected encode can be retried
   on the acquired frame. Treat submit failure as terminal for the context.
4. Insert gfx timestamp packets (opcode 16, size 8, u32 slot) on each side
   of a pass. Each slot from 0 through 63 may be written once per frame.
   `gpu_time(os, ctx, id, first, last)` checks the owning fence without
   waiting. The fence prevents reading old available values before a queued
   reset executes. The backend reads availability and 64-bit results with
   flags 5 before reusing a slot. The retired snapshot lasts through the
   next submission in that slot. Nanoseconds includes genuine zero durations.
   NotReady, NotRequested, Expired and NoTimestamps are distinct outcomes.
   Durations assume the interval is shorter than one counter wrap.
5. Read `adapter(ctx)` for backend id 2, Vulkan device type (1 integrated,
   2 discrete, 4 CPU), name, vendor and device ids, timestamp valid bits
   from the selected queue family, and timestamp period in ns per tick.
   `present_counts` returns queued and rejected presents. Destroy resources
   between frames or let `destroy(os, take ctx)` release all resources.
   Call `close_window(os, take window)` last.

## Input timing

Use `poll_input_timed(mut window, mut dst)` and
`poll_pointer_samples_timed(mut window, mut dst)` to measure
input-to-submission latency. The return tuples match the untimed drains.
Both variants consume the same FIFO for each record type, writing only
whole records. A short buffer leaves the next record queued. Either input
drain also collects raw mouse motion and wheel deltas.

| Record | Original prefix | Timed stride | LE u64 recv_mono_ns |
| --- | --- | --- | --- |
| Input | `INPUT_EVENT_BYTES` (16) | `TIMED_INPUT_EVENT_BYTES` (24) | `INPUT_RECV_MONO_NS_OFFSET` (16) |
| Pointer | `POINTER_SAMPLE_BYTES` (48) | `TIMED_POINTER_SAMPLE_BYTES` (56) | `POINTER_RECV_MONO_NS_OFFSET` (48) |

The dispatcher records CLOCK_MONOTONIC nanoseconds on receipt, and on Windows
the performance counter in nanoseconds.
Compare that value with submission time from the same clock. A key and
its derived text share a timestamp. Pointer focus and capture boundaries
use the triggering event's timestamp. Pass the caller's monotonic time
to `set_cursor_locked(os, mut window, locked, now_ns)` for a local unlock
boundary without a dispatcher event. Input time_ms at offset 12 and pointer
source time at offset 24 retain their previous semantics, including the
button millisecond wrap and relative-motion microsecond clock.

## Required OS service ABI

The package checks little-endian calls of 64-bit words in `projection.hirsel`
and `layout.hirsel` before dispatch. The literal names below describe the
finite inventory for typed runtime cases. Only the toolchain assigns case
numbers and resolves the matching Vulkan procedures. The checked plan
selects Vulkan cases 1–91, mapped reads (104) and writes (108), Wayland
operations (201–213), core interface tokens (214–219 and 222–228), dispatcher
(220), queue (221) and xkbcommon (301–308). The Wayland transport also
handles 101, 105–107 and 109–112. On Windows, case 48 creates a Win32 surface
and cases 331–340 are the window, cursor, display and clipboard packets that
`win32.hirsel` sends. `message.hirsel` is the window's message policy. Its contract in
`hirsel.hdata` lists the messages it handles and the user32 calls it may ask for, and
Windows calls it through a generated C callback.

Direct mapped reads and direct shared writes require a retired device. A slot-owned write
uses case 108 with mask 2 and four words `[address, 0, size, fence]`. Use the
acquired slot's fence for every chunk of the mapping, through late latch and
before resetting that fence. The other slot may still have work in flight.

Each slot also owns 64 KiB for shared buffer updates and 64 KiB for indexed
draw arguments. While another frame is running, up to 64 updates between
acquisition and encoding use ordered buffer copies on the same queue.
Readback, overflow and late shared writes flush and synchronize first.
The frame fence covers the copies and all command buffers in that submission.

An executable command buffer can be reused after its slot retires. The
backend checks the command bytes, incoming texture layouts and acquired
image, then checks each new indexed draw against its index buffer. Those
draw arguments live in slot memory. Resource destruction, descriptor updates
and swapchain replacement invalidate recordings. Adjacent draws share one
indirect command when the shaders do not observe the draw index.

The argument list holds up to eight words. A set bit i in the mask changes argument i
from an offset to a pointer into the same mutable 8-byte-aligned packet.
Relocate each nested pointer field listed in `Packet.pointers` the same
way, using byte offsets from the beginning of `Packet.data`. Offset zero
points at the first byte. Unmarked zero is null. Keep the allocation
stable for the call, copy output fields back and restore the offsets.
All handles are opaque 64-bit values. Use the low 32 bits for 32-bit
arguments. The last three arguments to vkCmdSetDepthBias are f32 bit
patterns passed in floating-point registers. Return zero for void, the
zero-extended low 32 bits for a 32-bit result (including VkResult), or
a full-width session token. The transport returns i32 separately from the
single u64 native result. Status 0 delivers the native result, −1 reports
Unavailable and −2 reports Invalid. Native errors keep their own bit patterns.

For mapped copies, mask 1 selects the packet destination and mask 2 the
packet source. The other argument is a logical address within the session's
mapped range. Check the full span, owner and generation in the runtime and
invalidate on unmap.

Wayland `ProtocolUpload` (109) takes `[0]`, mask 1 and no relocations.
The 72-byte `WlArenaHeader` holds nine little-endian u64 words. The first
two are `0x414e4552414c5748` (`HWLARENA`) and version 1. The next seven
identify the extension roles 400–406 once each. The System service replaces
each role with its opaque session token in place. The link plan owns the
xdg-shell, relative-pointer and pointer-constraints interfaces. Closing the
window destroys proxies and leaves these tokens with the session.

**libvulkan.so.1**

```text
vkAcquireNextImageKHR vkAllocateCommandBuffers vkAllocateDescriptorSets vkAllocateMemory
vkBeginCommandBuffer vkBindBufferMemory vkBindImageMemory vkCmdBeginRendering
vkCmdBindDescriptorSets vkCmdBindIndexBuffer vkCmdBindPipeline vkCmdCopyBuffer
vkCmdCopyBufferToImage vkCmdCopyImageToBuffer vkCmdDispatch vkCmdDispatchIndirect
vkCmdDrawIndexed vkCmdDrawIndexedIndirect vkCmdDrawIndexedIndirectCount vkCmdEndRendering
vkCmdFillBuffer vkCmdPipelineBarrier2 vkCmdPushConstants vkCmdResetQueryPool
vkCmdSetCullMode vkCmdSetDepthBias vkCmdSetFrontFace vkCmdSetScissor vkCmdSetViewport
vkCmdWriteTimestamp2 vkCreateBuffer vkCreateCommandPool vkCreateComputePipelines
vkCreateDescriptorPool vkCreateDescriptorSetLayout vkCreateDevice vkCreateFence
vkCreateGraphicsPipelines vkCreateImage vkCreateImageView vkCreateInstance
vkCreatePipelineLayout vkCreateQueryPool vkCreateSampler vkCreateSemaphore
vkCreateShaderModule vkCreateSwapchainKHR vkCreateWaylandSurfaceKHR vkDestroyBuffer
vkDestroyCommandPool vkDestroyDescriptorPool vkDestroyDescriptorSetLayout vkDestroyDevice
vkDestroyFence vkDestroyImage vkDestroyImageView vkDestroyInstance vkDestroyPipeline
vkDestroyPipelineLayout vkDestroyQueryPool vkDestroySampler vkDestroySemaphore
vkDestroyShaderModule vkDestroySurfaceKHR vkDestroySwapchainKHR vkDeviceWaitIdle
vkEndCommandBuffer vkEnumeratePhysicalDevices vkFreeCommandBuffers vkFreeMemory
vkGetBufferMemoryRequirements vkGetDeviceQueue vkGetFenceStatus vkGetImageMemoryRequirements
vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceProperties
vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceSurfaceCapabilitiesKHR
vkGetPhysicalDeviceSurfaceFormatsKHR vkGetPhysicalDeviceSurfacePresentModesKHR
vkGetPhysicalDeviceSurfaceSupportKHR vkGetQueryPoolResults vkGetSwapchainImagesKHR
vkMapMemory vkQueuePresentKHR vkQueueSubmit vkResetCommandBuffer vkResetFences vkUnmapMemory
vkUpdateDescriptorSets vkWaitForFences
```

**libc.so.6**

```text
close memcpy mmap munmap pipe2 poll read write
```

**libwayland-client.so.0 and libxkbcommon.so.0**

```text
wl_display_cancel_read wl_display_connect wl_display_disconnect wl_display_dispatch
wl_display_dispatch_pending wl_display_flush wl_display_get_fd wl_display_prepare_read
wl_display_read_events wl_display_roundtrip wl_proxy_add_dispatcher wl_proxy_destroy
wl_proxy_marshal_array_flags xkb_context_new xkb_context_unref xkb_keymap_new_from_buffer
xkb_keymap_unref xkb_state_key_get_utf32 xkb_state_new xkb_state_unref xkb_state_update_mask
```

The service supplies fixed interface tokens for the registry, compositor,
surface, seat, keyboard, pointer, output, data device manager, data device,
offer, source, buffer and region. Each lookup has empty arguments, offsets
and data with mask zero. Registry binds negotiate up to output v2 and data
device manager v3. The service checks each child and object argument
against the parent interface and opcode. A server-created offer arrives with its dispatcher attached.
The runtime owns the wl_dispatcher_func_t trampoline and queue.
The trampoline receives implementation (the queue token), target, opcode,
wl_message and wl_argument array. Copy the target, opcode and arguments
according to the signature before returning 0. Supply the registry global
interface string as Event.text, low 32 bits for scalars, handles for objects
and a monotonic receive timestamp in ns. Preserve argument positions for
strings and arrays. Transfer keymap fd ownership to the queue. The consumer
maps it, constructs the xkb state and closes it. The event header contains
five u64 values (proxy, opcode, receive time in ns, argument count, text
length). Bounded loans supply the argument words and UTF-8 bytes. Status
1 delivers an event and 0 indicates an empty queue. Status −3 retains the
head and only writes the header. The package starts with six argument
slots, grows to eight for geometry and loans up to 65,535 text bytes. It
retries once and requires all five header words to match. Geometry carries
concatenated make and model strings with byte offsets and lengths.
Status −2 signals invalid data. Status −1 means fatal queue loss and
propagates as `EventOverflow`, exposed by gfx as `ERR_EVENT_OVERFLOW`. The runtime closes rejected and undrained fds.

A blocked flush returns 0xffffffff. The pump arms POLLOUT alongside POLLIN
on its zero-timeout poll and retries the flush once on writable readiness.
Further EAGAIN defers work to the next pump. Writable-only readiness,
timeouts and failures cancel the prepared read. Only POLLIN allows a read.

Keyboard focus and the latest keyboard or pointer button serial govern
selection ownership. Only an explicit clipboard read requests data. The
request transfers the pipe writer to the service. Reads pump events between
nonblocking attempts and discard incomplete output on error, focus loss,
selection replacement or timeout. Each endpoint allows 16 MiB. Up to 16
concurrent source sends retain independent offsets across pump calls.
Cancellation, replacement and window teardown release outstanding endpoints.

## Scope of verification

The focused law `hirsel.ai/gfx@1/vulkan/native_frame` checks
independent layout offsets and wire bytes, malformed streams, lowering to
an observed indexed draw, rollback, event packing, clock wrap, present
accounting and delayed timestamp availability across slot reuse. It also
checks malformed calls before dispatch, logical ranges, protocol headers,
opaque interface tokens, pointer locking, negative zero in depth bias, native error words, retained FIFO
heads, timed and untimed drains across overflow and poll call ordering.
Its virtual probe stops at the 364-byte mapped readback request. Only the
live probe can verify the returned pixels.

The backend currently uses coherent host-visible buffers even for
device-only requests, one mip
and layer per texture and one sample or 4x MSAA. The window path uses
versioned output and data-device proxies, reports logical and pixel geometry,
and supports bounded focused clipboard transfers. Restoring a visible cursor
after capture, pipeline cache, validation callbacks and presentation pacing
are still outside this package.
