// Unit tests for WebGPU adapter fallbacks in web/hgfx_webgpu.js:
//   1. Adapters without `float32-filterable` route sampled R32_FLOAT textures
//      into unfilterable-float slots while preserving filterable sampling for
//      standard formats and full 8-slot filtering on capable adapters.
//   2. Adapters without WGSL or device support for immediates succeed at create()
//      and fall back to a dynamic read-only storage push buffer at @group(1)
//      @binding(0), rewriting `var<immediate>` and uploading push constants
//      per draw/dispatch without calling `setImmediates`.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import * as hgfx from '../../web/hgfx_webgpu.js';

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const DECODER_BYTES = fs.readFileSync(path.join(ROOT, 'web/hgfx_cmd.wasm'));

// Minimal WebGPU enum globals required by hgfx_webgpu.js in Node.
globalThis.GPUBufferUsage = {
  MAP_READ: 0x0001, MAP_WRITE: 0x0002, COPY_SRC: 0x0004, COPY_DST: 0x0008,
  INDEX: 0x0010, VERTEX: 0x0020, UNIFORM: 0x0040, STORAGE: 0x0080,
  INDIRECT: 0x0100, QUERY_RESOLVE: 0x0200,
};
globalThis.GPUTextureUsage = {
  COPY_SRC: 0x01, COPY_DST: 0x02, TEXTURE_BINDING: 0x04,
  STORAGE_BINDING: 0x08, RENDER_ATTACHMENT: 0x10,
};
globalThis.GPUShaderStage = { VERTEX: 1, FRAGMENT: 2, COMPUTE: 4 };
globalThis.GPUMapMode = { READ: 1, WRITE: 2 };

class Cmd {
  constructor() { this.b = []; }
  u16(v) { this.b.push(v & 255, (v >> 8) & 255); return this; }
  u32(v) { for (let i = 0; i < 4; i++) this.b.push((v >>> (8 * i)) & 255); return this; }
  u64(v) { return this.u32(v % 2 ** 32).u32(Math.floor(v / 2 ** 32)); }
  f32(v) { this.b.push(...new Uint8Array(new Float32Array([v]).buffer)); return this; }
  op(op, sz) { return this.u16(op).u16(sz); }
  bindCompute(id) { return this.op(4, 8).u32(id); }
  bindGraphics(id) { return this.op(10, 8).u32(id); }
  push(stages, off, bytes) {
    const padded = Math.ceil(bytes.length / 8) * 8;
    this.op(5, 8 + padded).u16(stages).u16(off | (bytes.length << 8));
    this.b.push(...bytes);
    for (let i = bytes.length; i < padded; i++) this.b.push(0);
    return this;
  }
  dispatch(x, y, z) { return this.op(6, 16).u32(x).u32(y).u32(z); }
  begin(color, flags, w, h) {
    this.op(8, 48).u32(color).u32(hgfx.TEX_ID_NONE).u32(hgfx.TEX_ID_NONE).u32(flags);
    [0, 0, 0, 1].forEach(c => this.f32(c));
    return this.f32(1).u16(w).u16(h).u32(0);
  }
  bindIndex(id, off = 0, type = 0) { return this.op(11, 24).u32(id).u64(off).u32(type).u32(0); }
  drawIndexed(count, inst = 1) { return this.op(12, 24).u32(count).u32(inst).u32(0).u32(0).u32(0); }
  end() { return this.op(15, 8).u32(0); }
  bytes() { return new Uint8Array(this.b); }
}

function makeMockGpu({ f32Filterable = false, maxImmediateSize, wgsl = true } = {}) {
  const log = {
    requestDeviceOpts: null,
    bindGroupLayouts: [],
    pipelineLayouts: [],
    shaderModules: [],
    bindGroups: [],
    buffers: [],
    writes: [],
    passCalls: [],
    submits: 0,
    copies: [],
  };
  const features = new Set(['indirect-first-instance']);
  if (f32Filterable) features.add('float32-filterable');
  const limits = {
    maxStorageBufferBindingSize: 128 << 20,
    maxBufferSize: 256 << 20,
    maxComputeWorkgroupsPerDimension: 65535,
    minStorageBufferOffsetAlignment: 256,
  };
  if (maxImmediateSize !== undefined) limits.maxImmediateSize = maxImmediateSize;

  const device = {
    features: new Set(),
    limits: {},
    lost: new Promise(() => {}),
    addEventListener() {},
    pushErrorScope() {},
    popErrorScope: async () => null,
    destroy() {},
    createBuffer(desc) {
      const buf = { ...desc, data: new Uint8Array(desc.size), destroy() {} };
      log.buffers.push(buf);
      return buf;
    },
    createTexture(desc) {
      const tex = { ...desc, destroy() {}, createView(v = {}) { return { texture: tex, format: desc.format, ...v }; } };
      return tex;
    },
    createSampler(desc) { return { ...desc }; },
    createBindGroupLayout(desc) {
      const l = { ...desc };
      log.bindGroupLayouts.push(l);
      return l;
    },
    createPipelineLayout(desc) {
      const l = { ...desc };
      log.pipelineLayouts.push(l);
      return l;
    },
    createBindGroup(desc) {
      const g = { ...desc };
      log.bindGroups.push(g);
      return g;
    },
    createShaderModule(desc) {
      log.shaderModules.push(desc);
      return { ...desc, getCompilationInfo: async () => ({ messages: [] }) };
    },
    createComputePipelineAsync: async desc => ({ kind: 'compute', ...desc }),
    createRenderPipelineAsync: async desc => ({ kind: 'render', ...desc }),
    createRenderPipeline: desc => ({ kind: 'render', ...desc }),
    createCommandEncoder() {
      const recPass = (kind) => ({
        setBindGroup(idx, group, dynOffsets) {
          log.passCalls.push({ kind, op: 'setBindGroup', idx, group, dynOffsets: dynOffsets ? [...dynOffsets] : null });
        },
        setPipeline(p) { log.passCalls.push({ kind, op: 'setPipeline', label: p.label }); },
        setImmediates(off, data, dataOff, size) {
          log.passCalls.push({ kind, op: 'setImmediates', off, size, bytes: [...data.subarray(dataOff, dataOff + size)] });
        },
        setIndexBuffer() {},
        setViewport() {},
        setScissorRect() {},
        dispatchWorkgroups(x, y, z) { log.passCalls.push({ kind, op: 'dispatch', x, y, z }); },
        drawIndexed(n) { log.passCalls.push({ kind, op: 'drawIndexed', n }); },
        end() { log.passCalls.push({ kind, op: 'end' }); },
      });
      return {
        beginComputePass: () => recPass('compute'),
        beginRenderPass: () => recPass('render'),
        copyBufferToBuffer() {},
        copyTextureToBuffer(src, dst, extent) { log.copies.push({ src, dst, extent }); },
        clearBuffer() {},
        finish: () => ({ finished: true }),
      };
    },
    queue: {
      writeBuffer(buf, off, data) {
        const bytes = data instanceof Uint8Array ? data : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        buf.data.set(bytes, off);
        log.writes.push({ label: buf.label, off, len: bytes.length, bytes: bytes.slice() });
      },
      writeTexture() {},
      submit() { log.submits++; },
      onSubmittedWorkDone: async () => {},
    },
  };

  const adapter = {
    features,
    limits,
    requestDevice: async (opts) => {
      log.requestDeviceOpts = opts;
      device.features = new Set(opts.requiredFeatures || []);
      device.limits = { ...limits, ...(opts.requiredLimits || {}) };
      if (!('maxImmediateSize' in (opts.requiredLimits || {}))) {
        device.limits.maxImmediateSize = maxImmediateSize > 0 ? maxImmediateSize : 0;
      }
      return device;
    },
  };

  Object.defineProperty(globalThis, 'navigator', {
    value: { gpu: {
      requestAdapter: async () => adapter,
      wgslLanguageFeatures: new Set(wgsl ? ['immediate_address_space'] : []),
    } },
    configurable: true,
  });
  return log;
}

const SAMPLE_LIBRARY = {
  manifest: {
    entries: {
      cull: { stage: 'compute', entry: 'cs_cull', file: 'cull.wgsl', push_bytes: 32, bindings: [0, 1, 13] },
      vs: { stage: 'vertex', entry: 'vs_main', file: 'vs.wgsl', push_bytes: 32, bindings: [0, 1] },
      fs: { stage: 'fragment', entry: 'fs_main', file: 'fs.wgsl', push_bytes: 32, bindings: [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12] },
      fs_no_s1: { stage: 'fragment', entry: 'fs_only_s0', file: 'fs_no_s1.wgsl', push_bytes: 0, bindings: [9, 11] },
    },
  },
  sources: {
    'cull.wgsl': [
      'diagnostic(off, derivative_uniformity);',
      'requires immediate_address_space;',
      'struct Push { a : u32, b : u32 };',
      'var<immediate> g_pc_0 : Push;',
      '@compute @workgroup_size(1) fn cs_cull() {}',
    ].join('\n'),
    'vs.wgsl': [
      'diagnostic(off, derivative_uniformity);',
      'requires immediate_address_space;',
      'struct Push { a : u32, b : u32 };',
      'var<immediate> g_pc_0 : Push;',
      '@vertex fn vs_main() -> @builtin(position) vec4<f32> { return vec4<f32>(0.0); }',
    ].join('\n'),
    'fs.wgsl': [
      'diagnostic(off, derivative_uniformity);',
      'requires immediate_address_space;',
      'struct Push { a : u32, b : u32 };',
      'var<immediate> g_pc_0 : Push;',
      '@binding(2) @group(0) var<storage, read> hgfx_tex_slot_0 : array<u32>;',
      '@binding(3) @group(0) var hgfx_t0_0 : texture_2d<f32>;',
      '@binding(9) @group(0) var hgfx_t6_0 : texture_2d<f32>;',
      '@binding(10) @group(0) var hgfx_t7_0 : texture_2d<f32>;',
      '@binding(11) @group(0) var hgfx_s0_0 : sampler;',
      '@binding(12) @group(0) var hgfx_s1_0 : sampler;',
      '@fragment fn fs_main() -> @location(0) vec4<f32> {',
      '  let a = textureSample((hgfx_t0_0), (hgfx_s0_0), vec2<f32>(0.5));',
      '  let b = textureSampleLevel((hgfx_t6_0), (hgfx_s0_0), vec2<f32>(0.5), 0.0);',
      '  let c = textureSample((hgfx_t7_0), (hgfx_s0_0), vec2<f32>(0.5));',
      '  let d = textureLoad((hgfx_t6_0), vec2<i32>(0, 0), 0);',
      '  return a + b + c + d;',
      '}',
    ].join('\n'),
    'fs_no_s1.wgsl': [
      'diagnostic(off, derivative_uniformity);',
      '@binding(9) @group(0) var hgfx_t6_0 : texture_2d<f32>;',
      '@binding(11) @group(0) var hgfx_s0_0 : sampler;',
      '@fragment fn fs_only_s0() -> @location(0) vec4<f32> {',
      '  return textureSample((hgfx_t6_0), (hgfx_s0_0), vec2<f32>(0.5, 0.5));',
      '}',
    ].join('\n'),
  },
};

async function testFallbackAdapter(maxImmediateSize, wgsl) {
  const log = makeMockGpu({ f32Filterable: false, maxImmediateSize, wgsl });
  const ctx = await hgfx.create({ width: 16, height: 16, flags: hgfx.FLAG_HEADLESS, decoder: DECODER_BYTES });

  // Device creation omitted maxImmediateSize and float32-filterable cleanly.
  assert.equal('maxImmediateSize' in log.requestDeviceOpts.requiredLimits, false);
  assert.deepEqual(log.requestDeviceOpts.requiredFeatures, ['indirect-first-instance']);
  assert.equal(ctx.f32Filterable, false);
  assert.equal(ctx.useImmediates, false);

  // Bind group layouts: slots 0..5 float, slots 6..7 unfilterable-float, s0 filtering, s1 non-filtering, plus push layout.
  const gfxBgl = log.bindGroupLayouts.find(l => l.label === 'hgfx_heap_graphics');
  const texEntries = gfxBgl.entries.filter(e => e.binding >= 3 && e.binding <= 10);
  assert.deepEqual(
    texEntries.map(e => e.texture.sampleType),
    ['float', 'float', 'float', 'float', 'float', 'float', 'unfilterable-float', 'unfilterable-float'],
  );
  assert.equal(gfxBgl.entries.find(e => e.binding === 11).sampler.type, 'filtering');
  assert.equal(gfxBgl.entries.find(e => e.binding === 12).sampler.type, 'non-filtering');
  const pushBgl = log.bindGroupLayouts.find(l => l.label === 'hgfx_push_buffer');
  assert.ok(pushBgl);
  assert.equal(pushBgl.entries[0].buffer.type, 'read-only-storage');
  assert.equal(pushBgl.entries[0].buffer.hasDynamicOffset, true);

  // Shader patching rewrites var<immediate> and unfilterable slot filtering without touching textureLoad.
  assert.equal(await ctx.loadShaderLibrary(SAMPLE_LIBRARY), hgfx.OK, ctx.lastError);
  const fsMod = log.shaderModules.find(m => m.label === 'fs');
  assert.equal(fsMod.code.includes('requires immediate_address_space'), false);
  assert.equal(fsMod.code.includes('var<immediate>'), false);
  assert.ok(fsMod.code.includes('@group(1) @binding(0) var<storage, read> g_pc_0 : Push;'));
  assert.ok(fsMod.code.includes('textureSample((hgfx_t0_0), (hgfx_s0_0)'));
  assert.ok(fsMod.code.includes('textureSampleLevel((hgfx_t6_0), (hgfx_s1_0)'));
  assert.ok(fsMod.code.includes('textureSample((hgfx_t7_0), (hgfx_s1_0)'));
  assert.ok(fsMod.code.includes('textureLoad((hgfx_t6_0)'));

  const fsNoS1Mod = log.shaderModules.find(m => m.label === 'fs_no_s1');
  assert.equal(fsNoS1Mod.code.includes('textureSample'), false);
  assert.ok(fsNoS1Mod.code.includes('vec4<f32>(0.0)'));

  // R32_FLOAT sampled textures land in unfilterable slots 6..7; filterable formats land in 0..5.
  const tFilter0 = ctx.createTexture([8, 8, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_SAMPLED, 1]);
  const tShadow0 = ctx.createTexture([16, 16, 1, 1, hgfx.FORMAT_R32_FLOAT, hgfx.TEX_RT | hgfx.TEX_SAMPLED, 1]);
  const tFilter1 = ctx.createTexture([8, 8, 1, 1, hgfx.FORMAT_R8_UNORM, hgfx.TEX_SAMPLED, 1]);
  const tShadow1 = ctx.createTexture([16, 16, 1, 1, hgfx.FORMAT_R32_FLOAT, hgfx.TEX_SAMPLED, 1]);
  const tShadow2 = ctx.createTexture([16, 16, 1, 1, hgfx.FORMAT_R32_FLOAT, hgfx.TEX_SAMPLED, 1]);
  assert.equal(tFilter0.sampledSlot, 0);
  assert.equal(tShadow0.sampledSlot, 6);
  assert.equal(tFilter1.sampledSlot, 1);
  assert.equal(tShadow1.sampledSlot, 7);
  assert.equal(tShadow2, null);
  assert.match(ctx.lastError, /unfilterable sampled texture slots/);
  tShadow0.destroy();
  const tShadowReused = ctx.createTexture([16, 16, 1, 1, hgfx.FORMAT_R32_FLOAT, hgfx.TEX_RT | hgfx.TEX_SAMPLED, 1]);
  assert.equal(tShadowReused.sampledSlot, 6);

  // Pipelines omit immediateSize and attach pushLayout (and support up to 128 B push constants).
  const cpso = await ctx.createComputePipeline('cs_cull', [], 96);
  const gpso = await ctx.createGraphicsPipeline('vs_main', 'fs_main', [0, hgfx.FORMAT_RGBA8_UNORM, 0, 1, 0, 32]);
  assert.ok(cpso && gpso);
  for (const [mode, source] of [[0, 'src-alpha'], [hgfx.PSO_PREMULTIPLIED_ALPHA, 'one']]) {
    const pipe = await ctx.createGraphicsPipeline('vs_main', 'fs_main',
      [0, hgfx.FORMAT_RGBA8_UNORM, 0, 1, hgfx.PSO_BLEND_ENABLE | mode, 32]);
    assert.ok(pipe, ctx.lastError);
    const blend = pipe.descriptor(pipe.baseKey).fragment.targets[0].blend;
    assert.equal(blend.color.srcFactor, source);
    assert.equal(blend.color.dstFactor, 'one-minus-src-alpha');
    assert.equal(blend.alpha.srcFactor, 'one');
    pipe.destroy();
  }
  for (const pl of log.pipelineLayouts) {
    assert.equal('immediateSize' in pl, false);
    assert.equal(pl.bindGroupLayouts.length, 2);
    assert.equal(pl.bindGroupLayouts[1], pushBgl);
  }

  // Push constants route through dynamic group 1 bind group offsets, never setImmediates.
  const rt = ctx.createTexture([16, 16, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_RT, 1]);
  const ib = ctx.createBuffer(64, hgfx.USAGE_INDEX | hgfx.USAGE_HOST_RING);
  const p1 = new Uint8Array(new Uint32Array([0x11223344, 0x55667788]).buffer);
  const p2 = new Uint8Array(new Uint32Array([0xAABBCCDD, 0x12345678]).buffer);
  const CLEAR_STORE = 2 | (1 << 2) | (1 << 8);
  const cmd = new Cmd()
    .bindCompute(cpso.id)
    .push(4, 0, p1)
    .dispatch(1, 1, 1)
    .push(4, 0, p2)
    .dispatch(1, 1, 1)
    .begin(rt.id, CLEAR_STORE, 16, 16)
    .bindGraphics(gpso.id)
    .bindIndex(ib.id)
    .drawIndexed(3)
    .end()
    .bytes();

  assert.equal(await ctx.frameBegin(null), hgfx.OK);
  assert.equal(ctx.frameEncode(cmd), hgfx.OK, ctx.lastError);
  assert.equal(ctx.latchAndSubmit(null, 0, null), hgfx.OK, ctx.lastError);

  assert.equal(log.passCalls.some(c => c.op === 'setImmediates'), false);
  const dynBinds = log.passCalls.filter(c => c.op === 'setBindGroup' && c.idx === 1);
  assert.equal(dynBinds.length, 3); // 2 compute dispatches + 1 render draw
  assert.deepEqual(dynBinds.map(c => c.dynOffsets), [[0], [256], [512]]);

  const slabBuf = log.buffers.find(b => b.label === 'hgfx_push_slab');
  assert.ok(slabBuf);
  const slabWords = new Uint32Array(slabBuf.data.buffer);
  assert.equal(slabWords[0], 0x11223344);
  assert.equal(slabWords[1], 0x55667788);
  assert.equal(slabWords[256 / 4], 0xAABBCCDD);
  assert.equal(slabWords[256 / 4 + 1], 0x12345678);
  assert.equal(slabWords[512 / 4], 0xAABBCCDD);

  const depth = ctx.createTexture([64, 3, 1, 1, hgfx.FORMAT_D32_FLOAT, hgfx.TEX_DEPTH | hgfx.TEX_TRANSFER_SRC, 1]);
  const download = ctx.createBuffer(768, hgfx.USAGE_READBACK);
  const copy = w => new Cmd().op(17, 32).u32(depth.id).u32(download.id).u32(0).u64(0).u32(w).u32(3).bytes();
  assert.equal(await ctx.frameBegin(null), hgfx.OK);
  assert.equal(ctx.frameEncode(copy(63)), hgfx.ERR_INVALID_CMD);
  assert.match(ctx.lastError, /depth copies/);
  assert.equal(ctx.frameEncode(copy(64)), hgfx.OK, ctx.lastError);
  assert.equal(ctx.latchAndSubmit(null, 0, null), hgfx.OK, ctx.lastError);
  assert.equal(log.copies.length, 1);
  assert.equal(log.copies[0].src.aspect, 'depth-only');
  assert.equal(log.copies[0].dst.bytesPerRow, 256);
  assert.deepEqual(log.copies[0].extent, [64, 3]);

  // A refused frameEncode does not overwrite/flush push slab data.
  const writesBefore = log.writes.filter(w => w.label === 'hgfx_push_slab').length;
  assert.equal(await ctx.frameBegin(null), hgfx.OK);
  assert.equal(ctx.frameEncode(new Uint8Array(4)), hgfx.ERR_INVALID_CMD);
  assert.equal(log.writes.filter(w => w.label === 'hgfx_push_slab').length, writesBefore);

  ctx.destroy();
}

async function testCapableAdapterUnchanged() {
  const log = makeMockGpu({ f32Filterable: true, maxImmediateSize: 64 });
  const ctx = await hgfx.create({ width: 16, height: 16, flags: hgfx.FLAG_HEADLESS, decoder: DECODER_BYTES });
  assert.equal(ctx.f32Filterable, true);
  assert.equal(ctx.useImmediates, true);
  assert.equal(log.requestDeviceOpts.requiredLimits.maxImmediateSize, 64);
  assert.deepEqual(log.requestDeviceOpts.requiredFeatures, ['indirect-first-instance', 'float32-filterable']);

  const gfxBgl = log.bindGroupLayouts.find(l => l.label === 'hgfx_heap_graphics');
  const texEntries = gfxBgl.entries.filter(e => e.binding >= 3 && e.binding <= 10);
  assert.deepEqual(texEntries.map(e => e.texture.sampleType), Array(8).fill('float'));
  assert.equal(log.bindGroupLayouts.some(l => l.label === 'hgfx_push_buffer'), false);

  assert.equal(await ctx.loadShaderLibrary(SAMPLE_LIBRARY), hgfx.OK, ctx.lastError);
  const fsMod = log.shaderModules.find(m => m.label === 'fs');
  assert.equal(fsMod.code, SAMPLE_LIBRARY.sources['fs.wgsl']);

  const tShadow = ctx.createTexture([16, 16, 1, 1, hgfx.FORMAT_R32_FLOAT, hgfx.TEX_RT | hgfx.TEX_SAMPLED, 1]);
  assert.equal(tShadow.sampledSlot, 0);

  const cpso = await ctx.createComputePipeline('cs_cull', [], 32);
  assert.ok(cpso);
  assert.equal(log.pipelineLayouts[0].immediateSize, 32);

  const p1 = new Uint8Array(new Uint32Array([42, 99]).buffer);
  const cmd = new Cmd().bindCompute(cpso.id).push(4, 0, p1).dispatch(1, 1, 1).bytes();
  assert.equal(await ctx.frameBegin(null), hgfx.OK);
  assert.equal(ctx.frameEncode(cmd), hgfx.OK, ctx.lastError);
  assert.equal(ctx.latchAndSubmit(null, 0, null), hgfx.OK, ctx.lastError);
  assert.equal(log.passCalls.filter(c => c.op === 'setImmediates').length, 1);

  ctx.destroy();
}

await testFallbackAdapter(0);
await testFallbackAdapter(undefined);
await testFallbackAdapter(64, false);
await testCapableAdapterUnchanged();
console.log('test_webgpu_fallbacks: ok (maxImmediateSize=0, undefined, 64 with and without WGSL, float32-filterable absent & present)');
