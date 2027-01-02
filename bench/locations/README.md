# Source positions on CPU, Vulkan and Metal

Use the [same three Hirsel kernels](../web/locations.hirsel) as the
[WebGPU experiment](../web/locations.js) to answer an ordered batch
of source location queries. Each result contains a one-based line and
a one-based byte column. Only LF starts a new line. An offset points
between bytes and may equal the input length. This experiment runs
independently of the compiler.

## Run

Start in the Gfx root with the installed Hirsel compiler and a physical
GPU or a Metal device. Give the program exactly 4,194,303 source bytes on
standard input. For comparisons use the same bytes across runs. For an
independent check you can take the first 4,194,303 bytes of a larger
source archive. Save its digest with the results.

```bash
set -eu
mkdir -p target
work=$(mktemp -d "$PWD/target/locations.XXXXXXXX")
mkdir "$work/consumer" "$work/gfx"
cp hirsel.hdata ./*.hirsel "$work/gfx/"
cp -R gfx_core metal vulkan "$work/gfx/"
cp bench/locations/{host,index}.hirsel "$work/consumer/"
cp bench/locations/fixture.hdata "$work/consumer/hirsel.hdata"
printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "consumer"])' > "$work/hirsel.hdata"
for k in classify combine locate; do
    hirsel build bench/web --gpu "$k.gpu.json" --emit native -o "$work/consumer/$k.hirsel"
done
(
    cd "$work"
    hirsel lock .
    hirsel build consumer --frozen --grant Args --grant Stdin --grant Stdout \
        --grant Clock --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx \
        --set build.root_limit=134217728 --target-cpu x86-64-v3 -o locations
)
"$work/locations" check < corpus
"$work/locations" measure < corpus
```

The example targets Linux x86-64 with AVX2. On another CPU omit
`--target-cpu x86-64-v3`. To cross-compile for Apple Silicon, replace
that option with `--target aarch64-apple-darwin` on a toolchain with
the matching Darwin runtime, then run the binary on the Mac. The host
installs each generated Metal library before creating its pipeline.

## What runs

The [CPU implementation](index.hirsel) builds one 64-bit LF mask per
64 bytes with `list.byte_mask`. Each block also records its initial line
and the previous line start. Lookups count preceding matches in one
masked word and use its highest set bit to find the last LF. An extra
empty block covers EOF at a multiple of 64. An independent scalar scan
and binary search check both implementations after each pair.

The [device host](host.hirsel) uses generated argument packers and
workgroup sizes. It classifies 32-byte blocks and uses [64-lane prefix
scans](../../docs/bench.md) to combine groups in alternating buffers.
Only the requested locations and guard bytes come back to the CPU. All
dispatches and their barriers share one submission and one wait. Each
of the three writable buffers ends with 256 guarded bytes.

`check` requests validation, reports the available counters and tests
every offset in reverse order plus repeated endpoints in 22 fixtures.
These include all two-byte combinations, malformed UTF-8, CRLF, embedded
zeros, empty input, workgroup boundaries and incomplete final blocks.
Another 396 queries straddle three successive levels of the prefix tree
in a sparse file. It also checks both corpus sizes.

`measure` uses four warmup pairs followed by 24 measured pairs per size,
alternating which engine runs first. The first 65,537 source bytes have
2,049 queries. The full input has 65,537 queries. As in the browser,
round zero restores the original bytes and each later round changes one
byte. The CPU interval includes indexing and lookup. The GPU interval
includes every source, padding and offset upload, command encoding,
submission and wait, and download of positions and guards. All times
are host nanoseconds. Setup, input generation, poisoning, verification
and printing are outside the paired intervals. The host reports device,
pipeline and buffer setup times separately. Each sample must match every
answer and leave all guards intact.
