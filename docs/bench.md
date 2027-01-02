# Benchmark generated voxel culling

The headless law and release benchmark consume one native GPU product. It
contains the compiled shader, the matching packer, workgroup dimensions and
the compaction descriptor. Both use the Gfx graph to reset the indexed
command and order the dispatch and its reader.

## Run

Start in the Gfx checkout. Set `HIRSEL` to an absolute path to the Hirsel
executable and `DEVICE` to the consumer's device source directory containing
`cull.gpu.json`, `cull.hirsel` and `visibility.hirsel`. The plan selects
product `native`. Select a Vulkan implementation with `VK_DRIVER_FILES`.
For example, Mesa Intel devices may use
`/usr/share/vulkan/icd.d/intel_icd.json`. Check the reported adapter and
device type. Type 4 means software execution.

```sh
set -eu
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
export GFX_CULL_MODULE="$out/cull_gpu.hirsel"
"$HIRSEL" build "$DEVICE" --gpu cull.gpu.json -o "$GFX_CULL_MODULE"
sh tools/headless.sh "$HIRSEL"
GFX_CULL_VISIBILITY="$DEVICE/visibility.hirsel" GFX_CULL_BENCH=1 \
    sh tools/headless.sh "$HIRSEL"
```

The law requests Vulkan validation layers and reports their availability.
The release benchmark disables the layers. With `GFX_VALIDATE_SPIRV=1`,
the script runs `spirv-val` against the shader bytes returned by the module.
The benchmark compiles the consumer's public visibility predicates for its
CPU reference. Neither executable needs a shader directory at run time.

## Workload and checks

Each of 128 chunk slots holds up to 261 three-word records. A record stores
the first quad and two packed corners. The high corner bytes hold the quad
count and face direction. The camera buffer starts with 32 words of
frustum and eye data followed by 128 six-word origins in metres and voxels.
Beginning at word 800, each ordered reference packs a chunk slot into the
high byte and a resident word offset into the low 24 bits.

The fixture fills chunks from slot 127 downwards. It checks ordered offsets
and rejects references to empty records, even though unused space is valid
in the resident array. Each live block has 1–64 quads. At 8,192 inputs,
stride 1 keeps all 8,192 blocks. Stride 4 keeps 2,048 and rejects two back
faces and one block outside the plane per group of four. Stride 0 rejects
every block. Every survivor emits a 32-byte record and drives 64 instances,
giving 524,288 instances at full visibility.

The law covers counts 0, 1, 63, 64, 65 and 8,192 plus a mixed 65. It also
submits five jobs together. Four offscreen frames exercise the indirect
reader. Only the last expected instance of a visible draw can paint the
target. A nearer red draw must occlude a farther green draw, and empty
frames must clear to black. Every pixel is checked.

The CPU reference decodes the ordered records and applies the same face and
plane predicates as the GPU. An independent fixture oracle checks every CPU
and full Vulkan sample against the known survivors. Order may vary. It
checks exact membership, uniqueness, all eight output words, all five
indirect words and untouched tails including a guard word and guard record.
The resident path starts with poisoned outputs and checks the final result
after the timed submissions. Each submission must complete before its range
is recycled. No device-wide wait may occur during resident samples.

## Read the measurements

Times are nanoseconds. Each distribution discards three warmups per path
and reports eleven raw samples and column medians. CPU and full samples
run consecutively. Resident samples run in a separate loop and share the row
index. Setup reports module decoding, context and capability acquisition,
pipeline creation and buffer setup once per process.

| Field | Timed work |
|---|---|
| `cpu_ns` | Scalar culling and record emission into preallocated memory on one thread |
| `upload_ns` | Upload of the 32 occupied chunk slots (100,224 bytes) and camera data with 8,192 references (35,968 bytes) |
| `encode_ns` | Range allocation, generated packing, bounds checks, graph planning and command encoding |
| `submit_ns` | Backend frame acquisition, encoding or replay and queue submission |
| `wait_ns` | Exact submission wait and range reclamation |
| `download_ns` | Readback of 262,176 record bytes and 24 command bytes including both guards |
| `full_ns` | Wall time from upload through readback including synchronization |
| `resident_ns` | Wall time for range allocation, submission and completion using resident inputs and reusable command bytes |
| `cull_ns`, `resident_cull_ns` | Device timestamps spanning the reset, barriers and dispatch |

Device timestamps overlap host waits. Zero indicates an unavailable timestamp.
Mapped copies on integrated devices include synchronization and host memory
costs. These are synchronized submissions. They exclude drawing and presentation.

## Independent resident culls

The `batch` rows compare the same 1, 4 or 8 jobs with serial submissions and
one combined submission. Each job has 8,192 blocks, a distinct tag in the
first-quad field, its own visible records and its own indirect command.
Only the pipeline and read-only camera buffer are shared. One job gives a
control with identical GPU work in both paths.

The combined graph batches independent clears and dispatches and waits once.
The serial path waits after each submission. Each iteration runs the scalar CPU
reference first and alternates which GPU path goes first. Every GPU path
starts with poisoned outputs and ends with a checked readback per job.

Each time covers **all jobs** in the sample. Divide by `jobs` for cost per
cull. `cpu_ns` covers the scalar loop with separate preallocated outputs.
`serial_ns` sums each submit-through-completion interval. `batch_ns` measures
the single submit-through-completion interval. `serial_cull_ns` sums the
per-submission device intervals. `batch_cull_ns` spans the combined graph.
Poisoning, command preparation, timestamp retrieval, readback and verification
are outside these timed intervals.

## WebGPU maps with full and half precision

The [map benchmark](../bench/web/precision.js) measures the device pass,
a submission using resident buffers, and a complete upload, dispatch,
readback and copy into host memory. Build it from the checkout root with
a compiler supporting reflected maps.

```sh
mkdir -p target/precision
for name in single rounded packed; do
  hirsel build bench/web --gpu "$name.gpu.json" -o "target/precision/$name.json"
done
```

Use a secure browser context with the checkout root available, a
`timestamp-query` adapter and JavaScript `Float16Array`. Check the adapter
information before comparing numbers. The shader does not require the
device's optional half feature.

```js
const { measureMaps } = await import('./bench/web/precision.js');
const adapter = await navigator.gpu.requestAdapter();
const device = await adapter.requestDevice({ requiredFeatures: ['timestamp-query'] });
try {
  const products = {};
  for (const name of ['single', 'rounded', 'packed']) {
    products[name] = await (await fetch('./target/precision/' + name + '.json')).json();
  }
  const { summary, rows } = await measureMaps(device, products);
  console.log(device.adapterInfo, summary, rows);
} finally {
  device.destroy();
}
```

Each variant evaluates `x * 1.5 + 0.25 - x` on 1,048,576 scalar values.
The dyadic inputs vary by round and all intermediates fit binary16 exactly.
The host checks every word against the independent formula `x / 2 + 0.25`.
`single` uses f32. `rounded` uses f32 storage and rounds each arithmetic
result to f16. `packed` reads and writes two f16 values per word.
`converted` runs the same packed shader and includes host conversion
from and back to f32 in its time.

One block of 12 warmup rounds precedes three measured blocks. Orders
rotate within each block. The output buffers are poisoned before timing.
`gpuMs` comes from timestamps around the compute pass. `wallMs` includes
binding, submission, timestamp resolution, queue completion and, in
`roundtrip`, input upload and reading the output into a host array. The
resident case uploads input before timing and reads the result only after
the measured submission. Buffer allocation, compilation, test data generation
and comparison stay outside the timed intervals. `inputBytes` and
`outputBytes` count application payloads during those intervals. Keep
the chronological `rows` alongside the adapter, driver, product digests
and browser version.

### Check conversion boundaries

The [precision probe](../tests/web/precision.js) checks a separate
[map](../bench/web/observe.hirsel) against JavaScript `DataView` float16
and float32 conversions. It needs a secure browser context and a WebGPU
device with storage buffers. Timestamps and `shader-f16` are optional.

```sh
mkdir -p target/precision
hirsel build bench/web --gpu observe.gpu.json -o target/precision/observe.json
```

```js
const { precisionProbe } = await import('./tests/web/precision.js');
const linked = await (await fetch('./target/precision/observe.json')).json();
const adapter = await navigator.gpu.requestAdapter();
const device = await adapter.requestDevice();
try {
  console.log(await precisionProbe(device, linked));
} finally {
  device.destroy();
}
```

The eight comparisons cover 256,020 inputs each. They include both signs of
every binary16 rounding midpoint and its adjacent f32 values, signed zeros,
infinities and NaNs, and every binary16 encoding in both packed lanes.
The probe checks explicit and inferred conversions, saturating conversions
at equal and reduced widths, and the 44 untouched words in the final workgroup.
To test the other profile, build with `--emit web-immediate` and request the
[immediate limit](webgpu.md).

## Dependent WebGPU dispatches and source locations

[The location kernels](../bench/web/locations.hirsel) convert byte offsets to
one-based line numbers and byte columns. They take arbitrary byte strings and
offsets through EOF, including duplicates in any order. Only LF advances a
line. A byte after the final LF begins a new line. A tab occupies one byte.
Unicode scalar columns and malformed input diagnostics belong to the caller.

```sh
mkdir -p target/locations
for name in classify combine locate; do
  hirsel build bench/web --gpu "$name.gpu.json" -o "target/locations/$name.json"
done
```

Serve the checkout over a secure context. Start with a device that supports
storage buffers. For the other profile, build all three with
`--emit web-immediate` and request the [immediate limit](webgpu.md).
In the browser, load the products and exercise the device first.

```js
const products = {};
for (const name of ['classify', 'combine', 'locate']) {
  products[name] = await (await fetch('./target/locations/' + name + '.json')).json();
}
const { locationProbe } = await import('./tests/web/locations.js');
const { locationKernels, measureLocations } = await import('./bench/web/locations.js');
const adapter = await navigator.gpu.requestAdapter();
const device = await adapter.requestDevice();
try {
  console.log(await locationProbe(device, products));
  const kernels = await locationKernels(device, products);
  const bytes = new Uint8Array(await (await fetch('./bench/web/locations.hirsel')).arrayBuffer());
  const offsets = Uint32Array.from({ length: bytes.length + 1 }, (_, i) => i);
  console.log(device.adapterInfo, await measureLocations(device, kernels, bytes, offsets));
} finally {
  device.destroy();
}
```

Each 32-byte block produces a count of LF bytes and the byte position after
the last LF, or zero. The first pass classifies four bytes at once. Masking
the high bit before adding 127 prevents carry between adjacent bytes.
The 64 invocations in each workgroup exchange these pairs. Each merge adds
the counts and takes the rightmost nonzero position. Tail lanes contribute
zero and reach every exchange. The first dispatch writes inclusive prefixes
within groups of 64 blocks. Each later merge dispatch scans the ends of
complete groups from the previous level, alternating two buffers.

The lookup takes the number of preceding blocks apart one base-64 digit
at a time. For each nonzero digit it reads one prefix, from the nearest
group outward. A slot overwritten two levels later always corresponds to
an entire lower group, so the lower digit is zero and lookup skips it.
The last partial block is checked directly. The input is zero padded.
Buffer lengths, dispatch sizes and offsets are checked before encoding.

The [probe](../tests/web/locations.js) exercises every byte boundary in
reverse order, duplicate positions, empty files, partial words, block and
workgroup edges, CRLF, embedded zeros, long lines, consecutive LF bytes,
malformed UTF-8 and all 65,536 two-byte values. A sparse 8 MiB input
checks the three levels around 2,048, 131,072 and 8,388,608 bytes, including
the case where a line started several workgroups earlier. An independent forward
scan checks every returned word. Each of the two scratch buffers and the
result buffer ends with 64 guarded words.

The [benchmark](../bench/web/locations.js) compares four ways to answer
the same requests. Use the same source, offsets, device and browser when
comparing runs. Each round uses identical bytes for its four samples.

| Mode | Work in the timed interval |
|---|---|
| `cpu` | Build an LF bitmap and line and column bases for 32-byte blocks. Answer each query with a masked population count and the last set bit. |
| `serial` | Submit one compute pass per step and wait before recording the next one. |
| `queued` | Submit each step separately, then await all the completions together. |
| `batch` | Use `submitDirect` to encode every dispatch into one compute pass and wait once. |

Four warmup rounds precede six blocks of four rounds. Orders rotate within
each block. A small input change between rounds exercises stale-state
handling. `wallMs` on GPU includes padding, both uploads, argument packing,
encoding, queue completion, mapping and copying the output into a host
array. `downloadBytes` includes the guards. The two intermediate arrays stay
on the device. Setup, poisoning, reference construction and verification
are outside the interval. Use `{ cycles: 0 }` for one correctness round.
Keep the raw rows, driver, product hashes, bytes and query counts with
the results. A 4 MiB input takes four dispatches including the lookup.
The CPU row measures a browser implementation. See the [native comparison](../bench/locations/README.md)
for the same jobs on Vulkan and Metal against a SIMD CPU index.
Neither benchmark measures full compiler throughput.
