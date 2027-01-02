# One histogram on WebGPU, Vulkan and Metal

[The shader](histogram.hirsel) gives every active cell a ticket in one of 16
bins. Each workgroup has 8 × 4 × 2 lanes. The shader guards all three axes
before flattening the coordinates or touching memory. Its output encodes the
previous counter and the lane within the group. A final atomic increments the
total even though the shader ignores its return value.

Both hosts test ten shapes, including each empty dimension, overdispatch,
all cells hitting the same bin and counters starting two increments before
wraparound. Each bucket must issue every expected ticket exactly once.
Invocation order can vary between runs. Unused words must keep their sentinel.
These are bounded examples. Check dimensions, capacities and integer ranges
before dispatching data from outside the application.

## WebGPU

From the Gfx root, generate a linked product for a page that can import
[the browser checks](../web/direct.js) and fetch the resulting file.

```sh
mkdir -p target
hirsel build tests/compute --gpu histogram.gpu.json -o target/histogram.json
```

```js
const { linkedHistogramProbe } = await import('./tests/web/direct.js');
const linked = await (await fetch('./target/histogram.json')).json();
const adapter = await navigator.gpu.requestAdapter();
const device = await adapter.requestDevice();
try {
  console.log(await linkedHistogramProbe(device, linked));
} finally {
  device.destroy();
}
```

For `--emit web-immediate`, first check the
[immediate-data requirements](../../docs/webgpu.md) and request
`maxImmediateSize` of at least `linked.compute.push_bytes` on the device.
The browser host uses reflected argument names, slots and workgroup size.

## Native

[The Hirsel host](host.hirsel) calls the generated packer, loads the
compiled SPIR-V on Vulkan or the embedded MSL on Metal, checks the dispatch,
waits for its submission and checks the downloaded words. It also checks
all 27 assignments of three buffer slots to the three parameters.

Use a workspace with sibling `gfx` and `consumer` members. For example, on a
Linux build host with a Vulkan device, start from the Gfx root and run the
following commands. Keep the generated module in the build directory.

```sh
mkdir -p target
work=$(mktemp -d "$PWD/target/histogram.XXXXXXXX")
mkdir "$work/consumer" "$work/gfx"
cp hirsel.hdata ./*.hirsel "$work/gfx/"
cp -R gfx_core metal vulkan "$work/gfx/"
cp tests/compute/host.hirsel "$work/consumer/"
cp tests/compute/fixture.hdata "$work/consumer/hirsel.hdata"
printf '%s\n' 'pkg_v1.Workspace(members: ["gfx", "consumer"])' > "$work/hirsel.hdata"
hirsel build tests/compute --gpu histogram.gpu.json --emit native -o "$work/consumer/device.hirsel"
cd "$work"
hirsel lock .
hirsel build consumer --frozen --grant Stdout --grant Clock \
  --grant Foreign=hirsel.ai/gfx@1/gfx/Gfx --set build.root_limit=67108864 -o histogram
./histogram
```

For the Mac version, use the same generated module, grant set and lock.
Build for `aarch64-apple-darwin` with the Darwin target runtime installed
and run the resulting executable on the Mac. The host requires a GPU. It
prints the selected adapter, each completed shape and the available
validation counts.
