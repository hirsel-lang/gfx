# Metal for Hirsel

`hirsel.ai/gfx/metal@1` is the standalone Apple Silicon backend. Bind the package
from Git subdirectory `metal` under the alias `gfx`. It has no package dependencies
or native archives. The toolchain's `System` provider binds AppKit, Metal,
QuartzCore and the Objective-C runtime when the program is linked.

## Client

Call `gfx.open_service(f)?` with a `Foreign[gfx.MetalService]` on the Initial
thread and pass the result to `gfx.create`. Declare
`Foreign("hirsel.ai/gfx/metal@1/metal/MetalService")` in the program's grants and
launch it with `--grant Foreign=hirsel.ai/gfx/metal@1/metal/MetalService`. On
other targets `open_service` returns `ERR_UNSUPPORTED`. The context owns the
service.

For a deterministic client use `gfx.virtual_service(take handler)`. The handler
receives a checked `gfx.AppleCall`, input bytes, mutable output bytes and one
initialized mutable result word. It returns an i32 transport status. It must
never capture a grant, resource or foreign pointer.
For example, inside a function returning `Result[(), gfx.GfxError] waits` with
a service, shader library, frame command bytes and camera matrix in scope,

```hirsel
let mut ctx = gfx.create(take service, 1280, 720, 0, "Scene", b"")?
let info = gfx.adapter_info(ctx)?
gfx.load_shader_library(mut ctx, library)?
let camera = gfx.create_buffer(mut ctx, 64, gfx.USAGE_UNIFORM | gfx.USAGE_HOST_RING)?
// Create the other resources and encode their assigned IDs in commands.
let Ready(timing) = gfx.frame_begin(mut ctx)? else { return Ok(()) }
gfx.frame_encode(mut ctx, commands)?
gfx.frame_latch_and_submit(mut ctx, camera, 0, matrix)?
let first = gfx.poll_timestamp(mut ctx, timing.frame_id, 0)?
```

* `load_shader_library` accepts a metallib beginning with `MTLB` or UTF-8 MSL.
  Pass UTF-8 entry names to the compute and graphics pipeline constructors.
  Shader buffer 0 holds up to 128 push-constant bytes. Buffer 1 points to a
  65,792-byte Metal 3 argument buffer with 4,096 GPU addresses, 4,096 texture
  IDs and 32 sampler IDs. Samplers 0 and 1 select linear and nearest filtering.
* The four-byte little-endian packet header contains the u16 opcode and u16
  padded length. The backend accepts both 48- and 56-byte dynamic state.
  A first pass validates the full stream and records the sampled pass boundaries.
  A second pass sends each command with borrowed arguments. This keeps command
  storage independent of the number of draws, buffers and passes. Use
  `TEX_ID_SWAPCHAIN` for the drawable and `TEX_ID_NONE` for an absent attachment.
  A render-to-sampled barrier publishes the stored color or resolve target.
  Indirect-count draws and binary pipeline caches return `ERR_UNSUPPORTED`.
* The context owns all resources. Explicitly call `destroy_texture`,
  `destroy_buffer` or `destroy_pipeline` between frames when replacing a resource.
  Call `destroy(take ctx)` for graceful GPU, window and display shutdown;
  dropping `Context` without `destroy` releases its session handles
  non-allocatingly, draining pending submissions and releasing surviving objects. The
  previous submission retires before the next Ready frame. Call `wait_idle` before overwriting
  world data outside a frame.
* For sparse uploads, allocate mapped destinations with `create_scatter_buffer`
  for slot `(frame_id - 1) % FRAME_SLOTS`. The two logical slots alternate even
  though only one submission is outstanding. Reuse a `new_scatter` batch of
  up to 64 spans. Between Ready and encode, call `begin_scatter`, append
  `scatter_span` entries and call `upload_scatter` once. Destination offsets
  are bytes. Source ranges count bytes for A/B/C and words for SourceU32.
  The backend checks the entire batch before writing in order, so later spans
  can overwrite earlier spans. Each byte slice goes directly to the mapped
  buffer through one System copy. Word and camera uploads use 4 KiB
  little-endian chunks after validating the full destination range.
* `try_frame_begin` stages `nextDrawable` on an NSOperationQueue and returns
  `Busy` until ready. On `NeedsRecreate`, call `frame_begin` to acknowledge the
  resize, fetch the new surface and rebuild targets. A live resize commits,
  waits for scheduling and presents inside the transaction. Ordinarily
  `presentDrawable:` precedes commit. Headless frames use offscreen targets
  and can copy a transfer-source texture to a readback buffer.
* Poll initialized byte arrays with `poll_input` and `poll_pointer_samples`.
  Events occupy 16 bytes, pointer samples 48. Pass three initialized u64
  metadata words for drops, epoch and flags. Capture uses disassociated
  AppKit motion. It never asserts the GameController raw bit. Text comes from
  NSEvent characters. Marked-text IME composition, GameController callbacks,
  native fullscreen transition delegates, validation message counts and
  on-glass timestamps are unavailable.

## Input latency

Use the timed polls with the same arguments and results as the ordinary polls.
The two forms consume the same queues. Each timed record appends one little-endian
u64 `recv_mono_ns` to the ordinary record. A short buffer consumes only complete
records and leaves its tail untouched. Each queue holds 512 records and drops
the oldest complete record on overflow.

| Poll | Stride in bytes | Receive offset | Reader |
|---|---|---|---|
| `poll_input_timed` | `TIMED_INPUT_EVENT_BYTES` (24) | `INPUT_RECV_MONO_NS_OFFSET` (16) | `decode_input_event_timed(bytes, byte_offset)` |
| `poll_pointer_samples_timed` | `TIMED_POINTER_SAMPLE_BYTES` (56) | `POINTER_RECV_MONO_NS_OFFSET` (48) | `read_pointer_sample_timed(bytes, index)` |

The backend reads `clock_gettime_nsec_np(CLOCK_UPTIME_RAW)` (8) immediately
after AppKit dequeues each event. All records from that event share the receive
time. Synthetic focus, capture, close and resize records use the time of the
observed change. Frame `now_ns` and Darwin `host.mono_ns` use the same domain.
Subtract `recv_mono_ns` from the host time at submission for receive-to-submit
latency. This interval excludes time spent waiting in AppKit's queue.

The prefix retains the source time from `NSEvent.timestamp` as wrapping u32
milliseconds in `event.time_ms` or u64 nanoseconds in `sample.time_ns`.
Synthetic records use their observation time in both fields. Draining never
restamps queued events. GPU counter calibration remains independent.

## GPU timing

`adapter_info` reports the Metal backend, adapter name, type, registry ID,
valid bits and latest calibrated period in ns per tick. The period is `None`
until the first valid measurement. The supported counter set has 64-bit ticks.

Use unique timestamp packet slots 0 through 63 per frame. A leading marker
samples the start of the first pass. Between passes the first marker samples
the preceding end and the second samples the following start. For render
passes these are vertex start and fragment end. Compute and blit use encoder
start and end. A marker inside a pass with work remaining has no stage
boundary and yields `Unsupported`. Hardware without stage-boundary timestamp
sampling, such as Apple's paravirtual device, reports zero valid bits. A
counter error, an unsampled slot or invalid calibration also yields
`Unsupported`. The Metal SDK defines stage boundary as sampling point 0 and
draw boundary as 1. Draw support alone cannot enable pass attachments.
The device must also expose the timestamp counter set and allocate its buffer.

Poll `poll_timestamp(mut ctx, frame_id, slot)` on a later iteration. It checks
command-buffer status without waiting. `NotReady` and `Expired` distinguish
pending and displaced results. Four frame snapshots retain resolved results.
`Available(sample)` includes the exact frame and slot, raw ticks (including
zero), valid bits and that frame's period. Use `elapsed_ns(first, last)` on
two samples of the same frame. Only GPU counter deltas enter the duration.
Paired `sampleTimestamps:gpuTimestamp:` readings and the Mach timebase calibrate
the scale. Command-buffer GPU start and end times are separate frame telemetry.

## Darwin service contract

`apple.hirsel` passes the session explicitly through `dispatch` and `transport`.
`signatures.hirsel` pairs all 233 operation IDs with their targets, names,
result kinds and operand shapes from `tools/native-toolchain/system-abi.json`
at Hirsel revision `8624fade6620`. `projection.hirsel` checks the receiver, tags, lengths, ranges,
class and selector literals before flattening each scalar to one word. Loan
operands consume no words. After validation, each session reuses the nonzero
handles for the 19 permitted classes and the nextDrawable selector. Those
handles live until session close. Each window event pump drains the previous
autorelease pool, including when an occluded window submits no frames.
The virtual handler sees the same projection on each transport call.

The live binding runs on `Initial` with
`Foreign=hirsel.ai/gfx/metal@1/metal/MetalService`. The top-level gfx grant
cannot authorize it. One `Session` resource owns the grant and
`foreign.Ptr[SessionKind]` from `objc.session.open`, with one consuming
`objc.session.release` after context shutdown. The remaining header
in `platform.hirsel` is

```hirsel
pub fn apple_call(
    f: Foreign[metal.MetalService], s: foreign.Ptr[metal.SessionKind],
    op: u32, receiver: u64, words: List[u64], input: Bytes,
    mut out: Bytes, mut result: List[u64],
) -> i32
```

The binding forwards `AppleCall.op` to the native provider. For MTLBuffer
`contents`, `CopyIn` uses 232 and `CopyOut` uses 233. Validate actual receiver
classes, handle lifetime, native bounds and optional selector availability in
the session. Use 0 for successful transport, −1 for unavailable operations,
−2 for invalid projections and −3 for device loss. Preserve native status words
in `result[0]`.

* A zero receiver selects a system entry. The required base entries are
  `pthread_main_np`, `clock_gettime_nsec_np`, `objc_getClass`, `sel_registerName`,
  `MTLCreateSystemDefaultDevice`, `dispatch_data_create` (copy input),
  `dispatch_release`, and `mach_timebase_info`. Load exported NSString objects
  `NSDefaultRunLoopMode` and `MTLCommonCounterSetTimestamp` by dereferencing
  the corresponding exported data symbols.
* For window placement and pointer capture bind `CFArrayGetCount`,
  `CFArrayGetValueAtIndex`, `CFRelease`, `CGDisplayCopyAllDisplayModes`,
  `CGDisplayCopyDisplayMode`, `CGDisplayModeGetPixelWidth`,
  `CGDisplayModeGetPixelHeight`, `CGDisplayModeGetRefreshRate`,
  `CGDisplayModeRetain`, `CGDisplayModeRelease`, `CGDisplayCapture`,
  `CGDisplaySetDisplayMode`, `CGDisplayRelease`, `CGShieldingWindowLevel`,
  `CGWarpMouseCursorPosition` and `CGAssociateMouseAndMouseCursorPosition`.
* Nonzero receivers use fixed `objc_msgSend` signatures for the named
  Foundation, AppKit, QuartzCore and Metal methods. Register the selector
  before dispatch. Preserve +1 ownership and pool lifetimes. The operation
  queue invokes only CAMetalLayer's `nextDrawable`, without a Hirsel callback.
  `Word` carries a scalar or object according to that method. `Single` and
  `Double` occupy FP lanes. `Pair` and `Quad` are homogeneous aggregates of two
  and four doubles. `Triple` and `Scissor` are three and four NSUInteger words.
  `Viewport` is six doubles. Pass the last three shapes by indirect copy.
  NSRange is two consecutive integer words. Preserve stack arguments beyond x7.
* `Integer`, `Boolean`, `Short` and `Real` return the integer word, zero-extended
  BOOL, zero-extended unsigned short and f64 bits, respectively. `Nothing`
  discards the result. Write `Point` and `Rect` results from d0–d1 or d0–d3
  into exactly 16 or 32 initialized bytes in little-endian order. `Input`, `Output` and
  `OutputAt(8)` loan the input base, output base and second output word for
  one call. The timestamp pair uses both output addresses in one 16-byte loan.
  `mach_timebase_info` uses an 8-byte output. `resolveCounterRange:` takes two
  words grouped as NSRange and returns an NSData handle.
* `CopyIn` and `CopyOut` use the receiver's `contents` (MTLBuffer), `bytes`
  (NSData) or `UTF8String` (NSString). Copy exactly the loan's length at the
  supplied byte offset, bounded by the native object, within the call. CPU
  addresses never leave the service.

## Focused check

```sh
hirsel test metal --all --exact hirsel.ai/gfx/metal@1/metal/metal_frame_contract
```

The law compares independent wire fixtures with Metal argument shapes and
flattened words, including signed base vertices, FP bits and grouped copies.
It rejects malformed projections and tests truncation, delayed input, mixed
polls, time and queue wrap, overflow alignment, clock conversion and stale
slots. It checks scatter range failures before the first write, slot reuse,
batch replay and frame boundaries. A virtual headless frame exercises bootstrap,
blit, late camera upload, submission and delayed counter resolution through
the checked dispatch path. This law does not exercise a physical GPU.

On Apple Silicon, stage the root graphics package and `tests/metal` as sibling
workspace members named `gfx` and `metal`. Copy `metal/fixture.hdata` to
`metal/hirsel.hdata` in that workspace. Point `shaders` at the directory
containing `hgfx_shaders.metallib` built from `shaders/out/*.metal`.

```sh
hirsel test metal --all --exact local/gfx_metal_law@0/frame/metal_frame_zero_bytes \
  --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx --grant Fs --rebind-dir shaders="$SHADER_DIR"
```

This law runs eight headless frames under `bound bytes 0`, including acquisition,
scatter, command encoding, late camera writes, submission and retirement.
GPU readback checks both halves of each image drawn by direct and indirect
indexed calls, plus the first and last camera values and the final scatter word.
The bound measures Hirsel allocations. Metal still owns its native objects.

The same workspace can exercise AppKit in an occluded session. The window
law makes 17,408 timed input and pointer polls without submitting a frame,
then queries the surface and attempts acquisition under the same zero-byte
bound. This exceeds the System session's 16,384 handle slots.

```sh
hirsel test metal --all --exact local/gfx_metal_law@0/frame/metal_window_poll_lifetime \
  --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx
```
