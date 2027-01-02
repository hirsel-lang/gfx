import { createDirectPipeline } from '../../web/hgfx_webgpu.js';

const entries = ['single', 'rounded', 'packed'];
const transfers = [[0, 1, 3, 2], [1, 2, 0, 3], [2, 3, 1, 0], [3, 0, 2, 1]];
const orders = [[0, 1, 2], [1, 2, 0], [2, 0, 1], [2, 1, 0], [1, 0, 2], [0, 2, 1]];

function fill(input, expected, phase) {
  // All intermediates are dyadic and exactly representable even in binary16.
  for (let i = 0; i < input.length; i++) {
    const x = (((i * 73 + phase * 101) & 1023) - 512) / 128;
    input[i] = x;
    expected[i] = x / 2 + 0.25;
  }
}

function summarize(rows) {
  const values = rows.map(r => r.wallMs);
  const gpu = rows.map(r => r.gpuMs);
  function stats(series) {
    series.sort((a, b) => a - b);
    const mid = Math.floor(series.length / 2);
    return {
      median: (series[mid] + series[series.length - 1 - mid]) / 2,
      p90: series[Math.ceil(series.length * 0.9) - 1],
    };
  }
  return { wallMs: stats(values), gpuMs: stats(gpu) };
}

export async function measureMaps(device, products, { count = 1 << 20, cycles = 3 } = {}) {
  if (!device.features.has('timestamp-query')) throw Error('Request timestamp-query on this device');
  if (!Number.isSafeInteger(cycles) || cycles < 1 || !Number.isSafeInteger(count) || count < 2 || count % 2 ||
      4 * count > device.limits.maxStorageBufferBindingSize) throw RangeError('Bad count or cycles');
  const owned = [];
  const keep = resource => { owned.push(resource); return resource; };
  const make = (size, usage) => keep(device.createBuffer({ size, usage }));
  const query = keep(device.createQuerySet({ type: 'timestamp', count: 2 }));
  try {
    const resolve = make(16, GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC);
    const stamps = make(16, GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ);
    const timestampWrites = { querySet: query, beginningOfPassWriteIndex: 0, endOfPassWriteIndex: 1 };
    const variants = [];
    for (const name of entries) {
      const linked = products[name];
      if (linked?.compute?.entry !== name || linked.compute.stage !== 'map' ||
          linked.product !== products.single.product ||
          linked.compute.workgroup[0] !== products.single.compute.workgroup[0]) throw Error('Mismatched map ' + name);
      const pipeline = await createDirectPipeline(device, { linked });
      const Type = name === 'packed' ? Float16Array : Float32Array;
      const input = new Type(count);
      const expected = new Type(count);
      const size = input.byteLength;
      const table = make(size, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
      const output = make(size, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC);
      const readback = make(size, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
      const poison = new Uint32Array(size / 4).fill(0xffffffff);
      const args = { table, map_output: output, map_count: size / 4 };
      variants.push({ name, pipeline, input, expected, size, table, output, readback, poison, args });
    }
    const packed = variants.at(-1);
    variants.push({ ...packed, name: 'converted', staging: packed.input,
      input: new Float32Array(count), expected: new Float32Array(count) });
    const rows = [];
    async function sample(variant, mode, round, position) {
      const { name, pipeline, input, expected, size, table, output, readback, poison, args } = variant;
      const transfer = mode === 'roundtrip';
      fill(input, expected, 2 * round + Number(transfer));
      device.queue.writeBuffer(output, 0, poison);
      if (!transfer) device.queue.writeBuffer(table, 0, input);
      await device.queue.onSubmittedWorkDone();
      const start = performance.now();
      if (transfer) {
        if (variant.staging) variant.staging.set(input);
        device.queue.writeBuffer(table, 0, variant.staging ?? input);
      }
      await pipeline.submit({ args }, (encoder, dispatch) => {
        const pass = encoder.beginComputePass({ timestampWrites });
        dispatch(pass);
        pass.end();
        if (transfer) encoder.copyBufferToBuffer(output, 0, readback, 0, size);
        encoder.resolveQuerySet(query, 0, 2, resolve, 0);
        encoder.copyBufferToBuffer(resolve, 0, stamps, 0, 16);
      });
      const done = performance.now();
      if (!transfer) {
        const encoder = device.createCommandEncoder();
        encoder.copyBufferToBuffer(output, 0, readback, 0, size);
        device.queue.submit([encoder.finish()]);
      }
      await readback.mapAsync(GPUMapMode.READ);
      const mapped = readback.getMappedRange();
      const data = variant.staging
        ? new Uint32Array(new Float32Array(new Float16Array(mapped)).buffer)
        : new Uint32Array(mapped.slice(0));
      readback.unmap();
      const fetched = performance.now();
      await stamps.mapAsync(GPUMapMode.READ);
      const [begin, end] = new BigUint64Array(stamps.getMappedRange());
      stamps.unmap();
      if (end <= begin) throw Error('Missing or invalid GPU timestamp');
      const reference = new Uint32Array(expected.buffer);
      for (let i = 0; i < reference.length; i++) {
        if (data[i] !== reference[i]) throw Error(`${name} ${mode} round ${round} word ${i} expected ${reference[i]}, got ${data[i]}`);
      }
      if (round >= 0) rows.push({
        name, mode, round, position, count, inputBytes: transfer ? size : 0, outputBytes: transfer ? size : 0,
        wallMs: (transfer ? fetched : done) - start, gpuMs: Number(end - begin) / 1e6,
      });
    }
    // A block balances all six resident orders and three Latin squares of transfers.
    for (let round = -12; round < 12 * cycles; round++) {
      const modes = round % 2 ? ['resident', 'roundtrip'] : ['roundtrip', 'resident'];
      for (const mode of modes) {
        const schedule = mode === 'roundtrip' ? transfers : orders;
        const order = schedule[(round + 12) % schedule.length];
        for (const [position, id] of order.entries()) await sample(variants[id], mode, round, position);
      }
    }
    const summary = [];
    for (const { name } of variants) for (const mode of ['resident', 'roundtrip']) {
      const subset = rows.filter(r => r.name === name && r.mode === mode);
      if (subset.length) summary.push({ name, mode, samples: subset.length, ...summarize(subset) });
    }
    return { product: products.single.product, count, cycles, summary, rows };
  } finally {
    for (const resource of owned) resource.destroy();
  }
}
