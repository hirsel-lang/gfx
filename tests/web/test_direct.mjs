import assert from 'node:assert/strict';
import test from 'node:test';
import { createDirectPipeline } from '../../web/hgfx_webgpu.js';

globalThis.GPUShaderStage = { COMPUTE: 4 };
globalThis.GPUBufferUsage = { STORAGE: 128 };

function deferred() {
  let finish;
  const promise = new Promise(resolve => { finish = resolve; });
  return { promise, finish };
}

function fixture() {
  const buffers = [], completions = [], bound = [], sources = [], layouts = [];
  let depth = 0;
  const device = {
    limits: { maxImmediateSize: 0 },
    pushErrorScope(type) { assert.equal(type, 'validation'); assert.equal(++depth, 1); },
    popErrorScope() { assert.equal(--depth, 0); return Promise.resolve(null); },
    createBindGroupLayout: ({ entries }) => entries,
    createPipelineLayout: layout => layout,
    createShaderModule({ code }) { sources.push(code); return code; },
    async createComputePipelineAsync({ compute: { module } }) {
      if (module === 'invalid') throw new Error('incompatible pipeline');
      return { module, getBindGroupLayout: index => ({ index, module }) };
    },
    createBuffer({ size, mappedAtCreation }) {
      assert(mappedAtCreation);
      const data = new ArrayBuffer(size);
      const buffer = { data, getMappedRange: () => data, unmap() {}, destroy() { this.destroyed = true; } };
      buffers.push(buffer);
      return buffer;
    },
    createBindGroup({ layout, entries }) { layouts.push(layout); return entries; },
    createCommandEncoder: () => ({ finish() { return {}; } }),
    queue: {
      submit() { completions.push(deferred()); },
      onSubmittedWorkDone() { return completions.at(-1).promise; },
    },
  };
  const pass = {
    setPipeline(pipeline) { bound.push(pipeline.module); },
    setBindGroup(index, entries) {
      if (index === 1) assert.equal(entries[0].resource.buffer, buffers.at(-1));
    },
  };
  return { device, buffers, completions, bound, sources, layouts, pass };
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
