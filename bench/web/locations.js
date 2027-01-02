import { createDirectPipeline, submitDirect } from '../../web/hgfx_webgpu.js';

const passes = ['classify', 'combine', 'locate'];
const orders = [
  ['cpu', 'serial', 'batch', 'queued'],
  ['serial', 'queued', 'cpu', 'batch'],
  ['queued', 'batch', 'serial', 'cpu'],
  ['batch', 'cpu', 'queued', 'serial'],
];

function reference(source, offsets) {
  const answer = new Uint32Array(2 * offsets.length);
  const sorted = Array.from(offsets.keys()).sort((i, j) => offsets[i] - offsets[j]);
  let cursor = 0, line = 1, start = 0;
  for (const i of sorted) {
    while (cursor < offsets[i]) {
      if (source[cursor++] === 10) {
        line++;
        start = cursor;
      }
    }
    answer[2 * i] = line;
    answer[2 * i + 1] = offsets[i] - start + 1;
  }
  return answer;
}

function population(word) {
  word -= (word >>> 1) & 0x55555555;
  word = (word & 0x33333333) + ((word >>> 2) & 0x33333333);
  return Math.imul((word + (word >>> 4)) & 0x0f0f0f0f, 0x01010101) >>> 24;
}

function indexed(source, offsets) {
  const blocks = (source.length >>> 5) + 1;
  const masks = new Uint32Array(blocks);
  const lines = new Uint32Array(blocks);
  const starts = new Uint32Array(blocks);
  for (let i = source.indexOf(10); i >= 0; i = source.indexOf(10, i + 1)) masks[i >>> 5] |= 1 << (i & 31);
  let line = 1, start = 0;
  for (let b = 0; b < blocks; b++) {
    lines[b] = line;
    starts[b] = start;
    if (masks[b]) {
      line += population(masks[b]);
      start = 32 * (b + 1) - Math.clz32(masks[b]);
    }
  }
  const answer = new Uint32Array(2 * offsets.length);
  for (let i = 0; i < offsets.length; i++) {
    const at = offsets[i], b = at >>> 5;
    const before = masks[b] & ((1 << (at & 31)) - 1);
    answer[2 * i] = lines[b] + population(before);
    answer[2 * i + 1] = at + 1 - (before ? 32 * (b + 1) - Math.clz32(before) : starts[b]);
  }
  return answer;
}

export async function locationKernels(device, products) {
  const kernels = {};
  for (const name of passes) {
    const linked = products[name];
    const cs = linked?.compute;
    if (cs?.stage !== 'compute' || cs.entry !== name || linked.product !== products.classify.product ||
        cs.workgroup.join(',') !== '64,1,1') throw Error('Mismatched location kernel ' + name);
    kernels[name] = await createDirectPipeline(device, { linked });
  }
  return kernels;
}

// The device keeps both prefix buffers between dispatches. Only locations return to the host.
export async function measureLocations(device, kernels, source, offsets, { cycles = 6 } = {}) {
  const blocks = Math.max(1, Math.ceil(source.length / 32)), queries = offsets.length;
  const groups = n => [Math.ceil(n / 64), 1, 1];
  const guard = 64, sentinel = 0xabababab;
  const prefixBytes = 8 * blocks, siteBytes = 8 * queries, tailBytes = 4 * guard;
  const largest = Math.max(32 * blocks, Math.max(siteBytes, prefixBytes) + tailBytes);
  if (!(source instanceof Uint8Array) || !(offsets instanceof Uint32Array) || !queries ||
      source.length > 0xffffffdf || !Number.isSafeInteger(cycles) || cycles < 0 ||
      groups(Math.max(blocks, queries))[0] > device.limits.maxComputeWorkgroupsPerDimension ||
      largest > device.limits.maxStorageBufferBindingSize ||
      Math.max(largest, siteBytes + 3 * tailBytes) > device.limits.maxBufferSize ||
      offsets.some(i => i > source.length)) throw RangeError('Bad input, offsets, device limits or cycles');
  const owned = [];
  function buffer(size, usage = GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC) {
    const buf = device.createBuffer({ size, usage });
    owned.push(buf);
    return buf;
  }
  try {
    const words = buffer(32 * blocks), positions = buffer(offsets.byteLength);
    const scratch = [buffer(prefixBytes + tailBytes), buffer(prefixBytes + tailBytes)];
    const sites = buffer(siteBytes + tailBytes);
    const readback = buffer(siteBytes + 3 * tailBytes, GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
    const poison = new Uint32Array((Math.max(siteBytes, prefixBytes) + tailBytes) / 4).fill(sentinel);
    const jobs = [];
    function step(kernel, args, n) {
      jobs.push({ kernel, input: { args, workgroups: groups(n) } });
    }
    step(kernels.classify, { words, records: scratch[0], blocks }, blocks);
    let at = 0;
    for (let distance = 64; distance <= blocks; distance *= 64) {
      step(kernels.combine, { prior: scratch[at], records: scratch[1 - at], blocks, distance },
        Math.floor(blocks / distance));
      at = 1 - at;
    }
    step(kernels.locate, { words, prefix: scratch[0], tiles: scratch[1], offsets: positions, sites, queries }, queries);
    function download(encoder) {
      encoder.copyBufferToBuffer(sites, 0, readback, 0, siteBytes + tailBytes);
      for (let i = 0; i < 2; i++) {
        encoder.copyBufferToBuffer(scratch[i], prefixBytes, readback, siteBytes + (i + 1) * tailBytes, tailBytes);
      }
    }
    async function runGpu(mode, bytes) {
      const packed = new Uint8Array(32 * blocks);
      packed.set(bytes);
      device.queue.writeBuffer(words, 0, packed);
      device.queue.writeBuffer(positions, 0, offsets);
      if (mode === 'batch') {
        await submitDirect(device, (encoder, bind) => {
          const pass = encoder.beginComputePass();
          for (const { kernel, input } of jobs) bind(pass, kernel, input);
          pass.end();
          download(encoder);
        });
      } else {
        const queued = [];
        for (const [i, { kernel, input }] of jobs.entries()) {
          const done = kernel.submit(input, (encoder, dispatch) => {
            const pass = encoder.beginComputePass();
            dispatch(pass);
            pass.end();
            if (i + 1 === jobs.length) download(encoder);
          });
          if (mode === 'serial') await done;
          else queued.push(done);
        }
        for (const result of await Promise.allSettled(queued)) {
          if (result.status === 'rejected') throw result.reason;
        }
      }
      await readback.mapAsync(GPUMapMode.READ);
      const data = new Uint32Array(readback.getMappedRange().slice(0));
      readback.unmap();
      return data;
    }
    const rows = [];
    const bytes = source.slice();
    for (let round = cycles ? -4 : 0; round < (cycles ? 4 * cycles : 1); round++) {
      if (round !== 0 && bytes.length) {
        const index = ((round + 4) * 65537) % bytes.length;
        bytes[index] = bytes[index] === 10 ? 0 : 10;
      }
      if (!round) bytes.set(source);
      const expected = reference(bytes, offsets);
      for (const [position, mode] of orders[(round + 4) % 4].entries()) {
        if (mode !== 'cpu') {
          for (const buf of [...scratch, sites]) device.queue.writeBuffer(buf, 0, poison, 0, buf.size / 4);
          await device.queue.onSubmittedWorkDone();
        }
        const start = performance.now();
        const actual = mode === 'cpu' ? indexed(bytes, offsets) : await runGpu(mode, bytes);
        const wallMs = performance.now() - start;
        if (actual.length !== expected.length + (mode === 'cpu' ? 0 : 3 * guard)) throw Error('Short locations');
        for (let i = 0; i < actual.length; i++) {
          const want = i < expected.length ? expected[i] : sentinel;
          if (actual[i] !== want) throw Error(`${mode} round ${round} word ${i} expected ${want}, got ${actual[i]}`);
        }
        if (round >= 0) rows.push({ round, position, mode, wallMs });
      }
    }
    return { bytes: source.length, queries, blocks, steps: jobs.length,
      uploadBytes: words.size + positions.size, downloadBytes: readback.size, rows };
  } finally {
    for (const buf of owned) buf.destroy();
  }
}
