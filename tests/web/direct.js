import { createDirectPipeline } from '../../web/hgfx_webgpu.js';

function check(value, why) {
  if (!value) throw new Error(why);
}

async function rejects(promise, ...types) {
  try { await promise; }
  catch (error) {
    if (types.includes(error.constructor.name)) return error;
    throw error;
  }
  throw new Error('invalid pipeline or binding accepted');
}

function readback(device, size) {
  return device.createBuffer({ size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
}

async function read(buffer, View) {
  try {
    await buffer.mapAsync(GPUMapMode.READ);
    return new View(buffer.getMappedRange().slice(0));
  } finally { buffer.destroy(); }
}

function grade(byte, gamma) {
  const x = byte / 255;
  const encoded = x <= 0.0031308 ? 12.92 * x : 1.055 * Math.pow(x, 1 / 2.4) - 0.055;
  const y = Math.pow(encoded, gamma);
  return Math.round(255 * (y <= 0.04045 ? y / 12.92 : Math.pow((y + 0.055) / 1.055, 2.4)));
}

const format = 'rgba8unorm';

async function postPixels(device, pipeline, exercise) {
  const src = device.createTexture({ size: [1, 1], format, usage: GPUTextureUsage.COPY_DST | GPUTextureUsage.TEXTURE_BINDING });
  const dst = device.createTexture({ size: [1, 1], format, usage: GPUTextureUsage.COPY_SRC | GPUTextureUsage.RENDER_ATTACHMENT });
  const texel = [31, 127, 231, 255];
  const draw = async (input, gamma) => {
    const out = readback(device, 4);
    try {
      await pipeline.submit(input, (encoder, bind) => {
        const pass = encoder.beginRenderPass({ colorAttachments: [{
          view: dst.createView(), loadOp: 'clear', storeOp: 'store', clearValue: [0, 0, 0, 0],
        }] });
        bind(pass);
        pass.draw(3);
        pass.end();
        encoder.copyTextureToBuffer({ texture: dst }, { buffer: out }, [1, 1]);
      });
    } catch (error) { out.destroy(); throw error; }
    const pixel = await read(out, Uint8Array);
    if (gamma !== undefined) {
      check(pixel.every((v, i) => Math.abs(v - grade(texel[i], gamma)) <= 1), 'incorrect post grade');
    }
    return [...pixel];
  };
  try {
    device.queue.writeTexture({ texture: src }, new Uint8Array(texel), {}, [1, 1]);
    const sampler = device.createSampler({ minFilter: 'linear', magFilter: 'linear' });
    return await exercise(draw, src.createView(), sampler);
  } finally { src.destroy(); dst.destroy(); }
}

export async function linkedPostProbe(adapter, linked, halfAlpha) {
  const requiredLimits = {};
  if (linked.product === 'web-immediate') {
    check(navigator.gpu.wgslLanguageFeatures.has('immediate_address_space'), 'immediate WGSL unavailable');
    requiredLimits.maxImmediateSize = Math.max(linked.vertex.push_bytes, linked.fragment.push_bytes);
    check(adapter.limits.maxImmediateSize >= requiredLimits.maxImmediateSize, 'insufficient immediate data');
  }
  const device = await adapter.requestDevice({ requiredLimits });
  const errors = [];
  device.addEventListener('uncapturederror', event => errors.push(event.error.message));
  try {
    const pipeline = await createDirectPipeline(device, { linked, targets: [{ format }] });
    const edits = [];
    const pixels = await postPixels(device, pipeline, async (draw, texture, sampler) => {
      const args = { texture, sampler, bearing: 0, dust: 0, strength: 0, pulse: 0, live: 0 };
      const render = gamma => draw({ args: { ...args, gamma } }, gamma);
      const neutral = await render(1);
      await rejects(draw({ args: { ...args, texture: sampler, sampler: texture, gamma: 1 } }), 'TypeError');
      const fields = linked.fragment.fields.map(([name, type]) =>
        [name === 'bearing' ? 'gamma' : name === 'gamma' ? 'bearing' : name, type]);
      await rejects(pipeline.reload({ ...linked, fragment: { ...linked.fragment, fields } }), 'TypeError');
      await rejects(pipeline.reload({ ...linked, fragment: { ...linked.fragment, source: '@fragment fn invalid' } }),
        'GPUValidationError', 'GPUPipelineError');
      const bright = await render(0.5);
      const same = await pipeline.reload(linked);
      check(same.status === 'unchanged' && !same.compiledStages.length, 'rebuilt unchanged shader');
      const obsolete = new AbortController();
      const cancelled = pipeline.reload(halfAlpha, { signal: obsolete.signal });
      obsolete.abort();
      const fresh = pipeline.reload(halfAlpha);
      check((await rejects(cancelled, 'DOMException')).name === 'AbortError', 'wrong cancellation reason');
      const changed = await fresh;
      check(changed.status === 'rebuilt' && changed.compiledStages.join() === 'fragment', 'unexpected stage rebuild');
      const dim = await draw({ args: { ...args, gamma: 1 } });
      check(dim[3] === 128 && dim.slice(0, 3).every((v, i) => v === neutral[i]), 'edited shader did not reach the pixel');
      const undo = await pipeline.reload(linked);
      check(undo.status === 'restored' && !undo.compiledStages.length, 'undo recompiled');
      edits.push(same, changed, dim, undo);
      return [neutral, bright, await render(2)];
    });
    check(!errors.length, errors.join('\n'));
    return { product: linked.product, interface: linked.interface, pixels, edits };
  } finally { device.destroy(); }
}

async function post(device, profile, sources) {
  const visibility = GPUShaderStage.FRAGMENT;
  const bindings = [
    { binding: 2, visibility, texture: { sampleType: 'float' } },
    { binding: 6, visibility, sampler: { type: 'filtering' } },
  ];
  const descriptor = { profile, pushBytes: 32, bindings,
    vertex: { entryPoint: 'vs_post', code: sources.vs_post },
    fragment: { entryPoint: 'fs_post', code: sources.fs_post, targets: [{ format }] } };
  const pipeline = await createDirectPipeline(device, descriptor);
  await rejects(createDirectPipeline(device, { ...descriptor, bindings: [
    { binding: 2, visibility, texture: { sampleType: 'unfilterable-float' } }, bindings[1],
  ] }), 'GPUPipelineError', 'GPUValidationError');
  return postPixels(device, pipeline, async (draw, texture, sampler) => {
    const entries = [{ binding: 2, resource: texture }, { binding: 6, resource: sampler }];
    const input = gamma => {
      const push = new Float32Array(10).subarray(1, 9);
      push[7] = gamma;
      return { entries, push };
    };
    await rejects(draw({ ...input(1), entries: [{ binding: 6, resource: texture }, { binding: 2, resource: sampler }] }),
      'GPUValidationError');
    await rejects(pipeline.reload({ vertex: sources.vs_post, fragment: '@fragment fn invalid' }),
      'GPUValidationError', 'GPUPipelineError');
    await rejects(pipeline.reload({ vertex: sources.vs_post, fragment:
      '@group(0) @binding(2) var<storage, read> data: vec4f; ' +
      '@fragment fn fs_post(@location(0) uv: vec2f) -> @location(0) vec4f { return data; }' }),
      'GPUPipelineError', 'GPUValidationError');
    const before = [1, 0.5, 2].map(gamma => draw(input(gamma), gamma));
    const replacement = pipeline.reload({ vertex: sources.vs_post,
      fragment: '@fragment fn fs_post(@location(0) uv: vec2f) -> @location(0) vec4f { return vec4f(uv, 0, 1); }' });
    const [original] = await Promise.all([Promise.all(before), replacement]);
    const changed = await draw(input(1));
    check(changed[0] === 128 && changed[1] === 128 && changed[2] === 0 && changed[3] === 255, 'reload missed');
    return original;
  });
}

async function cull(device, profile, code, width, pushWords) {
  const bindings = [0, 1, 2, 3].map(binding => ({ binding, visibility: GPUShaderStage.COMPUTE,
    buffer: { type: binding < 2 ? 'read-only-storage' : 'storage' } }));
  const pipeline = await createDirectPipeline(device, { profile, pushBytes: pushWords * 4, bindings,
    compute: { entryPoint: 'cs_voxel_cull', code } });
  const instances = [];
  for (const [count, mixed] of [[0], [1], [63], [64], [65], [65, true]]) {
    const size = Math.max(1, count);
    const input = new Uint32Array(12 * size), bounds = new Float32Array(input.buffer);
    const expected = [];
    for (let i = 0; i < count; ++i) {
      const row = i * 12;
      const reject = mixed ? i % 4 : 0;
      bounds.set([reject === 1 ? -5 : -0.5, reject === 2 ? 2 : -0.5, -0.5], row);
      bounds.set([reject === 1 ? -4 : 0.5, reject === 2 ? 3 : 0.5, 0.5], row + 4);
      const n = reject === 3 ? 0 : i % 64 + 1;
      const face = reject === 2 ? 0 : 6;
      input[row + 3] = 1000 + i;
      input.set([n | (face << 8), 3 * i, 5 * i, 7 * i], row + 7);
      if (!reject) expected.push([1000 + i, n, 3 * i, 5 * i, 7 * i, face, 0, 0].join(','));
    }
    const planes = new Float32Array(28);
    planes[0] = 1;
    for (let i = 0; i < 6; ++i) planes[i * 4 + 3] = 1;
    const buffers = [input, planes, new Uint32Array(8 * size), new Uint32Array(5)].map(data => {
      const buffer = device.createBuffer({ size: data.byteLength,
        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST });
      device.queue.writeBuffer(buffer, 0, data);
      return buffer;
    });
    const entries = buffers.map((buffer, binding) => ({ binding, resource: { buffer } }));
    const out = readback(device, 20 + 32 * size);
    const push = new Uint32Array(pushWords);
    push[4] = count;
    try {
      await pipeline.submit({ entries, push }, (encoder, bind) => {
        const pass = encoder.beginComputePass();
        bind(pass);
        pass.dispatchWorkgroups(Math.ceil(count / width));
        pass.end();
        encoder.copyBufferToBuffer(buffers[3], 0, out, 0, 20);
        encoder.copyBufferToBuffer(buffers[2], 0, out, 20, 32 * size);
      });
    } catch (error) { out.destroy(); throw error; }
    finally { buffers.forEach(buffer => buffer.destroy()); }
    const result = await read(out, Uint32Array);
    const args = [expected.length ? 6 : 0, expected.length * 64, 0, 0, 0];
    check(String(result.slice(0, 5)) === String(args), 'incorrect indirect draw');
    const actual = expected.map((_, i) => String(result.slice(5 + i * 8, 13 + i * 8)));
    check(expected.sort().join(';') === actual.sort().join(';'), 'wrong visible records');
    check(!result.slice(5 + expected.length * 8).some(Boolean), 'extra visible record');
    instances.push(result[1]);
  }
  return instances;
}

export async function directProbe(device, profile, sources, width = 64, pushWords = 8) {
  const pixels = await post(device, profile, sources);
  const instances = await cull(device, profile, sources.cs_voxel_cull, width, pushWords);
  return { profile, width, pixels, instances };
}

export async function linkedMapProbe(device, linked) {
  const pipeline = await createDirectPipeline(device, { linked });
  const width = linked.compute.workgroup[0];
  const values = new Uint32Array(width + 2);
  for (let i = 0; i < values.length; i++) values[i] = Math.imul(0x80000007, i + 1);
  const bytes = values.byteLength;
  const table = device.createBuffer({ size: bytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
  const output = device.createBuffer({
    size: bytes, usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST,
  });
  const scale = 23;
  const counts = [0, 1, width - 1, width, width + 1];
  try {
    device.queue.writeBuffer(table, 0, values);
    const args = { table, scale, map_output: output };
    await rejects(pipeline.dispatch({ ...args, map_count: values.length + 1 }), 'RangeError');
    await rejects(pipeline.dispatch({ ...args, map_output: table, map_count: 1 }), 'TypeError');
    for (const map_count of counts) {
      device.queue.writeBuffer(output, 0, new Uint32Array(values.length).fill(0xabababab));
      await pipeline.dispatch({ ...args, map_count });
      const copy = readback(device, bytes);
      const encoder = device.createCommandEncoder();
      encoder.copyBufferToBuffer(output, 0, copy, 0, bytes);
      device.queue.submit([encoder.finish()]);
      const data = await read(copy, Uint32Array);
      for (let i = 0; i < values.length; i++) {
        const word = i < map_count ? Math.imul(values[i], scale) >>> 0 : 0xabababab;
        check(data[i] === word, `map_count ${map_count} wrote ${data[i]} at ${i} instead of ${word}`);
      }
    }
    return counts;
  } finally { table.destroy(); output.destroy(); }
}

export async function linkedHistogramProbe(device, linked) {
  const pipeline = await createDirectPipeline(device, { linked });
  const tile = linked.compute.workgroup;
  check(String(tile) === '8,4,2', 'unexpected histogram tile');
  const shapes = [[0, 5, 3], [7, 0, 9], [7, 5, 0], [1, 1, 1], [7, 3, 1], [8, 4, 2],
    [9, 5, 3], [19, 12, 11], [64, 17, 5], [131, 37, 11]];
  const poison = 0xabababab;
  const usage = GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST;
  const allocate = data => {
    const buffer = device.createBuffer({ size: data.byteLength, usage });
    device.queue.writeBuffer(buffer, 0, data);
    return buffer;
  };
  const totals = [];
  for (const [width, height, depth] of shapes) {
    const n = width * height * depth;
    const groups = [width, height, depth].map((v, i) => Math.max(1, Math.ceil(v / tile[i])));
    const input = new Uint32Array(n + 64).fill(poison);
    const initial = new Uint32Array(32).fill(poison);
    const sizes = new Uint32Array(16);
    for (let b = 0; b < 16; b++) initial[b] = b % 2 ? 0xfffffffe : b * 17;
    initial[16] = 0;
    for (let i = 0; i < n; i++) {
      input[i] = width === 64 ? 13 : Math.imul(i + 11, 0x9e3779b9) ^ (i >>> 4);
      sizes[input[i] & 15]++;
    }
    const table = allocate(input);
    const tickets = allocate(new Uint32Array(input.length).fill(poison));
    const bins = allocate(initial);
    const args = { width, height, depth, bins, tickets, table };
    const result = readback(device, tickets.size + bins.size);
    try {
      await rejects(pipeline.dispatch({ ...args, bins: tickets }, groups), 'TypeError');
      await rejects(pipeline.dispatch({ ...args, tickets: table }, groups), 'TypeError');
      await pipeline.submit({ args, workgroups: groups }, (encoder, dispatch) => {
        const pass = encoder.beginComputePass();
        dispatch(pass);
        pass.end();
        encoder.copyBufferToBuffer(tickets, 0, result, 0, tickets.size);
        encoder.copyBufferToBuffer(bins, 0, result, tickets.size, bins.size);
      });
      await result.mapAsync(GPUMapMode.READ);
      const output = new Uint32Array(result.getMappedRange());
      const counters = output.subarray(input.length);
      check(counters[16] === n, 'ignored atomic result lost its side effect');
      check(output.subarray(n, input.length).every(x => x === poison), 'ticket tail written');
      check(counters.subarray(17).every(x => x === poison), 'counter tail written');
      const seen = Array.from(sizes, (size, bucket) => {
        const end = (initial[bucket] + size) >>> 0;
        check(counters[bucket] === end, `wrong count for bucket ${bucket}`);
        return new Uint8Array(size);
      });
      let i = 0;
      for (let z = 0; z < depth; z++) for (let y = 0; y < height; y++) for (let x = 0; x < width; x++, i++) {
        const lane = x % 8 + 8 * (y % 4) + 32 * (z % 2);
        const bucket = input[i] & 15;
        const ticket = ((output[i] ^ (lane << 24)) - initial[bucket]) >>> 0;
        check(seen[bucket][ticket] === 0, `duplicate or out-of-range ticket ${ticket} at ${i} in bucket ${bucket}`);
        seen[bucket][ticket] = 1;
      }
      totals.push(counters[16]);
    } finally { result.destroy(); table.destroy(); tickets.destroy(); bins.destroy(); }
  }
  return totals;
}
