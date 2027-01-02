import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test from 'node:test';
import { createDirectPipeline, submitDirect } from '../../web/hgfx_webgpu.js';

globalThis.GPUShaderStage = { VERTEX: 1, FRAGMENT: 2, COMPUTE: 4 };
globalThis.GPUBufferUsage = { STORAGE: 128 };
globalThis.GPUTextureView = class {};
globalThis.GPUSampler = class {};
globalThis.GPUBuffer = class {};
const features = new Set(['immediate_address_space']);
Object.defineProperty(globalThis, 'navigator', { configurable: true, value: { gpu: { wgslLanguageFeatures: features } } });

function deferred() {
  let finish;
  const promise = new Promise(resolve => { finish = resolve; });
  return { promise, finish };
}

function fixture() {
  const buffers = [], completions = [], bound = [], sources = [], layouts = [];
  const renders = [], groups = [], immediates = [], loss = deferred();
  const kernels = [], dispatches = [], commands = [];
  let depth = 0;
  async function compile({ module }) {
    if (module === 'invalid') throw new Error('incompatible pipeline');
    return { module, getBindGroupLayout: index => ({ index, module }) };
  }
  const device = {
    limits: { maxImmediateSize: 0, maxComputeWorkgroupSizeX: 256, maxComputeWorkgroupSizeY: 256,
      maxComputeWorkgroupSizeZ: 64, maxComputeInvocationsPerWorkgroup: 256, maxComputeWorkgroupsPerDimension: 65535 },
    lost: loss.promise,
    pushErrorScope(type) { assert.equal(type, 'validation'); assert.equal(++depth, 1); },
    popErrorScope() { assert.equal(--depth, 0); return Promise.resolve(null); },
    createBindGroupLayout: ({ entries }) => entries,
    createPipelineLayout: layout => layout,
    createShaderModule({ code }) { sources.push(code); return code; },
    createComputePipelineAsync(plan) { kernels.push(plan); return compile(plan.compute); },
    createRenderPipelineAsync(plan) { renders.push(plan); return compile(plan.fragment); },
    createBuffer({ size, mappedAtCreation }) {
      assert(mappedAtCreation);
      const data = new ArrayBuffer(size);
      const buffer = { data, getMappedRange: () => data, unmap() {}, destroy() { this.destroyed = true; } };
      buffers.push(buffer);
      return buffer;
    },
    createBindGroup({ layout, entries }) { layouts.push(layout); return entries; },
    createCommandEncoder: () => ({
      beginComputePass() { commands.push('compute'); return pass; },
      beginRenderPass() { commands.push('render'); return pass; },
      copyBufferToBuffer(...args) { commands.push(['copy', ...args]); },
      finish() { commands.push('finish'); return {}; },
    }),
    queue: {
      submit() { commands.push('submit'); completions.push(deferred()); },
      onSubmittedWorkDone() { commands.push('wait'); return completions.at(-1).promise; },
    },
  };
  const pass = {
    end() { commands.push('end'); },
    dispatchWorkgroups(...groups) { commands.push(['dispatch', ...groups]); dispatches.push(groups); },
    draw(...args) { commands.push(['draw', ...args]); },
    setPipeline(pipeline) { bound.push(pipeline.module); },
    setImmediates(offset, bytes) { assert.equal(offset, 0); immediates.push(bytes.slice().buffer); },
    setBindGroup(index, entries) {
      if (index === 0) groups.push(entries);
      if (index === 1) assert.equal(entries[0].resource.buffer, buffers.at(-1));
    },
  };
  return { device, buffers, completions, bound, sources, layouts, pass, renders, groups, immediates, loss, kernels, dispatches, commands };
}

const original = '// requires immediate_address_space;\n@compute @workgroup_size(1) fn cs() {}';
const descriptor = { profile: 'storage', pushBytes: 4, compute: { code: original, entryPoint: 'cs' } };

test('a late completion retires only its own storage, even across a reload', async () => {
  const { device, buffers, completions, bound, sources, layouts, pass } = fixture();
  const pipeline = await createDirectPipeline(device, descriptor);
  const push = new Uint32Array([0, 123, 0]).subarray(1, 2);
  const submit = () => pipeline.submit({ push }, (_, bind) => bind(pass));
  const first = submit();
  push[0] = 456;
  await assert.rejects(pipeline.reload({ compute: 'invalid' }), /incompatible/);
  const second = submit();
  const reload = pipeline.reload({ compute: 'next' });
  await assert.rejects(pipeline.reload({ compute: 'stale' }), /in progress/);
  await reload;
  const third = submit();
  assert.deepEqual(sources, [original, 'invalid', 'next']);
  assert.deepEqual(bound, [original, original, 'next']);
  assert.deepEqual(layouts.map(x => x.module), [original, original, original, original, 'next', 'next']);
  assert.deepEqual(buffers.map(b => new Uint32Array(b.data)[0]), [123, 456, 456]);
  assert(!buffers.some(b => b.destroyed));
  completions[2].finish();
  await third;
  assert(buffers[2].destroyed && !buffers[1].destroyed && !buffers[0].destroyed);
  completions[0].finish();
  completions[1].finish();
  await Promise.all([first, second]);
  assert(buffers.every(b => b.destroyed));
});

test('wrong profile, push size and incomplete recording fail without submission', async () => {
  const { device, buffers, completions } = fixture();
  await assert.rejects(createDirectPipeline(device, { ...descriptor, profile: 'immediate' }), RangeError);
  await assert.rejects(createDirectPipeline(device, { ...descriptor, profile: 'automatic' }), TypeError);
  const pipeline = await createDirectPipeline(device, descriptor);
  await assert.rejects(pipeline.submit({ push: new Uint8Array(8) }, () => {}), RangeError);
  await assert.rejects(pipeline.submit({ push: new Uint8Array(4) }, () => {}), /bind a pass/);
  await assert.rejects(pipeline.submit({ push: new Uint8Array(4) }, async () => {}), /synchronous/);
  assert.equal(completions.length, 0);
  assert.equal(buffers.length, 2);
  assert(buffers.every(b => b.destroyed));
});

const targets = [{ format: 'rgba8unorm' }];

function seal(pair) {
  const shape = ({ source, ...layout }) => JSON.stringify(layout);
  const wire = [pair.product, ...(pair.compute ? [shape(pair.compute)] : [shape(pair.vertex), shape(pair.fragment)])].join('\n');
  pair.interface = createHash('sha256').update(wire).digest('hex');
  return pair;
}

function pair(product = 'web') {
  const fields = [['image', 'Texture'], ['mask', 'Texture'], ['points', 'ReadBuffer'], ['count', 'u32'],
    ['scale', 'f32'], ['bias', 'i32'], ['filter', 'Sampler'], ['out', 'WriteBuffer'], ['total', 'AtomicBuffer'],
    ['unused', 'ReadBuffer']];
  return seal({ product,
    vertex: { entry: 'screen', fields: structuredClone(fields.slice(0, 4)), ports: [['out', 'position', 'f32', 4]],
      uses: [[0, 'fetch'], [1, 'fetch'], [2, 'read']], push_bytes: 16, source: 'vertex source' },
    fragment: { entry: 'paint', fields, ports: [['out', 'color', 'f32', 4]],
      uses: [[0, 'sample'], [2, 'read'], [6, 'sampler'], [7, 'write'], [8, 'atomic'], [8, 'read'], [8, 'write']], push_bytes: 40,
      source: 'fragment source' },
  });
}

function argumentsForPair() {
  return { mask: new GPUTextureView(), image: new GPUTextureView(), filter: new GPUSampler(), scale: 0.5,
    count: 0xffffffff, bias: -2, total: new GPUBuffer(), out: new GPUBuffer(), points: new GPUBuffer(), unused: new GPUBuffer() };
}

test('nonzero device limits alone do not enable WGSL immediates', async () => {
  const { device, sources, renders } = fixture();
  device.limits.maxImmediateSize = 64;
  features.clear();
  try {
    await assert.rejects(createDirectPipeline(device, { linked: pair('web-immediate'), targets }),
      { name: 'RangeError', message: /immediate_address_space.*--emit web\)/ });
    await assert.rejects(createDirectPipeline(device, { ...descriptor, profile: 'immediate' }),
      { name: 'RangeError', message: /immediate_address_space.*--emit wgsl\)/ });
    assert.deepEqual(sources, []);
    assert.deepEqual(renders, []);
    await createDirectPipeline(device, { linked: pair('web'), targets });
    assert.equal(renders[0].layout.immediateSize, undefined);
  } finally { features.add('immediate_address_space'); }
});

test('direct push errors distinguish the device limit from an invalid block size', async () => {
  const { device, sources, renders } = fixture();
  for (const limit of [undefined, 0, 36]) {
    device.limits.maxImmediateSize = limit;
    await assert.rejects(createDirectPipeline(device, { linked: pair('web-immediate'), targets }), {
      name: 'RangeError',
      message: new RegExp(`40 bytes.*maxImmediateSize is ${limit ?? 0}\\..*requiredLimits.*40.*--emit web`),
    });
  }
  for (const pushBytes of [-4, 1, 2.5, 132]) {
    await assert.rejects(createDirectPipeline(device, { ...descriptor, profile: 'immediate', pushBytes }),
      { name: 'RangeError', message: /multiple of 4 from 0 to 128 bytes/ });
  }
  assert.deepEqual(sources, []);
  assert.deepEqual(renders, []);
  device.limits.maxImmediateSize = 40;
  await createDirectPipeline(device, { linked: pair('web-immediate'), targets });
  assert.equal(renders[0].layout.immediateSize, 40);
});

test('linked profiles share named packing, exact stage visibility and unchanged source bytes', async () => {
  for (const product of ['web', 'web-immediate']) {
    const { device, renders, pass, groups, sources, buffers, immediates, completions } = fixture();
    const linked = pair(product);
    if (product === 'web-immediate') await assert.rejects(createDirectPipeline(device, { linked, targets }), RangeError);
    device.limits.maxImmediateSize = 40;
    const creating = createDirectPipeline(device, { linked, targets, primitive: { topology: 'triangle-strip' } });
    linked.fragment.fields.reverse();
    linked.vertex.source = 'changed during creation';
    const pipeline = await creating;
    assert.deepEqual(sources, ['vertex source', 'fragment source']);
    const { vertex, fragment, primitive, layout } = renders[0];
    assert.equal(vertex.entryPoint, 'screen');
    assert.equal(fragment.entryPoint, 'paint');
    assert.deepEqual(fragment.targets, targets);
    assert.equal(primitive.topology, 'triangle-strip');
    assert.deepEqual(layout.bindGroupLayouts[0], [
      { binding: 0, visibility: 3, texture: { sampleType: 'float' } },
      { binding: 1, visibility: 1, texture: { sampleType: 'unfilterable-float' } },
      { binding: 2, visibility: 3, buffer: { type: 'read-only-storage' } },
      { binding: 6, visibility: 2, sampler: { type: 'filtering' } },
      { binding: 7, visibility: 2, buffer: { type: 'storage' } },
      { binding: 8, visibility: 2, buffer: { type: 'storage' } },
    ]);
    const args = argumentsForPair();
    const done = pipeline.submit({ args }, (_, bind) => bind(pass));
    args.scale = 0.25;
    assert.deepEqual(groups[0].map(entry => entry.binding), [0, 1, 2, 6, 7, 8]);
    for (const [i, name] of ['image', 'mask', 'points', 'filter', 'out', 'total'].entries()) {
      const { resource } = groups[0][i];
      assert.equal(resource.buffer ?? resource, args[name]);
    }
    if (product === 'web') {
      assert.deepEqual(layout.bindGroupLayouts[1], [{ binding: 0, visibility: 3,
        buffer: { type: 'read-only-storage', minBindingSize: 40 } }]);
      assert.equal(immediates.length, 0);
    } else {
      assert.equal(layout.bindGroupLayouts.length, 1);
      assert.equal(layout.immediateSize, 40);
      assert.equal(buffers.length, 0);
    }
    assert.deepEqual([...new Uint32Array(buffers[0]?.data ?? immediates[0])],
      [0, 0, 0, 0xffffffff, 0x3f000000, 0xfffffffe, 0, 0, 0, 0]);
    completions[0].finish();
    await done;
  }
});

test('malformed interfaces and mixed contracts fail before compilation or recording', async () => {
  const { device, sources, buffers, completions } = fixture();
  const linked = pair();
  for (const key of ['compute', 'vertex', 'fragment', 'bindings', 'profile', 'pushBytes', 'layout']) {
    await assert.rejects(createDirectPipeline(device, { linked, targets, [key]: null }), TypeError);
  }
  for (const change of [
    p => p.vertex.fields.reverse(), p => p.vertex.fields[2][1] = 'Sampler',
    p => p.fragment.fields[5][0] = 'scale', p => p.fragment.fields[5][1] = 'f64',
    p => p.fragment.uses.push([5, 'read']), p => p.vertex.uses.push([6, 'sampler']),
    p => p.fragment.uses.push([2, 'write']), p => p.fragment.push_bytes = 36,
    p => p.vertex.ports[0][3] = 5, p => p.product = 'wgsl',
  ]) {
    const bad = pair();
    change(bad);
    await assert.rejects(createDirectPipeline(device, { linked: seal(bad), targets }), TypeError);
  }
  const stale = pair();
  stale.fragment.fields[5][0] = 'other';
  await assert.rejects(createDirectPipeline(device, { linked: stale, targets }), /digest/);
  assert.deepEqual(sources, []);
  const pipeline = await createDirectPipeline(device, { linked, targets });
  const raw = await createDirectPipeline(device, descriptor);
  const args = argumentsForPair();
  const never = () => assert.fail('invalid arguments reached recording');
  await assert.rejects(raw.submit({ args, push: new Uint32Array(1) }, never), TypeError);
  for (const input of [{}, { args, entries: [] }, { args, push: new Uint8Array(40) }, { args: {} }]) {
    await assert.rejects(pipeline.submit(input, never), TypeError);
  }
  for (const change of [
    { extra: 0 }, { scale: '1' }, { scale: NaN }, { scale: 1e99 }, { count: -1 }, { count: 0x100000000 },
    { bias: 0x80000000 }, { bias: -0x80000001 }, { count: 0.5 }, { bias: true }, { unused: null },
    { image: args.filter, filter: args.image }, { filter: args.mask }, { points: args.mask }, { out: { buffer: args.out } },
    { out: args.points }, { total: args.out }, { unused: args.out },
  ]) {
    await assert.rejects(pipeline.submit({ args: { ...args, ...change } }, never), TypeError);
  }
  assert.equal(buffers.length, 0);
  assert.equal(completions.length, 0);
});

test('same-class swaps, changed access, device errors and rejected compiles preserve the active pair', async () => {
  const { device, bound, pass, sources, completions } = fixture();
  const linked = pair();
  const pipeline = await createDirectPipeline(device, { linked, targets });
  const submit = () => pipeline.submit({ args: argumentsForPair() }, (_, bind) => bind(pass));
  const swap = ({ fields }) => { [fields[0], fields[1]] = [fields[1], fields[0]]; };
  const mismatched = pair();
  swap(mismatched.vertex);
  await assert.rejects(createDirectPipeline(device, { linked: seal(mismatched), targets }), /mismatched/);
  for (const update of [
    p => { swap(p.vertex); swap(p.fragment); }, p => p.vertex.entry = 'other', p => p.product = 'web-immediate',
    p => p.fragment.uses[0][1] = 'fetch', p => p.fragment.ports[0][1] = 'other',
  ]) {
    const next = pair();
    update(next);
    await assert.rejects(pipeline.reload(next), /incompatible linked/);
    await assert.rejects(pipeline.reload(seal(next)), /incompatible linked/);
  }
  await assert.rejects(pipeline.reload({ vertex: 'v', fragment: 'f' }), /incompatible linked/);
  assert.deepEqual(sources, ['vertex source', 'fragment source']);
  const replacement = pair();
  replacement.fragment.source = 'invalid';
  await assert.rejects(pipeline.reload(replacement), /incompatible pipeline/);
  replacement.fragment.source = 'revised';
  const pop = device.popErrorScope;
  device.popErrorScope = () => { pop(); return Promise.resolve(new Error('validation error')); };
  await assert.rejects(pipeline.reload(replacement), /validation error/);
  device.popErrorScope = pop;
  const first = submit();
  const reloading = pipeline.reload(replacement);
  replacement.fragment.source = 'later edit';
  const during = submit();
  await assert.rejects(pipeline.reload(replacement), /in progress/);
  await reloading;
  const last = submit();
  assert.deepEqual(bound, ['fragment source', 'fragment source', 'revised']);
  completions.forEach(c => c.finish());
  await Promise.all([first, during, last]);
});

test('only active and previous successful variants supply stages, scoped to one pipeline', async () => {
  for (const product of ['web', 'web-immediate']) {
    const { device, renders, sources } = fixture();
    device.limits.maxImmediateSize = 40;
    const linked = pair(product);
    const pipeline = await createDirectPipeline(device, { linked, targets });
    const edit = (vertex, fragment) => ({ ...linked,
      vertex: { ...linked.vertex, source: vertex }, fragment: { ...linked.fragment, source: fragment } });
    const a = edit('vertex source', 'fragment source');
    const b = edit('vertex source', 'blue');
    const c = edit('wide', 'blue');
    const d = edit('wide', 'fragment source');
    const restored = { status: 'restored', compiledStages: [] };
    const rebuilt = (...compiledStages) => ({ status: 'rebuilt', compiledStages });
    const scope = device.pushErrorScope;
    let validations = 0;
    device.pushErrorScope = type => { ++validations; scope(type); };
    assert.deepEqual(await pipeline.reload({ ...a, edition: 'new comment' }), { status: 'unchanged', compiledStages: [] });
    assert.equal(validations, 0);
    assert.deepEqual(await pipeline.reload(b), rebuilt('fragment'));
    b.fragment.source = 'mutated after success';
    await assert.rejects(pipeline.reload(edit('bad pair', 'invalid')), /incompatible pipeline/);
    assert.deepEqual(await pipeline.reload(a), restored);
    assert.deepEqual(await pipeline.reload(edit('vertex source', 'blue')), restored);
    assert.equal(validations, 2);
    assert.deepEqual(await pipeline.reload(c), rebuilt('vertex'));
    assert.deepEqual(await pipeline.reload(d), rebuilt('fragment'));
    assert.deepEqual(await pipeline.reload(edit('bad pair', 'blue')), rebuilt('vertex'));
    assert.deepEqual(await pipeline.reload(edit('bad pair', 'fragment source')), rebuilt());
    assert.deepEqual(sources, ['vertex source', 'fragment source', 'blue', 'bad pair', 'invalid',
      'wide', 'fragment source', 'bad pair']);
    assert.equal(renders.length, 7);
    assert.deepEqual([renders.at(-1).vertex.module, renders.at(-1).fragment.module], ['bad pair', 'fragment source']);
    await createDirectPipeline(device, { linked: a, targets });
    assert.equal(renders.length, 8);
    assert.equal(sources.length, 10);
  }
});

test('a cancelled compile cannot publish or evict, whatever the order and outcome of the next edit', async () => {
  for (const oldFirst of [true, false]) for (const staleFails of [true, false]) for (const newerFails of [true, false]) {
    const { device, kernels, bound, pass, completions, sources } = fixture();
    const pipeline = await createDirectPipeline(device, descriptor);
    const submit = async () => {
      const done = pipeline.submit({ push: new Uint32Array(1) }, (_, bind) => bind(pass));
      completions.at(-1).finish();
      await done;
      return bound.at(-1);
    };
    const controller = new AbortController();
    const compile = device.createComputePipelineAsync;
    const waits = [deferred(), deferred()];
    let i = 0;
    device.createComputePipelineAsync = plan => waits[i++].promise.then(() => compile(plan));
    const stale = pipeline.reload({ compute: staleFails ? 'invalid' : 'stale' }, { signal: controller.signal });
    const rejected = assert.rejects(stale, { name: 'AbortError' });
    controller.abort();
    await assert.rejects(pipeline.reload({ compute: 'pre-cancelled' }, { signal: controller.signal }), { name: 'AbortError' });
    const newer = pipeline.reload({ compute: newerFails ? 'invalid' : 'new' });
    const settled = newerFails ? assert.rejects(newer, /incompatible pipeline/) : newer;
    if (oldFirst) {
      waits[0].finish();
      await rejected;
      await assert.rejects(pipeline.reload({ compute: 'interleaved' }), /in progress/);
      assert.equal(await submit(), original);
    }
    waits[1].finish();
    await settled;
    const expected = newerFails ? original : 'new';
    assert.equal(await submit(), expected);
    waits[0].finish();
    await rejected;
    assert.equal(await submit(), expected);
    assert.equal((await pipeline.reload({ compute: original })).status, newerFails ? 'unchanged' : 'restored');
    assert.equal(await submit(), original);
    assert.equal(kernels.length, 3);
    assert.equal(sources.length, 3);
    device.createComputePipelineAsync = compile;
    assert.deepEqual(await pipeline.reload({ compute: 'stale' }), { status: 'rebuilt', compiledStages: ['compute'] });
    assert.equal(kernels.length, 4);
  }
});

test('aborting a restore leaves the previous variant available and a lost device rejects cached results', async () => {
  const { device, loss, kernels } = fixture();
  const pipeline = await createDirectPipeline(device, descriptor);
  const edit = { compute: 'next' };
  await pipeline.reload(edit);
  const controller = new AbortController();
  const undo = pipeline.reload({ compute: original }, { signal: controller.signal });
  controller.abort();
  await assert.rejects(undo, { name: 'AbortError' });
  assert.equal((await pipeline.reload(edit)).status, 'unchanged');
  const restore = pipeline.reload({ compute: original });
  loss.finish({ message: 'lost during undo' });
  await assert.rejects(restore, /lost during undo/);
  await assert.rejects(pipeline.reload(edit), /lost during undo/);
  assert.equal(kernels.length, 2);
});

test('device loss during reload rejects late success and retains storage until queue settlement', async () => {
  const { device, renders, buffers, loss, pass, completions } = fixture();
  const linked = pair();
  Object.assign(linked.vertex, { fields: [], uses: [], push_bytes: 0 });
  const pipeline = await createDirectPipeline(device, { linked: seal(linked), targets });
  assert.equal(renders[0].layout.bindGroupLayouts[1][0].visibility, GPUShaderStage.FRAGMENT);
  const submit = () => pipeline.submit({ args: argumentsForPair() }, (_, bind) => bind(pass));
  const pending = submit();
  const reload = pipeline.reload(linked);
  loss.finish({ message: 'reset' });
  await assert.rejects(reload, /device lost: reset/);
  await assert.rejects(submit(), /device lost: reset/);
  assert.equal(completions.length, 1);
  assert(!buffers[0].destroyed);
  completions[0].finish();
  await assert.rejects(pending, /device lost: reset/);
  assert(buffers[0].destroyed);
});

function kernel(stage = 'map', product = 'web') {
  const fields = [['input', 'ReadBuffer'], ['gain', 'f32'], ['output', 'WriteBuffer']];
  if (stage === 'map') fields.splice(2, 1, ['map_output', 'WriteBuffer'], ['map_count', 'u32']);
  return seal({ product, compute: { entry: 'scale', fields, ports: [['in', 'grid', 'u32', 3]],
    uses: [[0, 'read'], [2, 'write']], push_bytes: 4 * fields.length, stage,
    workgroup: stage === 'map' ? [64, 1, 1] : [8, 8, 2], source: 'compute source' } });
}

function mapped(linked) {
  linked.edition = 'e'.repeat(64);
  linked.inputs = [['main.hirsel', 'scene', 'a'.repeat(64)], ['math.hirsel', 'math', 'b'.repeat(64)]];
  const stage = linked.compute ?? linked.fragment;
  Object.assign(stage, {
    source: '🚲é bad;ok',
    frames: [[stage.entry, null, [0, 0, 7, 1, 1], null],
      [stage.entry + ' -> math.mix', 0, [1, 5, 14, 2, 1], [0, 31, 40, 4, 8]]],
    sites: [[0, 0, 9, 13, 1, 7, true], [1, 1, 20, 29, 3, 6, false]],
    origins: [[0, 6, 0], [7, 10, 1], [11, 13, 0]],
  });
  return linked;
}

function reports(device, getInfo) {
  const queried = [];
  device.createShaderModule = ({ label, code }) => ({
    code, getCompilationInfo() { queried.push(label); return getInfo(label); },
  });
  return queried;
}

const problem = { type: 'error', message: 'invalid expression', lineNum: 1, linePos: 5, offset: 4, length: 0 };

test('linked creation maps device errors by UTF-16 offsets and preserves native error and cause', async () => {
  const { device } = fixture();
  const cause = new Error('device detail'), failure = new Error('invalid pipeline', { cause });
  device.createRenderPipelineAsync = async () => { throw failure; };
  const queried = reports(device, async label => {
    if (label === 'screen') throw new Error('information unavailable');
    return { messages: [{ ...problem, type: 'warning' }, problem, { ...problem, offset: 3, length: 2 },
      { ...problem, offset: 2, length: 5 }, { ...problem, offset: 7 }, { ...problem, lineNum: 0 },
      { ...problem, linePos: 0 }, { ...problem, offset: 10 }, { ...problem, offset: 1 }, { ...problem, length: 30 }] };
  });
  const linked = mapped(pair());
  const creating = createDirectPipeline(device, { linked, targets });
  linked.inputs[1][0] = 'newer.hirsel';
  await assert.rejects(creating, error => {
    assert.equal(error, failure);
    assert.equal(error.cause, cause);
    const [main, overlap, generated, ...unmapped] = error.diagnostics;
    const scene = { path: 'main.hirsel', module: 'scene', sha256: 'a'.repeat(64) };
    const math = { path: 'math.hirsel', module: 'math', sha256: 'b'.repeat(64) };
    assert.deepEqual(main, { stage: 'fragment', entry: 'paint', edition: 'e'.repeat(64),
      message: 'invalid expression', lineNum: 1, linePos: 5, offset: 4, length: 0,
      site: { ...math, start: 20, end: 29, line: 3, column: 6, generated: false, calls: [
        { stack: 'paint -> math.mix', declaration: { ...math, start: 5, end: 14, line: 2, column: 1 },
          call: { ...scene, start: 31, end: 40, line: 4, column: 8 } },
        { stack: 'paint', declaration: { ...scene, start: 0, end: 7, line: 1, column: 1 }, call: null },
      ] } });
    assert.deepEqual(overlap.site, main.site);
    assert.equal(generated.site.generated, true);
    assert.equal(generated.site.start, 9);
    assert.deepEqual(unmapped.map(d => d.site), [null, null, null, null, null, null]);
    return true;
  });
  assert.deepEqual(queried, ['screen', 'paint']);
});

test('only freshly compiled stages report errors using the failed edit, even if its owner mutates it', async () => {
  for (const key of ['fragment', 'compute']) {
    const { device } = fixture();
    const queried = reports(device, async () => ({ messages: [problem] }));
    const linked = key === 'compute' ? kernel() : pair();
    const candidate = mapped(structuredClone(linked));
    linked.edition = 'c'.repeat(64);
    const pipeline = await createDirectPipeline(device, key === 'compute' ? { linked } : { linked, targets });
    assert.deepEqual(queried, []);
    const error = new Error('device validation failed');
    const pop = device.popErrorScope;
    device.popErrorScope = () => { pop(); return Promise.resolve(error); };
    const failed = pipeline.reload(candidate);
    device.popErrorScope = pop;
    candidate.edition = 'd'.repeat(64);
    candidate.inputs[1][0] = 'another.hirsel';
    candidate[key].origins.length = 0;
    candidate[key].frames[1][1] = 1;
    await assert.rejects(failed, e => e === error);
    const [diagnostic] = error.diagnostics;
    assert.equal(diagnostic.stage, key);
    assert.equal(diagnostic.edition, 'e'.repeat(64));
    assert.equal(diagnostic.site.path, 'math.hirsel');
    assert.equal(diagnostic.site.calls[0].call.line, 4);
    assert.deepEqual(await pipeline.reload(linked), { status: 'unchanged', compiledStages: [] });
    assert.deepEqual(queried, [linked[key].entry]);
  }
});

test('bad map rows and cycles never invent a location or hide a non-extensible device error', async () => {
  const { device } = fixture();
  const failure = Object.freeze(new Error('invalid kernel'));
  device.createComputePipelineAsync = async () => { throw failure; };
  const queried = reports(device, async () => ({ messages: [problem] }));
  await assert.rejects(createDirectPipeline(device, descriptor), e => e === failure);
  assert.deepEqual(queried, []);
  for (const corrupt of [
    p => delete p.inputs, p => p.inputs[1][2] = 'wrong', p => delete p.compute.sites,
    p => p.compute.origins[0][1] = 1, p => p.compute.origins[1][0] = 4, p => p.compute.origins[1][2] = 7,
    p => p.compute.sites[1][0] = -1, p => p.compute.sites[1][2] = 30, p => p.compute.sites[1][6] = 1,
    p => p.compute.frames[1][1] = 1, p => p.compute.frames[0][1] = 1, p => p.compute.frames[1][3] = null,
    p => p.compute.frames[0][0] = 'other', p => p.compute.frames[1][0] = 'other -> math.mix',
    p => { p.compute.frames[0][0] = 'other'; p.compute.frames[1][0] = 'other -> math.mix'; },
  ]) {
    const linked = mapped(kernel());
    corrupt(linked);
    await assert.rejects(createDirectPipeline(device, { linked }), e =>
      e.cause === failure && e.diagnostics[0].message === problem.message && e.diagnostics[0].site === null);
  }
});

test('abort and device loss take precedence over stale diagnostic queries', async () => {
  for (const when of ['before', 'during', 'lost']) {
    const { device, loss } = fixture();
    const started = deferred(), info = deferred(), controller = new AbortController();
    const queried = reports(device, () => { started.finish(); return info.promise; });
    const linked = kernel();
    const pipeline = await createDirectPipeline(device, { linked });
    const compile = device.createComputePipelineAsync, failure = new Error('obsolete kernel');
    device.createComputePipelineAsync = async () => { throw failure; };
    const stale = pipeline.reload(mapped(kernel()), { signal: controller.signal });
    const rejected = assert.rejects(stale, when === 'lost' ? /device lost: reset/ : { name: 'AbortError' });
    if (when !== 'before') await started.promise;
    if (when === 'lost') loss.finish({ message: 'reset' });
    else {
      controller.abort();
      device.createComputePipelineAsync = compile;
      linked.compute.source = 'next edit';
      assert.equal((await pipeline.reload(linked)).status, 'rebuilt');
    }
    info.finish({ messages: [problem] });
    await rejected;
    assert.equal(failure.diagnostics, undefined);
    assert.deepEqual(queried, when === 'before' ? [] : ['scale']);
    if (when !== 'lost') assert.equal((await pipeline.reload(linked)).status, 'unchanged');
  }
});

function sized(size) { return Object.assign(new GPUBuffer(), { size }); }

test('one encoder alternates buffers, runs linked and explicit consumers, draws and copies before waiting', async () => {
  for (const product of ['web', 'web-immediate']) {
    const { device, commands, groups, buffers, immediates, completions } = fixture();
    device.limits.maxImmediateSize = 64;
    const map = await createDirectPipeline(device, { linked: kernel('map', product) });
    const compute = await createDirectPipeline(device, { linked: kernel('compute', product) });
    const raw = await createDirectPipeline(device, descriptor);
    const post = await createDirectPipeline(device, { linked: pair(product), targets });
    const a = sized(260), b = sized(260), readback = sized(260);
    const args = { input: a, gain: 0.5, map_output: b, map_count: 65 };
    let stale;
    const done = submitDirect(device, (encoder, bind) => {
      const pass = encoder.beginComputePass();
      stale = () => bind(pass, map, { args });
      assert.equal(bind(pass, map, { args }), true);
      assert.equal(bind(pass, map, { args: { ...args, map_count: 0 } }), false);
      Object.assign(args, { input: b, gain: 4, map_output: a });
      assert.equal(bind(pass, map, { args }), true);
      assert.equal(bind(pass, compute, { args: { input: a, output: b, gain: 2 }, workgroups: [3, 4, 5] }), true);
      assert.equal(bind(pass, raw, { push: new Uint32Array([65]) }), true);
      pass.dispatchWorkgroups(65, 1, 1);
      pass.end();
      const render = encoder.beginRenderPass();
      assert.equal(bind(render, post, { args: { ...argumentsForPair(), points: b, count: 65 } }), true);
      render.draw(3);
      render.end();
      encoder.copyBufferToBuffer(b, 0, readback, 0, 260);
    });
    assert.throws(stale, /expired/);
    assert.deepEqual(commands, ['compute', ['dispatch', 2, 1, 1], ['dispatch', 2, 1, 1], ['dispatch', 3, 4, 5],
      ['dispatch', 65, 1, 1], 'end', 'render', ['draw', 3], 'end', ['copy', b, 0, readback, 0, 260], 'finish', 'submit', 'wait']);
    for (const [i, source, target] of [[0, a, b], [1, b, a], [2, a, b]]) {
      assert.equal(groups[i][0].resource.buffer, source);
      assert.equal(groups[i][1].resource.buffer, target);
    }
    assert.equal(groups[4][2].resource.buffer, b);
    const pushes = product === 'web' ? buffers.map(b => b.data) : immediates;
    assert.deepEqual(pushes.slice(0, 3).map(p => new Float32Array(p)[1]), [0.5, 4, 2]);
    assert.equal(buffers.length, product === 'web' ? 5 : 1);
    assert(buffers.every(b => !b.destroyed));
    completions[0].finish();
    await done;
    assert(buffers.every(b => b.destroyed));
  }
});

test('empty dispatches leave the shared encoder and its copies intact, single submissions skip recording', async () => {
  const { device, buffers, commands, bound, completions } = fixture();
  const map = await createDirectPipeline(device, { linked: kernel() });
  const compute = await createDirectPipeline(device, { linked: kernel('compute') });
  const input = sized(4), output = sized(4);
  const empty = { args: { input, gain: 1, map_output: output, map_count: 0 } };
  const zero = { args: { input, gain: 1, output }, workgroups: [1, 0, 1] };
  await map.submit(empty, () => assert.fail('empty map recorded'));
  await compute.dispatch(zero.args, zero.workgroups);
  await assert.rejects(submitDirect(device, () => {}), /bind a pass/);
  assert.deepEqual(commands, []);
  const only = submitDirect(device, (encoder, bind) => {
    const pass = encoder.beginComputePass();
    assert.equal(bind(pass, map, empty), false);
    pass.end();
  });
  const copied = submitDirect(device, (encoder, bind) => {
    const pass = encoder.beginComputePass();
    assert.equal(bind(pass, map, empty), false);
    assert.equal(bind(pass, compute, zero), false);
    pass.end();
    encoder.copyBufferToBuffer(input, 0, output, 0, 4);
  });
  assert.deepEqual(commands, ['compute', 'end', 'finish', 'submit', 'wait',
    'compute', 'end', ['copy', input, 0, output, 0, 4], 'finish', 'submit', 'wait']);
  assert.deepEqual(bound, []);
  assert.deepEqual(buffers, []);
  completions.forEach(c => c.finish());
  await Promise.all([only, copied]);
});

test('a later failure invalidates the entire recording, even when caught by the callback', async () => {
  const { device, buffers, completions, pass } = fixture();
  const map = await createDirectPipeline(device, { linked: kernel() });
  const foreign = await createDirectPipeline(fixture().device, { linked: kernel() });
  const args = { input: sized(4), gain: 1, map_output: sized(4), map_count: 1 };
  const resume = deferred();
  for (const [step, reason] of [
    [bind => bind(pass, {}, { args }), /expected a direct pipeline/],
    [bind => bind(pass, foreign, { args: { ...args, map_count: 0 } }), /different device/],
    [bind => bind(pass, map, { args: { ...args, map_output: args.input } }), /aliased/],
    [bind => assert.throws(() => bind(pass, map, { args: { ...args, map_count: 2 } }), /too small/), /too small/],
    [bind => bind({ ...pass, dispatchWorkgroups() { throw Error('dispatch failed'); } }, map, { args }), /dispatch failed/],
    [() => { throw Error('recording failed'); }, /recording failed/],
    [async bind => { await resume.promise; bind(pass, map, { args }); }, /synchronous/],
  ]) {
    let stale;
    const failed = submitDirect(device, (_, bind) => {
      stale = () => bind(pass, map, { args });
      bind(pass, map, { args });
      return step(bind);
    });
    assert.throws(stale, /expired/);
    await assert.rejects(failed, reason);
    assert.equal(completions.length, 0);
    assert(buffers.every(b => b.destroyed));
  }
  const allocated = buffers.length;
  resume.finish();
  await resume.promise;
  assert.equal(buffers.length, allocated);
});

test('validation, reload and device loss retire each batch only after its own queue settles', async () => {
  const { device, bound, buffers, completions, loss, pass } = fixture();
  const linked = kernel();
  const map = await createDirectPipeline(device, { linked });
  const args = { input: sized(4), gain: 1, map_output: sized(4), map_count: 1 };
  const submit = () => submitDirect(device, (_, bind) => {
    bind(pass, map, { args });
    bind(pass, map, { args });
  });
  const validation = deferred(), late = deferred(), pop = device.popErrorScope;
  device.popErrorScope = () => { pop(); return validation.promise; };
  const first = submit();
  device.popErrorScope = pop;
  linked.compute.source = 'updated';
  await map.reload(linked);
  const second = submit();
  device.popErrorScope = () => { pop(); return late.promise; };
  const third = submit();
  device.popErrorScope = pop;
  assert.deepEqual(bound, ['compute source', 'compute source', 'updated', 'updated', 'updated', 'updated']);
  validation.finish(new Error('late validation'));
  completions[2].finish();
  completions[1].finish();
  await second;
  assert.deepEqual(buffers.map(b => !!b.destroyed), [false, false, true, true, false, false]);
  completions[0].finish();
  await assert.rejects(first, /late validation/);
  late.finish(new Error('validation after completion'));
  await assert.rejects(third, /validation after completion/);
  const last = submit();
  loss.finish({ message: 'reset' });
  await loss.promise;
  await assert.rejects(submit(), /device lost: reset/);
  assert.equal(completions.length, 4);
  assert.deepEqual(buffers.map(b => !!b.destroyed), [true, true, true, true, true, true, false, false]);
  completions[3].finish();
  await assert.rejects(last, /device lost: reset/);
  assert(buffers.every(b => b.destroyed));
});

test('a linked map derives dispatch, writes only named words and checks capacity before recording', async () => {
  for (const product of ['web', 'web-immediate']) {
    const { device, buffers, groups, completions, immediates, kernels, dispatches } = fixture();
    device.limits.maxImmediateSize = 64;
    const pipeline = await createDirectPipeline(device, { linked: kernel('map', product) });
    assert.equal(kernels[0].compute.entryPoint, 'scale');
    assert.deepEqual(kernels[0].layout.bindGroupLayouts[0], [
      { binding: 0, visibility: 4, buffer: { type: 'read-only-storage' } },
      { binding: 2, visibility: 4, buffer: { type: 'storage' } },
    ]);
    if (product === 'web') assert.equal(kernels[0].layout.bindGroupLayouts[1][0].visibility, 4);
    for (const count of [0, 1, 63, 64, 65, 64 * 65535]) {
      const input = sized(count * 4);
      const args = { map_output: sized(count * 4), gain: 0.5, map_count: count, input };
      const before = completions.length;
      await assert.rejects(pipeline.dispatch({ ...args, map_output: input }), /aliased/);
      await assert.rejects(pipeline.dispatch(args, [1, 1, 1]), TypeError);
      await assert.rejects(pipeline.dispatch({ ...args, map_count: count + 1 }), /too small/);
      assert.equal(completions.length, before);
      const pending = pipeline.dispatch(args);
      if (!count) {
        await pending;
        assert.equal(completions.length, before);
        assert.equal(dispatches.length, 0);
        continue;
      }
      assert.equal(completions.length, before + 1);
      assert.deepEqual(dispatches.at(-1), [Math.ceil(count / 64), 1, 1]);
      assert.equal(groups.at(-1)[1].resource.buffer, args.map_output);
      assert.deepEqual([...new Uint32Array(buffers.at(-1)?.data ?? immediates.at(-1))],
        [0, 0x3f000000, 0, count]);
      completions.at(-1).finish();
      await pending;
    }
    const tooMany = 64 * 65535 + 1;
    await assert.rejects(pipeline.dispatch({ input: sized(4), gain: 1, map_output: sized(4 * tooMany),
      map_count: tooMany }), /workgroup count/);
    assert.equal(dispatches.length, 5);
  }
});

test('general compute dispatch requires all dimensions and captures the active pipeline once', async () => {
  const { device, completions, dispatches, bound, pass } = fixture();
  const linked = kernel('compute');
  const pipeline = await createDirectPipeline(device, { linked, label: 'work' });
  const args = { input: sized(4), gain: 1, output: sized(4) };
  await assert.rejects(pipeline.dispatch(args), TypeError);
  for (const groups of [[], [1], [1, 2, 3, 4], [1, 2, ,], [NaN, 1, 1], [2, -1, 1], [1, 2, 1.5], [1, 65536, 1]]) {
    await assert.rejects(pipeline.dispatch(args, groups), RangeError);
  }
  await pipeline.dispatch(args, [16, 0, 8]);
  assert.equal(dispatches.length, 0);
  const old = pipeline.submit({ args, workgroups: [2, 3, 4] }, (_, dispatch) => dispatch(pass));
  const next = structuredClone(linked);
  next.compute.source = 'new compute source';
  await pipeline.reload(next);
  const now = pipeline.dispatch(args, [65535, 1, 1]);
  assert.deepEqual(bound, ['compute source', 'new compute source']);
  assert.deepEqual(dispatches, [[2, 3, 4], [65535, 1, 1]]);
  completions[1].finish();
  completions[0].finish();
  await Promise.all([old, now]);
});

test('map ownership and dispatch shape cannot be overridden by a stale or malformed product', async () => {
  const { device, sources } = fixture();
  for (const change of [
    p => p.vertex = pair().vertex, p => p.compute.stage = 'vertex', p => p.compute.fields[2][0] = 'output',
    p => p.compute.fields[3][1] = 'i32', p => p.compute.uses.pop(), p => p.compute.fields[0][1] = 'AtomicBuffer',
    p => p.compute.workgroup = [1, 1, 2], p => p.compute.workgroup = [0, 1, 1],
    p => p.compute.workgroup = [1, 1], p => p.compute.workgroup = [1.5, 1, 1],
  ]) {
    const bad = kernel();
    change(bad);
    await assert.rejects(createDirectPipeline(device, { linked: seal(bad) }), TypeError);
  }
  for (const workgroup of [[257, 1, 1], [1, 257, 1], [1, 1, 65], [8, 8, 5]]) {
    const bad = kernel('compute');
    bad.compute.workgroup = workgroup;
    await assert.rejects(createDirectPipeline(device, { linked: seal(bad) }), RangeError);
  }
  await assert.rejects(createDirectPipeline(device, { linked: kernel(), targets }), TypeError);
  const bad = kernel();
  bad.compute.workgroup[0] = 32;
  await assert.rejects(createDirectPipeline(device, { linked: bad }), /digest/);
  assert.deepEqual(sources, []);
  const pipeline = await createDirectPipeline(device, { linked: kernel() });
  await assert.rejects(pipeline.reload(bad), /incompatible linked/);
  await assert.rejects(pipeline.reload(seal(bad)), /incompatible linked/);
  assert.equal(sources.length, 1);
});
