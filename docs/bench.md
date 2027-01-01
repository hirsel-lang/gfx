# Benchmark generated voxel culling

This Vulkan benchmark uses the same generated host bindings and SPIR-V as the
headless cull law. The CPU implementation calls the same face and plane
predicates as the device program. It reads a packed 48-byte descriptor for
each block and writes a packed 32-byte record for each survivor plus the
20-byte indirect draw command.

## Run

Start in the Gfx checkout. Set `HIRSEL` and `HIRSEL_GPU` to absolute paths to
the Hirsel and GPU compiler executables. Set `DEVICE` to the absolute path of
the consumer's directory containing `visibility.hirsel` and `cull.hirsel`.
Select the Vulkan implementation with `VK_DRIVER_FILES`. For example, a Mesa
Intel device may use `/usr/share/vulkan/icd.d/intel_icd.json`. Check the
reported adapter and device type. Type 4 means software execution.

```sh
set -eu
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
export GFX_CULL_VISIBILITY="$DEVICE/visibility.hirsel"
for width in 8 32 64
do
    export GFX_CULL_SPV="$out/$width.spv"
    export GFX_CULL_BINDINGS="$out/$width.hirsel"
    (
        cd "$DEVICE"
        "$HIRSEL_GPU" spirv compute cs_voxel_cull "$width" 1 1 visibility.hirsel cull.hirsel > "$GFX_CULL_SPV"
        "$HIRSEL_GPU" bindings compute cs_voxel_cull "$width" 1 1 visibility.hirsel cull.hirsel > "$GFX_CULL_BINDINGS"
    )
    GFX_CULL_BENCH=1 sh tools/headless.sh "$HIRSEL"
done
```

With `GFX_CULL_BENCH` unset, the same SPIR-V and bindings select the
correctness law covering 0, 1, 63, 64, 65 and mixed 65 inputs. A second case
in the same law submits five independent jobs together, including a zero-count
clear, a partial group, a mixed group and an all-rejected job. The law requests
validation layers. The release benchmark runs without those layers.

## Workload and checks

Each width processes 8,192 blocks. The `stride` column identifies the
distribution. A stride of 1 keeps all 8,192 blocks. A stride of 4 keeps 2,048
and cycles through an empty block, a back face and a block outside the plane
between survivors. A stride of 0 rejects every block. Each survivor contributes
64 instances at every workgroup width. The full draw has 524,288 instances.

The harness checks every CPU and full Vulkan sample against the known fixture.
Order can vary, so the oracle checks the identity of each emitted block,
rejects repeats, compares all eight words and verifies exact membership, the
indirect command and untouched output bytes including one guard record. The
resident path starts from poisoned output and checks the final result after the
timed submissions. Each submission must complete before its range is recycled.
No device-wide wait may occur during resident samples.

## Read the measurements

All times are nanoseconds. Each distribution discards three warmups per path
and reports eleven raw samples and their column medians. CPU and full samples
run consecutively. Resident samples run in a separate loop and share the row
index. Setup reports shader file read, context and capability acquisition,
pipeline creation and buffer setup once per process.

| Field | Timed work |
|---|---|
| `cpu_ns` | Scalar culling and record emission into preallocated memory on one thread |
| `upload_ns` | Upload of 393,216 descriptor bytes and 128 uniform bytes |
| `encode_ns` | Range allocation, generated packing and launch sizing, clear, barrier and dispatch command encoding |
| `submit_ns` | Backend frame acquisition, encoding or replay and queue submission |
| `wait_ns` | Exact submission wait and range reclamation |
| `download_ns` | Readback of 262,176 record bytes including the guard plus the 20-byte draw command |
| `full_ns` | Wall time from upload through readback including synchronization |
| `resident_ns` | Wall time for range allocation, submission and completion using resident inputs and reusable command bytes |
| `dispatch_ns`, `resident_dispatch_ns` | Vulkan timestamps bracketing pipeline binding, push and dispatch after the transfer barrier |

Device timestamps overlap host waits. Zero indicates an unavailable timestamp.
Divide a median by the surviving record count for nanoseconds per output on
nonempty workloads. Mapped copies on integrated devices include synchronization
and host memory costs. This benchmark measures one synchronized submission at
a time. It does not measure overlap with drawing or pipelined frame throughput.

## Independent resident culls

The `batch` rows compare the same 1, 4 or 8 jobs with serial submissions and
one combined submission. Each job has 8,192 descriptors in its own input
buffer, a job tag in the emitted chunk coordinates, its own visible records
and its own indirect command. Only the pipeline and read-only planes are
shared. One job gives a control with identical GPU work in both paths.

The combined stream clears every indirect command, issues one transfer
barrier and dispatches once per job. It waits once. The serial path repeats
that sequence for each job and waits after each submission. Both use
pre-encoded streams and dedicated buffers. Each iteration runs the scalar CPU
reference first and alternates which GPU path goes first. Every GPU path
starts with poisoned outputs and ends with a readback. The fixture oracle
checks each job after every iteration, including a guard word past each
20-byte command and a guard record past each visible buffer's usable range.

Each time covers **all jobs** in the sample. Divide by `jobs` for cost per
cull. `cpu_ns` covers the scalar loop with separate preallocated outputs.
`serial_ns` sums each submit-through-completion interval. `batch_ns` measures
the single submit-through-completion interval. `serial_dispatch_ns` sums the
per-submission device intervals. `batch_dispatch_ns` spans all dispatches
after the shared barrier. Poisoning, command preparation, timestamp retrieval,
readback and verification are outside the timed intervals. These measurements
estimate costs when independent work is already resident. They exclude work
to prepare a frame, consume the indirect draws and present it.
