// hirsel.ai/gfx WebGPU backend: the hgfx_* resource model and command stream
// (c/hgfx.h, c/hgfx_cmd.h) executed with WebGPU. docs/webgpu.md describes the
// contract; this file follows c/hgfx_vulkan.c call for call.
//
// Calls that block natively return promises here: create, the two pipeline
// creators, frameBegin, waitIdle and download, plus loadShaderLibrary, which
// has no native counterpart. tryFrameBegin never waits.
// Everything else returns the native status code, or a handle / null.
// `ctx.lastError` names the reason for the most recent refusal.
//
// Command bytes are decoded by web/hgfx_cmd.wasm, which is c/hgfx_cmd.c built
// for wasm32 (web/build_wasm.sh), so packet validation is the native code.

export const OK = 0, STATUS_OCCLUDED = 1, STATUS_RESIZED = 2, STATUS_BUSY = 3, STATUS_RECREATE = 4,
  STATUS_NO_TEXT = 5;
export const ERR_DEVICE_LOST = -1, ERR_PSO_CACHE_MISS = -2, ERR_INVALID_CMD = -3, ERR_OOM = -4,
  ERR_INVALID_ARG = -5, ERR_UNSUPPORTED = -6, ERR_NO_FOCUS = -7, ERR_TIMEOUT = -8,
  ERR_EVENT_OVERFLOW = -9;
export const FLAG_HDR = 2, FLAG_VALIDATION = 4, FLAG_FAIL_ON_PSO_MISS = 8, FLAG_HEADLESS = 16;
export const BACKEND_WEBGPU = 3;
export const CAP_PRESENT_TIMING = 1, CAP_PIPELINE_LIBRARY = 2, CAP_DRAW_INDIRECT_COUNT = 4,
  CAP_UNIFIED_MEMORY = 8, CAP_ALPHA_TO_COVERAGE = 16, CAP_MSAA_4X = 32, CAP_HEADLESS = 64;
export const USAGE_STORAGE = 1, USAGE_INDEX = 2, USAGE_INDIRECT = 4, USAGE_HOST_RING = 8,
  USAGE_DEVICE_ONLY = 16, USAGE_UNIFORM = 32, USAGE_READBACK = 64;
export const FORMAT_RGBA8_UNORM = 1, FORMAT_RGBA8_SRGB = 2, FORMAT_BGRA8_UNORM = 3, FORMAT_BGRA8_SRGB = 4,
  FORMAT_R32_FLOAT = 5, FORMAT_D32_FLOAT = 6, FORMAT_R8_UNORM = 7, FORMAT_RGBA16_FLOAT = 8;
export const TEX_SAMPLED = 1, TEX_STORAGE = 2, TEX_RT = 4, TEX_DEPTH = 8, TEX_MEMORYLESS = 16,
  TEX_TRANSFER_SRC = 32, TEX_MSAA_4X = 64;
export const PSO_BLEND_ENABLE = 1, PSO_DEPTH_TEST = 2, PSO_DEPTH_WRITE = 4, PSO_ALPHA_TO_COVERAGE = 8,
  PSO_REVERSE_Z = 16, PSO_CULL_BACK = 32, PSO_CULL_FRONT = 64, PSO_DEPTH_BIAS = 256, PSO_PREMULTIPLIED_ALPHA = 512;
export const TEX_ID_SWAPCHAIN = 0xFFFFFFFF, TEX_ID_NONE = 0xFFFFFFFE;
export const PRESENT_LOW_LATENCY_PACED = 0, PRESENT_IMMEDIATE_TEAR = 1, PRESENT_FIFO_VSYNC = 2;
export const EVENT_NONE = 0, EVENT_CLOSE = 1, EVENT_RESIZE = 2, EVENT_KEY_DOWN = 3, EVENT_KEY_UP = 4,
  EVENT_TEXT_CHAR = 5, EVENT_MOUSE_BUTTON = 6, EVENT_MOUSE_POS = 7, EVENT_FOCUS = 8;
export const POINTER_MOTION = 1, POINTER_BUTTON = 2, POINTER_EPOCH = 3;
export const POINTER_FOCUSED = 1, POINTER_CAPTURED = 2, POINTER_RAW = 4;
export const POINTER_CLOCK_WAYLAND_RELATIVE = 8, POINTER_CLOCK_WAYLAND_BUTTON = 16, POINTER_CLOCK_BROWSER = 24;
export const POINTER_SAMPLE_BYTES = 48, INPUT_EVENT_BYTES = 16;

const MAX_BUFFERS = 4096, MAX_TEXTURES = 4096, MAX_PIPELINES = 256, FRAMES_IN_FLIGHT = 2;
const SAMPLED_SLOTS = 8; // docs/webgpu.md#bindings
const UNFILTERABLE_SLOTS = 2; // slots 6..7 use unfilterable-float when float32-filterable is absent
const FILTERABLE_SLOTS = SAMPLED_SLOTS - UNFILTERABLE_SLOTS;
const MAX_PUSH_BYTES = 128; // native HGFX_MAX_PUSH_CONST_BYTES
const PUSH_SLAB_ENTRIES = 256;
const ATOMIC_TAG = 0x80000000;
const ALLOC_ALIGN = 256;
const REFRESH_NS = 16666667;
const PSO_KNOWN = PSO_BLEND_ENABLE | PSO_DEPTH_TEST | PSO_DEPTH_WRITE | PSO_ALPHA_TO_COVERAGE |
  PSO_REVERSE_Z | PSO_CULL_BACK | PSO_CULL_FRONT | PSO_DEPTH_BIAS | PSO_PREMULTIPLIED_ALPHA;
const USAGE_KNOWN = 0x7F, TEX_KNOWN = 0x7F;

const FORMATS = [null, 'rgba8unorm', 'rgba8unorm-srgb', 'bgra8unorm', 'bgra8unorm-srgb', 'r32float',
  'depth32float', 'r8unorm', 'rgba16float'];
const TEXEL_BYTES = [0, 4, 4, 4, 4, 4, 0, 1, 8];

const align = (v, a) => Math.ceil(v / a) * a;
const mipExtent = (e, mip) => Math.max(1, mip < 32 ? e >>> mip : 0);

// First-fit allocator over [0, size) in ALLOC_ALIGN units.
class RangeAllocator {
  constructor(size) { this.free = [[0, size]]; }
  alloc(size) {
    const n = align(size, ALLOC_ALIGN);
    for (let i = 0; i < this.free.length; i++) {
      const [off, len] = this.free[i];
      if (len < n) continue;
      if (len === n) this.free.splice(i, 1); else this.free[i] = [off + n, len - n];
      return off;
    }
    return -1;
  }
  release(off, size) {
    const n = align(size, ALLOC_ALIGN);
    let i = 0;
    while (i < this.free.length && this.free[i][0] < off) i++;
    this.free.splice(i, 0, [off, n]);
    if (i + 1 < this.free.length && off + n === this.free[i + 1][0]) {
      this.free[i][1] += this.free[i + 1][1];
      this.free.splice(i + 1, 1);
    }
    if (i > 0 && this.free[i - 1][0] + this.free[i - 1][1] === off) {
      this.free[i - 1][1] += this.free[i][1];
      this.free.splice(i, 1);
    }
  }
}

function slotAlloc(table, next, max, requested) {
  if (requested > 0 && requested < max && !table[requested]) return requested;
  for (let i = 0; i < max - 1; i++) {
    const s = 1 + ((next - 1 + i) % (max - 1));
    if (!table[s]) return s;
  }
  return 0;
}

function findGroup0BindingVar(code, binding) {
  const re = new RegExp(
    `(?:@binding\\(\\s*${binding}\\s*\\)\\s*@group\\(\\s*0\\s*\\)|@group\\(\\s*0\\s*\\)\\s*@binding\\(\\s*${binding}\\s*\\))\\s+var\\s+(\\w+)\\s*:`,
  );
  const m = code.match(re);
  return m ? m[1] : null;
}

function replaceUnfilterableSamples(code, texName, s0Name, s1Name) {
  if (s1Name) {
    const re = new RegExp(
      `(textureSample(?:Level)?\\s*\\(\\s*\\(?\\b${texName}\\b\\)?\\s*,\\s*\\(?)\\b${s0Name}\\b`,
      'g',
    );
    return code.replace(re, `$1${s1Name}`);
  }
  const callRe = new RegExp(
    `\\btextureSample(?:Level)?\\s*\\(\\s*\\(?\\b${texName}\\b\\)?\\s*,\\s*\\(?\\b${s0Name}\\b\\)?\\s*,`,
    'g',
  );
  let out = '', pos = 0, m;
  while ((m = callRe.exec(code)) !== null) {
    const open = code.indexOf('(', m.index);
    let depth = 0, end = open;
    for (; end < code.length; end++) {
      if (code[end] === '(') depth++;
      else if (code[end] === ')' && --depth === 0) { end++; break; }
    }
    out += code.slice(pos, m.index) + 'vec4<f32>(0.0)';
    pos = end;
    callRe.lastIndex = end;
  }
  return out + code.slice(pos);
}

// Specializes compiled WGSL for adapters lacking immediate data or
// float32-filterable without requiring a separate shader build.
function patchWgsl(code, useImmediates, f32Filterable) {
  let out = code;
  if (!useImmediates) {
    out = out.replace(/^\s*requires\s+immediate_address_space\s*;\s*\r?\n?/gm, '');
    out = out.replace(/\bvar\s*<\s*immediate\s*>/g, '@group(1) @binding(0) var<storage, read>');
  }
  if (!f32Filterable) {
    const s0 = findGroup0BindingVar(out, 11);
    if (s0) {
      const s1 = findGroup0BindingVar(out, 12);
      for (let slot = FILTERABLE_SLOTS; slot < SAMPLED_SLOTS; slot++) {
        const tn = findGroup0BindingVar(out, 3 + slot);
        if (tn) out = replaceUnfilterableSamples(out, tn, s0, s1);
      }
    }
  }
  return out;
}

function supportsImmediateWGSL() {
  return globalThis.navigator?.gpu?.wgslLanguageFeatures?.has('immediate_address_space');
}

function immediateLimit(limits) {
  return supportsImmediateWGSL() && limits.maxImmediateSize > 0 ? limits.maxImmediateSize : 0;
}

const directLoss = new WeakMap();

// Pop before the first await so concurrent calls on the device cannot cross scopes.
async function validateDirect(device, record) {
  if (!directLoss.has(device)) {
    directLoss.set(device, null);
    device.lost.then(info => directLoss.set(device, new Error(`WebGPU device lost: ${info.message || info.reason}`)));
  }
  if (directLoss.get(device)) throw directLoss.get(device);
  device.pushErrorScope('validation');
  let operation;
  try { operation = record(); }
  catch (error) { operation = Promise.reject(error); }
  const [work, scope] = await Promise.allSettled([operation, device.popErrorScope()]);
  if (scope.status === 'rejected') throw scope.reason;
  if (scope.value) throw scope.value;
  if (work.status === 'rejected') throw work.reason;
  if (directLoss.get(device)) throw directLoss.get(device);
  return work.value;
}

const directTypes = new Map([
  ['u32', { set: 'setUint32', accepts: n => Number.isInteger(n) && n >= 0 && n <= 0xffffffff }],
  ['i32', { set: 'setInt32', accepts: n => Number.isInteger(n) && n >= -0x80000000 && n <= 0x7fffffff }],
  ['f32', { set: 'setFloat32', accepts: n => typeof n === 'number' && Number.isFinite(Math.fround(n)) }],
  ['Texture', { uses: ['fetch', 'sample'], accepts: v => v instanceof GPUTextureView }],
  ['Sampler', { uses: ['sampler'], accepts: v => v instanceof GPUSampler }],
  ['ReadBuffer', { uses: ['read'], accepts: v => v instanceof GPUBuffer }],
  ['WriteBuffer', { uses: ['write'], accepts: v => v instanceof GPUBuffer }],
  ['AtomicBuffer', { uses: ['read', 'write', 'atomic'], accepts: v => v instanceof GPUBuffer }],
]);

function linkedShape(product) {
  if (product?.product !== 'web' && product?.product !== 'web-immediate') throw new TypeError('expected a linked web product');
  const kernel = Object.hasOwn(product, 'compute');
  if (['bindings', 'profile', 'pushBytes', 'layout'].some(key => Object.hasOwn(product, key)) ||
      (kernel && (Object.hasOwn(product, 'vertex') || Object.hasOwn(product, 'fragment')))) {
    throw new TypeError('mixed linked and explicit pipeline contracts');
  }
  function shape(module) {
    const { entry, source, fields, ports, uses, push_bytes, stage, workgroup } = module;
    if (typeof entry !== 'string' || !entry || typeof source !== 'string' || !source ||
        ['code', 'entryPoint', 'module', 'targets'].some(key => Object.hasOwn(module, key)) ||
        !Array.isArray(fields) || !Array.isArray(ports) || !Array.isArray(uses) || push_bytes !== fields.length * 4) {
      throw new TypeError('invalid linked stage or push size');
    }
    for (const port of ports) {
      if (!Array.isArray(port) || port.length !== 4 || !['in', 'out'].includes(port[0]) ||
          typeof port[1] !== 'string' || !['f32', 'u32', 'i32', 'bool'].includes(port[2]) ||
          !Number.isInteger(port[3]) || port[3] < 1 || port[3] > 4) throw new TypeError('invalid linked port');
    }
    if (kernel) {
      if (!['map', 'compute'].includes(stage) || !Array.isArray(workgroup) || workgroup.length !== 3 ||
          !Array.from(workgroup).every(n => Number.isInteger(n) && n > 0 && n <= 0xffffffff)) {
        throw new TypeError('invalid linked workgroup');
      }
      if (stage === 'map' && (workgroup[1] !== 1 || workgroup[2] !== 1 ||
          fields.at(-2)?.[0] !== 'map_output' || fields.at(-2)?.[1] !== 'WriteBuffer' ||
          fields.at(-1)?.[0] !== 'map_count' || fields.at(-1)?.[1] !== 'u32' ||
          fields.slice(0, -2).some(([, type]) => type === 'WriteBuffer' || type === 'AtomicBuffer') ||
          !uses.some(([word, access]) => word === fields.length - 2 && access === 'write'))) {
        throw new TypeError('invalid map parameters');
      }
      return JSON.stringify({ entry, fields, ports, uses, push_bytes, stage, workgroup });
    }
    if (stage !== undefined || workgroup !== undefined) throw new TypeError('unexpected compute fields');
    return JSON.stringify({ entry, fields, ports, uses, push_bytes });
  }
  return [product.product, ...(kernel ? [shape(product.compute)] : [shape(product.vertex), shape(product.fragment)])].join('\n');
}

async function reflectDirect(device, input) {
  const { linked, targets, ...state } = input;
  const shape = linkedShape(linked);
  const { vertex, fragment, compute } = linked;
  if (compute) {
    if (Object.hasOwn(input, 'targets') || Object.keys(state).some(k => k !== 'label')) {
      throw new TypeError('expected a compute product and optional label only');
    }
    const [x, y, z] = compute.workgroup, limits = device.limits;
    if (!(x <= limits.maxComputeWorkgroupSizeX && y <= limits.maxComputeWorkgroupSizeY &&
          z <= limits.maxComputeWorkgroupSizeZ && x * y * z <= limits.maxComputeInvocationsPerWorkgroup)) {
      throw new RangeError('linked workgroup exceeds device limits');
    }
  } else if (!Array.isArray(targets) || Object.keys(state).some(k => !['label', 'primitive', 'depthStencil', 'multisample'].includes(k))) {
    throw new TypeError('expected linked product, targets and render state only');
  }
  const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(shape)));
  const digest = Array.from(hash, byte => byte.toString(16).padStart(2, '0')).join('');
  if (linked.interface !== digest) throw new TypeError('linked interface digest mismatch');
  const fields = compute?.fields ?? (vertex.fields.length > fragment.fields.length ? vertex.fields : fragment.fields);
  const resources = new Map();
  let pushVisibility = 0;
  const modules = compute ? [[compute, GPUShaderStage.COMPUTE]] :
    [[vertex, GPUShaderStage.VERTEX], [fragment, GPUShaderStage.FRAGMENT]];
  for (const [stage, mask] of modules) {
    if (stage.push_bytes) pushVisibility |= mask;
    const names = new Set();
    for (const [i, field] of stage.fields.entries()) {
      const [name, type] = field;
      if (!Array.isArray(field) || field.length !== 2 || typeof name !== 'string' || !name || names.has(name) ||
          !directTypes.has(type) || fields[i][0] !== name || fields[i][1] !== type) {
        throw new TypeError(`invalid or mismatched linked field at word ${i}`);
      }
      names.add(name);
    }
    for (const use of stage.uses) {
      const [binding, access] = use;
      const type = stage.fields[binding]?.[1];
      if (!Array.isArray(use) || use.length !== 2 || !Number.isInteger(binding) || !directTypes.get(type)?.uses?.includes(access)) {
        throw new TypeError(`invalid linked resource use at word ${binding}`);
      }
      const slot = resources.get(binding) ?? { binding, visibility: 0 };
      slot.visibility |= mask;
      if (type === 'Texture') {
        slot.texture ??= { sampleType: 'unfilterable-float' };
        if (access === 'sample') slot.texture.sampleType = 'float';
      } else if (type === 'Sampler') slot.sampler = { type: 'filtering' };
      else {
        slot.buffer ??= { type: 'read-only-storage' };
        if (access !== 'read') slot.buffer.type = 'storage';
      }
      resources.set(binding, slot);
    }
  }
  const descriptor = { ...state, profile: linked.product === 'web' ? 'storage' : 'immediate',
    pushBytes: fields.length * 4, bindings: [...resources.values()] };
  if (compute) {
    descriptor.compute = { entryPoint: compute.entry, code: compute.source };
  } else {
    descriptor.vertex = { entryPoint: vertex.entry, code: vertex.source };
    descriptor.fragment = { entryPoint: fragment.entry, code: fragment.source, targets };
  }
  return { shape, digest, fields, resources, pushVisibility, descriptor, compute };
}

function packDirect({ fields, resources, compute }, input, limits) {
  const { args } = input;
  const explicit = compute?.stage === 'compute';
  if (!Object.hasOwn(input, 'args') || Reflect.ownKeys(input).length !== (explicit ? 2 : 1) ||
      explicit !== Object.hasOwn(input, 'workgroups') ||
      !args || typeof args !== 'object' || Array.isArray(args)) throw new TypeError('expected named arguments only');
  const push = new DataView(new ArrayBuffer(fields.length * 4)), entries = [];
  const buffers = new Map();
  for (const [binding, [name, type]] of fields.entries()) {
    if (!Object.hasOwn(args, name)) throw new TypeError(`missing argument ${name}`);
    const value = args[name], { set, accepts } = directTypes.get(type);
    if (!accepts(value)) throw new TypeError(`expected ${type} for argument ${name}`);
    if (set) {
      push[set](binding * 4, value, true);
      continue;
    }
    const slot = resources.get(binding);
    if (type.endsWith('Buffer')) {
      const writable = type !== 'ReadBuffer';
      if (buffers.has(value) && (writable || buffers.get(value))) throw new TypeError(`aliased writable buffer ${name}`);
      buffers.set(value, writable);
    }
    if (slot) entries.push({ binding, resource: slot.buffer ? { buffer: value } : value });
  }
  if (Reflect.ownKeys(args).length !== fields.length) throw new TypeError('extra linked argument');
  if (!compute) return { entries, push };
  let groups;
  if (explicit) {
    if (!Array.isArray(input.workgroups)) throw new TypeError('expected workgroups [x, y, z]');
    groups = Array.from(input.workgroups);
  } else {
    const count = push.getUint32(push.byteLength - 4, true);
    if (!(entries.at(-1).resource.buffer.size >= 4 * count)) throw new RangeError('map output too small');
    groups = [Math.ceil(count / compute.workgroup[0]), 1, 1];
  }
  if (groups.length !== 3 || !groups.every(n => Number.isInteger(n) && n >= 0 && n <= limits.maxComputeWorkgroupsPerDimension)) {
    throw new RangeError('invalid workgroup count');
  }
  return { entries, push, groups };
}

const prepareDirect = Symbol();

function createDirectBinding(device, step, storage) {
  if (!step) return;
  const { active, entries, push, groups, immediate } = step;
  const group = device.createBindGroup({ layout: active.getBindGroupLayout(0), entries });
  const bytes = new Uint8Array(push.buffer, push.byteOffset, push.byteLength);
  let params;
  if (!immediate && bytes.length) {
    const buffer = device.createBuffer({ size: bytes.length, usage: GPUBufferUsage.STORAGE, mappedAtCreation: true });
    storage.push(buffer);
    new Uint8Array(buffer.getMappedRange()).set(bytes);
    buffer.unmap();
    params = device.createBindGroup({ layout: active.getBindGroupLayout(1),
      entries: [{ binding: 0, resource: { buffer } }] });
  }
  return pass => {
    pass.setPipeline(active);
    pass.setBindGroup(0, group);
    if (params) pass.setBindGroup(1, params);
    if (immediate && bytes.length) pass.setImmediates(0, bytes);
    if (groups) pass.dispatchWorkgroups(...groups);
  };
}

async function encodeDirect(device, encode, single) {
  const storage = [];
  try {
    await validateDirect(device, () => {
      const fixed = createDirectBinding(device, single, storage);
      const encoder = device.createCommandEncoder();
      let recording = true, called = false, failure;
      function bind(pass, pipeline, input) {
        if (!recording) throw new TypeError('direct binder expired');
        if (failure) throw failure.error;
        try {
          let apply = fixed;
          if (!apply) {
            const prepare = pipeline?.[prepareDirect];
            if (!prepare) throw new TypeError('expected a direct pipeline');
            apply = createDirectBinding(device, prepare(device, input), storage);
          }
          called = true;
          if (!apply) return false;
          apply(pass);
          return true;
        } catch (error) {
          failure = { error };
          throw error;
        }
      }
      let result;
      try { result = encode(encoder, bind); }
      finally { recording = false; }
      if (result?.then) {
        Promise.resolve(result).catch(() => {});
        throw new TypeError('direct command encoding must be synchronous');
      }
      if (failure) throw failure.error;
      if (!called) throw new TypeError('direct command encoder did not bind a pass');
      device.queue.submit([encoder.finish()]);
      return device.queue.onSubmittedWorkDone();
    });
  } finally {
    for (const buffer of storage) buffer.destroy();
  }
}

/** Record direct pipelines and native commands on one encoder. */
export function submitDirect(device, encode) {
  return encodeDirect(device, encode);
}

const directDigest = value => typeof value === 'string' && /^[a-f0-9]{64}$/.test(value);

function directLocator({ entry, source, frames, sites, origins }, inputs) {
  if (![inputs, frames, sites, origins].every(Array.isArray)) return;
  const tuple = (row, n) => Array.isArray(row) && row.length === n;
  const index = (i, n) => Number.isSafeInteger(i) && i >= 0 && i < n;
  const positive = n => Number.isSafeInteger(n) && n > 0;
  const utf8 = new TextEncoder(), bytes = utf8.encode(source);
  const boundary = i => i <= bytes.length && (bytes[i] & 0xc0) !== 0x80;
  let end = 0;
  for (const row of origins) {
    if (!tuple(row, 3) || !positive(row[1]) || !index(row[0], row[1]) || row[0] < end ||
        !boundary(row[0]) || !boundary(row[1]) || !index(row[2], sites.length)) return;
    end = row[1];
  }
  function span(row) {
    if (!tuple(row, 5)) return;
    const [file, start, end, line, column] = row;
    if (!index(file, inputs.length) || !tuple(inputs[file], 3) || !positive(end) ||
        !index(start, end) || !positive(line) || !positive(column)) return;
    const [path, module, sha256] = inputs[file];
    if (typeof path !== 'string' || !path || typeof module !== 'string' || !module || !directDigest(sha256)) return;
    return { path, module, sha256, start, end, line, column };
  }
  // WebGPU counts UTF-16 code units. Only intersecting target bytes have a source.
  const split = i => source.charCodeAt(i) >= 0xdc00 && source.charCodeAt(i) <= 0xdfff;
  return ({ lineNum, linePos, offset, length }) => {
    if (!positive(lineNum) || (linePos !== undefined && !positive(linePos)) ||
        !index(offset, source.length) || !Number.isSafeInteger(length) ||
        length < 0 || offset + length > source.length || split(offset) || split(offset + length)) return;
    const start = utf8.encode(source.slice(0, offset)).length;
    const end = start + Math.max(1, utf8.encode(source.slice(offset, offset + length)).length);
    const hit = origins.find(([a, b]) => a < end && start < b);
    if (!hit) return;
    const site = sites[hit[2]];
    if (!tuple(site, 7) || !index(site[0], frames.length) || typeof site[6] !== 'boolean') return;
    const location = span(site.slice(1, 6)), calls = [];
    if (!location) return;
    for (let i = site[0]; i !== null;) {
      if (!tuple(frames[i], 4)) return;
      const [stack, parent, decl, caller] = frames[i];
      const declaration = span(decl), call = caller === null ? null : span(caller);
      if (typeof stack !== 'string' || !stack || !declaration) return;
      if (i === 0) {
        if (parent !== null || call !== null || stack !== entry) return;
      } else if (!index(parent, i) || !call || !tuple(frames[parent], 4) ||
                 typeof frames[parent][0] !== 'string' || !stack.startsWith(frames[parent][0] + ' -> ')) return;
      calls.push({ stack, declaration, call });
      i = parent;
    }
    return { ...location, generated: site[6], calls };
  };
}

async function directDiagnostics(product, modules, compiledStages) {
  const reports = await Promise.allSettled(compiledStages.map(async name => modules[name].getCompilationInfo?.()));
  const diagnostics = [];
  const edition = directDigest(product.edition) ? product.edition : null;
  for (const [i, stage] of compiledStages.entries()) {
    const messages = reports[i].value?.messages;
    if (!Array.isArray(messages)) continue;
    const errors = messages.filter(m => m?.type === 'error');
    if (!errors.length) continue;
    const locate = directLocator(product[stage], product.inputs);
    for (const error of errors) {
      const { message, lineNum, linePos, offset, length } = error;
      diagnostics.push({ stage, entry: product[stage].entry, edition, message, lineNum, linePos, offset, length,
        site: locate?.(error) ?? null });
    }
  }
  return diagnostics;
}

/** Linked product or native WGSL with explicit group 0 entries. */
export async function createDirectPipeline(device, descriptor) {
  const input = structuredClone(descriptor);
  if (Object.hasOwn(input, 'product')) throw new TypeError('pass a web product in linked');
  const linked = Object.hasOwn(input, 'linked') ? await reflectDirect(device, input) : null;
  const { profile, pushBytes = 0, bindings = [], compute, vertex, fragment, ...state } =
    linked?.descriptor ?? input;
  if (profile !== 'storage' && profile !== 'immediate') throw new TypeError('expected storage or immediate profile');
  const immediate = profile === 'immediate';
  if (!Number.isInteger(pushBytes) || pushBytes < 0 || pushBytes % 4 || pushBytes > MAX_PUSH_BYTES) {
    throw new RangeError(`direct push size must be a multiple of 4 from 0 to ${MAX_PUSH_BYTES} bytes`);
  }
  if (immediate && pushBytes > immediateLimit(device.limits)) {
    const storage = `Use the storage profile (--emit ${linked ? 'web' : 'wgsl'}).`;
    if (!supportsImmediateWGSL()) {
      throw new RangeError(`WebGPU lacks the WGSL feature immediate_address_space. ${storage}`);
    }
    throw new RangeError(`Immediate parameters need ${pushBytes} bytes. Device maxImmediateSize is ${device.limits.maxImmediateSize ?? 0}. ` +
      `Request requiredLimits.maxImmediateSize of at least ${pushBytes} if the adapter supports it. ${storage}`);
  }
  if (compute ? vertex || fragment : !vertex || !fragment) {
    throw new TypeError('expected compute or a vertex and fragment pair');
  }
  const stages = compute ? { compute } : { vertex, fragment };
  const names = Object.keys(stages);
  const initial = {};
  for (const name of names) {
    initial[name] = stages[name].code;
    delete stages[name].code;
  }
  const layout = await validateDirect(device, () => {
    const bindGroupLayouts = [device.createBindGroupLayout({ entries: bindings })];
    if (!immediate && pushBytes) {
      const visibility = linked?.pushVisibility ??
        (compute ? GPUShaderStage.COMPUTE : GPUShaderStage.VERTEX | GPUShaderStage.FRAGMENT);
      bindGroupLayouts.push(device.createBindGroupLayout({ entries: [{
        binding: 0, visibility, buffer: { type: 'read-only-storage', minBindingSize: pushBytes },
      }] }));
    }
    return device.createPipelineLayout(immediate ? { bindGroupLayouts, immediateSize: pushBytes } : { bindGroupLayouts });
  });
  let current, previous, pending;
  async function prepare(sources, product, signal) {
    if (!sources || Object.keys(sources).length !== names.length) throw new TypeError('expected WGSL for each stage');
    const code = {};
    for (const name of names) {
      code[name] = sources[name];
      if (typeof code[name] !== 'string' || !stages[name].entryPoint) {
        throw new TypeError(`missing ${name} source or entry point`);
      }
    }
    const variants = [current, previous].filter(Boolean);
    const compiledStages = [];
    const cached = variants.find(v => names.every(name => v.code[name] === code[name]));
    if (cached) {
      // Let a concurrent device.lost handler run before publication. No device work to validate.
      await Promise.resolve();
      return { variant: cached, status: cached === current ? 'unchanged' : 'restored', compiledStages };
    }
    const modules = {};
    // Creation already cloned the descriptor. Snapshot only newly compiled stages of an edit before yielding.
    const edit = product && current && { edition: product.edition, inputs: product.inputs };
    for (const name of names) {
      const hit = variants.find(v => v.code[name] === code[name]);
      if (hit) modules[name] = hit.modules[name];
      else if (edit) edit[name] = product[name];
    }
    if (edit) product = structuredClone(edit);
    const build = () => {
      const next = { ...state, layout };
      for (const name of names) {
        const stage = stages[name];
        if (!Object.hasOwn(modules, name)) {
          modules[name] = device.createShaderModule({ label: stage.entryPoint, code: code[name] });
          compiledStages.push(name);
        }
        next[name] = { ...stage, module: modules[name] };
      }
      return compute ? device.createComputePipelineAsync(next) : device.createRenderPipelineAsync(next);
    };
    let active;
    try { active = await validateDirect(device, build); }
    catch (error) {
      if (!product || !compiledStages.length) throw error;
      signal?.throwIfAborted();
      if (directLoss.get(device)) throw directLoss.get(device);
      const diagnostics = await directDiagnostics(product, modules, compiledStages);
      signal?.throwIfAborted();
      if (directLoss.get(device)) throw directLoss.get(device);
      if (!diagnostics.length) throw error;
      if (!Object.isExtensible(error) || 'diagnostics' in error) {
        error = new Error(error?.message ?? 'WebGPU pipeline creation failed', { cause: error });
      }
      throw Object.assign(error, { diagnostics });
    }
    return { variant: { active, code, modules }, status: 'rebuilt', compiledStages };
  }
  current = (await prepare(initial, input.linked)).variant;
  const pipeline = {
    async reload(sources, { signal } = {}) {
      signal?.throwIfAborted();
      if (pending && !pending.signal?.aborted) throw new Error('direct pipeline reload in progress');
      const request = { signal };
      pending = request;
      try {
        const product = linked && sources;
        if (linked) {
          if (sources?.interface !== linked.digest || linkedShape(sources) !== linked.shape) {
            throw new TypeError('incompatible linked pipeline interface');
          }
          sources = compute ? { compute: sources.compute.source } :
            { vertex: sources.vertex.source, fragment: sources.fragment.source };
        }
        const { variant, status, compiledStages } = await prepare(sources, product, signal);
        signal?.throwIfAborted();
        if (directLoss.get(device)) throw directLoss.get(device);
        if (variant !== current) {
          previous = current;
          current = variant;
        }
        return { status, compiledStages };
      } catch (error) {
        signal?.throwIfAborted();
        throw error;
      } finally {
        if (pending === request) pending = undefined;
      }
    },
    [prepareDirect](owner, input) {
      if (owner !== device) throw new TypeError('direct pipeline belongs to a different device');
      if (!linked && Object.hasOwn(input, 'args')) throw new TypeError('named arguments require a linked product');
      const packed = linked ? packDirect(linked, input, device.limits) : input;
      const { entries = [], push = new Uint8Array() } = packed;
      const groups = linked?.compute ? packed.groups : undefined;
      if (groups?.includes(0)) return;
      if (!ArrayBuffer.isView(push) || push.byteLength !== pushBytes) throw new RangeError('wrong direct push size');
      return { active: current.active, entries, push, groups, immediate };
    },
    async submit(input, encode) {
      const step = pipeline[prepareDirect](device, input);
      if (step) await encodeDirect(device, encode, step);
    },
  };
  if (linked?.compute) {
    pipeline.dispatch = (args, workgroups) => pipeline.submit(workgroups === undefined ? { args } : { args, workgroups },
      (encoder, dispatch) => {
        const pass = encoder.beginComputePass();
        dispatch(pass);
        pass.end();
      });
  }
  return pipeline;
}

let decoderModule = null;
async function loadDecoder(source) {
  if (source instanceof WebAssembly.Module) return source;
  if (source) return WebAssembly.compile(source);
  if (!decoderModule) {
    const res = await fetch(new URL('./hgfx_cmd.wasm', import.meta.url));
    decoderModule = await WebAssembly.compileStreaming(res);
  }
  return decoderModule;
}

/**
 * hgfx_create. Resolves to a Context, or rejects with an Error whose `code`
 * is a status code and whose message names the missing capability.
 *   opts.width, opts.height  headless extent (canvas mode reads the canvas)
 *   opts.flags               HGFX_FLAG_*
 *   opts.shaders             shader stages selected before device creation
 *   opts.canvas              HTMLCanvasElement or OffscreenCanvas (omit with FLAG_HEADLESS)
 *   opts.arenaBytes          general buffer region (default 64 MiB)
 *   opts.atomicBytes         region for HGFX_USAGE_INDIRECT buffers (default 1 MiB)
 *   opts.decoder             optional WebAssembly.Module or bytes of hgfx_cmd.wasm
 */
// The headless clipboard: null until a headless context sets text.
let headlessClipboard = null;

export async function create(opts = {}) {
  const fail = (code, msg) => { const e = new Error(msg); e.code = code; throw e; };
  const flags = opts.flags >>> 0;
  const headless = (flags & FLAG_HEADLESS) !== 0;
  if (flags & ~(FLAG_HDR | FLAG_VALIDATION | FLAG_FAIL_ON_PSO_MISS | FLAG_HEADLESS)) {
    fail(ERR_INVALID_ARG, 'unknown hgfx_create flag bits');
  }
  if (flags & FLAG_HDR) fail(ERR_UNSUPPORTED, 'HGFX_FLAG_HDR: the WebGPU backend has no HDR canvas path');
  if (headless === !!opts.canvas) fail(ERR_INVALID_ARG, 'pass a canvas exactly when HGFX_FLAG_HEADLESS is clear');
  if (headless && !(opts.width > 0 && opts.height > 0)) fail(ERR_INVALID_ARG, 'headless context needs width and height');
  if (!globalThis.navigator?.gpu) fail(ERR_UNSUPPORTED, 'WebGPU is not available (navigator.gpu is missing)');
  const adapter = await navigator.gpu.requestAdapter();
  if (!adapter) fail(ERR_UNSUPPORTED, 'no WebGPU adapter');
  // Indirect draws carry first_instance (DRAW_INDEXED_INDIRECT); without this
  // feature WebGPU skips such draws instead of failing.
  if (!adapter.features.has('indirect-first-instance')) {
    fail(ERR_UNSUPPORTED, 'WebGPU adapter lacks indirect-first-instance');
  }
  const L = adapter.limits;
  const maxImmediateSize = immediateLimit(L);
  const features = ['indirect-first-instance'];
  if (opts.shaders?.some(stage => stage.requiredFeatures?.includes('shader-f16'))) {
    if (!adapter.features.has('shader-f16')) fail(ERR_UNSUPPORTED, 'WebGPU adapter lacks shader-f16');
    features.push('shader-f16');
  }
  if (adapter.features.has('float32-filterable')) features.push('float32-filterable');
  const requiredLimits = {
    maxStorageBufferBindingSize: L.maxStorageBufferBindingSize,
    maxBufferSize: L.maxBufferSize,
  };
  if (maxImmediateSize > 0) requiredLimits.maxImmediateSize = maxImmediateSize;
  const device = await adapter.requestDevice({
    requiredFeatures: features,
    requiredLimits,
  });
  const decoder = await loadDecoder(opts.decoder);
  const ctx = new Context(adapter, device, decoder, opts, flags, headless);
  ctx._init();
  return ctx;
}

// DOM KeyboardEvent.code to its USB HID keyboard usage (page 0x07), the
// identity the UI Events code values are defined against. A code outside
// this table arrives as usage 0.
const HID = (() => {
  const m = new Map();
  for (let i = 0; i < 26; i++) m.set('Key' + String.fromCharCode(65 + i), 0x04 + i);
  for (let i = 1; i <= 9; i++) m.set('Digit' + i, 0x1D + i);
  m.set('Digit0', 0x27);
  ['Enter', 'Escape', 'Backspace', 'Tab', 'Space', 'Minus', 'Equal', 'BracketLeft', 'BracketRight', 'Backslash',
    'IntlHash', 'Semicolon', 'Quote', 'Backquote', 'Comma', 'Period', 'Slash', 'CapsLock']
    .forEach((c, i) => m.set(c, 0x28 + i));
  for (let i = 1; i <= 12; i++) m.set('F' + i, 0x39 + i);
  ['PrintScreen', 'ScrollLock', 'Pause', 'Insert', 'Home', 'PageUp', 'Delete', 'End', 'PageDown',
    'ArrowRight', 'ArrowLeft', 'ArrowDown', 'ArrowUp', 'NumLock', 'NumpadDivide', 'NumpadMultiply',
    'NumpadSubtract', 'NumpadAdd', 'NumpadEnter', 'Numpad1', 'Numpad2', 'Numpad3', 'Numpad4', 'Numpad5',
    'Numpad6', 'Numpad7', 'Numpad8', 'Numpad9', 'Numpad0', 'NumpadDecimal', 'IntlBackslash', 'ContextMenu']
    .forEach((c, i) => m.set(c, 0x46 + i));
  for (let i = 13; i <= 24; i++) m.set('F' + i, 0x68 + i - 13);
  ['ControlLeft', 'ShiftLeft', 'AltLeft', 'MetaLeft', 'ControlRight', 'ShiftRight', 'AltRight', 'MetaRight']
    .forEach((c, i) => m.set(c, 0xE0 + i));
  return m;
})();

const MAX_EVENTS = 512; // c/hgfx_internal.h HGFX_MAX_EVENTS

// The browser half of c/hgfx_internal.h's HgfxInputState: a bounded event
// ring and a bounded ordered pointer-sample queue fed by DOM events. Both
// drop the oldest entry on overflow; the sample queue counts drops.
class InputQueue {
  constructor() {
    this.events = []; // [kind, flags, code, value, time_ms]
    this.samples = []; // [kind, flags, code, value, epoch, time_ns, dx_fp16, dy_fp16]
    this.dropped = 0n;
    this.epoch = 0n;
    this.flags = 0;
    this.dx = 0; this.dy = 0; this.wx = 0; this.wy = 0;
    this.buttons = 0;
    this.lastNs = 0;
    this.hovered = false;
    this.unadjusted = false;
    this.listeners = [];
    this.canvas = null;
  }

  attach(canvas) {
    this.canvas = canvas;
    const doc = canvas.ownerDocument, win = doc.defaultView;
    const on = (el, type, f, o) => { el.addEventListener(type, f, o); this.listeners.push([el, type, f, o]); };
    on(canvas, 'pointerenter', e => { this.hovered = true; this.boundary(e.timeStamp); });
    on(canvas, 'pointerleave', e => { this.hovered = false; this.boundary(e.timeStamp); });
    on(doc, 'pointerlockchange', () => {
      if (doc.pointerLockElement !== canvas) this.unadjusted = false;
      this.boundary(performance.now());
    });
    on(doc, 'visibilitychange', () => this.boundary(performance.now()));
    on(win, 'blur', e => { this.pushEvent(EVENT_FOCUS, 0, 0, 0, e.timeStamp); this.boundary(e.timeStamp); });
    on(win, 'focus', e => { this.pushEvent(EVENT_FOCUS, 0, 0, 1, e.timeStamp); this.boundary(e.timeStamp); });
    // One motion source: pointermove with its coalesced samples, consumed once.
    // Button edges come from the `buttons` mask of every pointer event, so a
    // chorded press (delivered as pointermove) keeps its place in the order.
    on(canvas, 'pointermove', e => {
      const list = e.getCoalescedEvents?.() ?? [];
      for (const c of list.length ? list : [e]) this.motion(c.movementX, c.movementY, c.timeStamp);
      this.edges(e.buttons, e.timeStamp);
    });
    on(canvas, 'pointerdown', e => this.edges(e.buttons, e.timeStamp));
    on(canvas, 'pointerup', e => this.edges(e.buttons, e.timeStamp));
    on(canvas, 'wheel', e => {
      const k = e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? canvas.clientHeight : 1;
      this.wx += Math.round(e.deltaX * k * 65536); this.wy += Math.round(e.deltaY * k * 65536);
    }, { passive: true });
    const editable = t => t && (t.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(t.tagName));
    on(doc, 'keydown', e => {
      if (e.repeat || editable(e.target)) return;
      const code = HID.get(e.code) ?? 0;
      this.pushEvent(EVENT_KEY_DOWN, 0, code, 1, e.timeStamp);
      const cp = [...e.key].length === 1 ? e.key.codePointAt(0) : 0;
      if (cp >= 0x20 && cp !== 0x7F) this.pushEvent(EVENT_TEXT_CHAR, 0, code, cp, e.timeStamp);
    });
    on(doc, 'keyup', e => {
      if (editable(e.target)) return;
      this.pushEvent(EVENT_KEY_UP, 0, HID.get(e.code) ?? 0, 0, e.timeStamp);
    });
  }

  detach() {
    for (const [el, type, f, o] of this.listeners) el.removeEventListener(type, f, o);
    this.listeners.length = 0;
  }

  requestLock() {
    const c = this.canvas;
    if (!c || c.ownerDocument.pointerLockElement === c) return;
    const plain = () => c.requestPointerLock()?.catch?.(() => {});
    const p = c.requestPointerLock({ unadjustedMovement: true });
    if (p?.then) {
      p.then(() => { this.unadjusted = true; this.boundary(performance.now()); },
        err => { if (err?.name === 'NotSupportedError') plain(); });
    }
  }

  currentFlags() {
    const c = this.canvas;
    if (!c) return 0;
    const doc = c.ownerDocument;
    const locked = doc.pointerLockElement === c;
    if (doc.visibilityState !== 'visible' || !doc.hasFocus() || !(this.hovered || locked)) return 0;
    return POINTER_FOCUSED | (locked ? POINTER_CAPTURED : 0) | (locked && this.unadjusted ? POINTER_RAW : 0);
  }

  boundary(ms) {
    const flags = this.currentFlags();
    if (flags === this.flags) return;
    this.flags = flags;
    this.epoch++;
    this.push([POINTER_EPOCH, 0, 0, 0, 0n, ms, 0, 0]);
  }

  push(s) {
    if (this.samples.length === MAX_EVENTS) { this.samples.shift(); this.dropped++; }
    s[1] |= this.flags; s[4] = this.epoch;
    this.samples.push(s);
  }

  motion(mx, my, ms) {
    const dx = Math.round(mx * 65536), dy = Math.round(my * 65536);
    this.dx += dx; this.dy += dy; this.lastNs = ms * 1e6;
    // A chorded button change arrives as a pointermove without movement.
    if ((dx || dy) && (this.flags & POINTER_FOCUSED)) this.push([POINTER_MOTION, POINTER_CLOCK_BROWSER, 0, 0, 0n, ms, dx, dy]);
  }

  // Button codes are the bit index of `buttons` (0 primary, 1 secondary,
  // 2 auxiliary, 3 back, 4 forward), as on Cocoa and in buttons_mask.
  edges(buttons, ms) {
    const changed = (buttons ^ this.buttons) & 0xFF;
    if (!changed) return;
    for (let i = 0; i < 8; i++) {
      if (!(changed & (1 << i))) continue;
      const down = (buttons >> i) & 1;
      this.pushEvent(EVENT_MOUSE_BUTTON, 0, i, down, ms);
      if (this.flags & POINTER_FOCUSED) this.push([POINTER_BUTTON, POINTER_CLOCK_BROWSER, i, down, 0n, ms, 0, 0]);
    }
    this.buttons = buttons & 0xFF;
    this.lastNs = ms * 1e6;
  }

  pushEvent(kind, flags, code, value, ms) {
    if (this.events.length === MAX_EVENTS - 1) this.events.shift(); // the native ring keeps one slot free
    this.events.push([kind, flags, code >>> 0, value >>> 0, Math.floor(ms) >>> 0]);
  }

  drainEvents(out) {
    const n = out ? Math.min(Math.floor(out.byteLength / INPUT_EVENT_BYTES), this.events.length) : 0;
    const dv = out ? new DataView(out.buffer, out.byteOffset, out.byteLength) : null;
    for (let i = 0; i < n; i++) {
      const [kind, flags, code, value, t] = this.events[i], o = i * INPUT_EVENT_BYTES;
      dv.setUint16(o, kind, true); dv.setUint16(o + 2, flags, true);
      dv.setUint32(o + 4, code, true); dv.setUint32(o + 8, value, true); dv.setUint32(o + 12, t, true);
    }
    this.events.splice(0, n);
    return n;
  }

  drainSamples(out, meta) {
    const n = out ? Math.min(Math.floor(out.byteLength / POINTER_SAMPLE_BYTES), this.samples.length) : 0;
    const dv = out ? new DataView(out.buffer, out.byteOffset, out.byteLength) : null;
    for (let i = 0; i < n; i++) {
      const [kind, flags, code, value, epoch, ms, dx, dy] = this.samples[i], o = i * POINTER_SAMPLE_BYTES;
      dv.setUint32(o, kind, true); dv.setUint32(o + 4, flags, true);
      dv.setUint32(o + 8, code, true); dv.setUint32(o + 12, value, true);
      dv.setBigUint64(o + 16, epoch, true); dv.setBigUint64(o + 24, BigInt(Math.round(ms * 1e6)), true);
      dv.setBigInt64(o + 32, BigInt(dx), true); dv.setBigInt64(o + 40, BigInt(dy), true);
    }
    this.samples.splice(0, n);
    meta[0] = this.dropped; meta[1] = this.epoch; meta[2] = BigInt(this.flags);
    return n;
  }

  drainMouse(out) {
    const big = typeof out[0] === 'bigint';
    const w = [this.dx, this.dy, this.wx, this.wy, this.buttons, Math.round(this.lastNs)];
    this.dx = this.dy = this.wx = this.wy = 0;
    for (let i = 0; i < 6; i++) out[i] = big ? BigInt(w[i]) : w[i];
  }
}

class Context {
  constructor(adapter, device, decoder, opts, flags, headless) {
    this.adapter = adapter;
    this.device = device;
    this.flags = flags;
    this.headless = headless;
    this.canvas = opts.canvas || null;
    this.lastError = '';
    this.validationErrors = [];
    this.lost = null;
    this.destroyed = false;
    this.presentMode = PRESENT_LOW_LATENCY_PACED;
    this.width = headless ? opts.width >>> 0 : 0;
    this.height = headless ? opts.height >>> 0 : 0;
    this.pendingSize = null;
    this.input = new InputQueue();
    this.f32Filterable = device.features.has('float32-filterable');
    this.maxImmediate = immediateLimit(device.limits);
    this.useImmediates = this.maxImmediate > 0;
    this.maxPushBytes = this.useImmediates ? this.maxImmediate : MAX_PUSH_BYTES;
    this.pushAlign = align(MAX_PUSH_BYTES, Math.max(ALLOC_ALIGN, device.limits.minStorageBufferOffsetAlignment || ALLOC_ALIGN));
    const cap = Math.min(device.limits.maxStorageBufferBindingSize, device.limits.maxBufferSize);
    this.atomicBytes = align(opts.atomicBytes ?? (1 << 20), ALLOC_ALIGN);
    this.generalBytes = align(Math.min(opts.arenaBytes ?? (64 << 20), cap - this.atomicBytes), ALLOC_ALIGN);
    this.buffers = new Array(MAX_BUFFERS).fill(null);
    this.textures = new Array(MAX_TEXTURES).fill(null);
    this.pipelines = new Array(MAX_PIPELINES).fill(null);
    this.sampledSlots = new Array(SAMPLED_SLOTS).fill(null);
    this.nextBuf = 1; this.nextTex = 1; this.nextPso = 1;
    this.library = null;
    this.frameId = 0;
    this.frameActive = false;
    this.frameEncoded = false;
    this.frameSlot = 0;
    this.slots = Array.from({ length: FRAMES_IN_FLIGHT }, () => ({ done: true, promise: null, rings: [], pushSlabs: [] }));
    this.pendingDeviceOnly = [];
    this.pendingPushUploads = null;
    this.recorded = null;
    this.acquired = null;
    this.lastGpuDoneNs = 0;
    this.decoderModule = decoder;
  }

  _init() {
    const d = this.device;
    d.lost.then(info => { if (!this.destroyed) this.lost = info.message || info.reason || 'lost'; });
    d.addEventListener('uncapturederror', e => {
      this.validationErrors.push(e.error.message);
      if (this.flags & FLAG_VALIDATION) console.error('hgfx webgpu:', e.error.message);
    });
    const B = GPUBufferUsage;
    this.arena = d.createBuffer({ label: 'hgfx_arena', size: this.generalBytes + this.atomicBytes,
      usage: B.STORAGE | B.INDEX | B.INDIRECT | B.COPY_SRC | B.COPY_DST });
    this.general = new RangeAllocator(this.generalBytes);
    this.atomic = new RangeAllocator(this.atomicBytes);
    this.bufBase = d.createBuffer({ label: 'hgfx_buf_base', size: MAX_BUFFERS * 4, usage: B.STORAGE | B.COPY_DST });
    this.texSlot = d.createBuffer({ label: 'hgfx_tex_slot', size: MAX_TEXTURES * 4, usage: B.STORAGE | B.COPY_DST });
    d.queue.writeBuffer(this.bufBase, 0, new Uint32Array([this.generalBytes]));
    this.placeholder = d.createTexture({ label: 'hgfx_placeholder', size: [1, 1], format: 'rgba8unorm',
      usage: GPUTextureUsage.TEXTURE_BINDING }).createView();
    this.samplerLinear = d.createSampler({ magFilter: 'linear', minFilter: 'linear', mipmapFilter: 'linear',
      addressModeU: 'clamp-to-edge', addressModeV: 'clamp-to-edge' });
    this.samplerNearest = d.createSampler({ magFilter: 'nearest', minFilter: 'nearest', mipmapFilter: 'nearest',
      addressModeU: 'clamp-to-edge', addressModeV: 'clamp-to-edge' });
    const S = GPUShaderStage, all = S.VERTEX | S.FRAGMENT | S.COMPUTE;
    const shared = vis => [
      { binding: 1, visibility: vis, buffer: { type: 'read-only-storage' } },
      { binding: 2, visibility: vis, buffer: { type: 'read-only-storage' } },
      ...Array.from({ length: SAMPLED_SLOTS }, (_, i) => ({
        binding: 3 + i,
        visibility: vis,
        texture: { sampleType: (!this.f32Filterable && i >= FILTERABLE_SLOTS) ? 'unfilterable-float' : 'float' },
      })),
      { binding: 11, visibility: vis, sampler: { type: 'filtering' } },
      { binding: 12, visibility: vis, sampler: { type: this.f32Filterable ? 'filtering' : 'non-filtering' } },
    ];
    this.gfxLayout = d.createBindGroupLayout({ label: 'hgfx_heap_graphics', entries: [
      { binding: 0, visibility: S.VERTEX | S.FRAGMENT, buffer: { type: 'read-only-storage' } }, ...shared(S.VERTEX | S.FRAGMENT)] });
    this.cmpLayout = d.createBindGroupLayout({ label: 'hgfx_heap_compute', entries: [
      { binding: 0, visibility: S.COMPUTE, buffer: { type: 'storage' } }, ...shared(S.COMPUTE),
      { binding: 13, visibility: S.COMPUTE, buffer: { type: 'storage' } }] });
    this.pushLayout = this.useImmediates ? null : d.createBindGroupLayout({ label: 'hgfx_push_buffer', entries: [
      { binding: 0, visibility: all, buffer: { type: 'read-only-storage', hasDynamicOffset: true } }] });
    this.gfxGroups = new Map();
    this.cmpGroup = null;
    this.scratch = null;
    if (this.canvas) {
      this.gpuCanvas = this.canvas.getContext('webgpu');
      if (!this.gpuCanvas) { const e = new Error('canvas has no webgpu context'); e.code = ERR_UNSUPPORTED; throw e; }
      this.gpuCanvas.configure({ device: d, format: 'bgra8unorm', viewFormats: ['bgra8unorm-srgb'],
        alphaMode: 'opaque', usage: GPUTextureUsage.RENDER_ATTACHMENT });
      this.width = this.canvas.width; this.height = this.canvas.height;
      if (typeof ResizeObserver !== 'undefined' && this.canvas instanceof HTMLCanvasElement) {
        this.resizeObserver = new ResizeObserver(entries => {
          const e = entries[entries.length - 1];
          const box = e.devicePixelContentBoxSize?.[0];
          const w = box ? box.inlineSize : Math.round(e.contentRect.width * devicePixelRatio);
          const h = box ? box.blockSize : Math.round(e.contentRect.height * devicePixelRatio);
          this.resize(w, h);
          this.input.pushEvent(EVENT_RESIZE, 0, w, h, performance.now());
        });
        try { this.resizeObserver.observe(this.canvas, { box: 'device-pixel-content-box' }); }
        catch { this.resizeObserver.observe(this.canvas); }
      }
      if (this.canvas instanceof HTMLCanvasElement) this.input.attach(this.canvas);
    }
    // One decoder instance per context; imports dispatch to the frame being encoded.
    // Wasm passes uint32_t as a signed i32; 'u' marks the arguments to read
    // back as unsigned, 'i' signed integers and 'f' floats and u64 doubles
    // (web/hgfx_cmd_wasm.c).
    const SIG = {
      barrier: 'u', copy_buffer: 'uufff', fill_zero: 'uff', bind_compute: 'u', bind_graphics: 'u',
      push_const: 'uuuu', dispatch: 'uuu', dispatch_indirect: 'uf', begin_render: 'uuuufffffuu',
      dynamic_state: 'uffffiiuuufff', bind_index: 'ufu', draw_indexed: 'uuuiu', draw_indexed_indirect: 'ufuu',
      draw_indexed_indirect_count: 'ufuufu', end_render: '', timestamp: 'u',
      copy_texture_to_buffer: 'uuufuu', draw_sdf_decals: 'uuuuuuuuffu',
    };
    const x = (name, sig) => (...args) => {
      for (let i = 0; i < sig.length; i++) if (sig[i] === 'u') args[i] >>>= 0;
      return this._op(name, args);
    };
    const imports = { hgfx: Object.fromEntries(Object.entries(SIG).map(([n, sig]) => [n, x(n, sig)])) };
    this.decoder = new WebAssembly.Instance(this.decoderModule, imports).exports;
  }

  _refuse(code, why) { this.lastError = why; return code; }
  _null(why) { this.lastError = why; return null; }
  _gone() { return this.destroyed || this.lost !== null; }


  destroy() {
    if (this.destroyed) return OK;
    this.destroyed = true;
    this.resizeObserver?.disconnect();
    this.input.detach();
    this.gpuCanvas?.unconfigure();
    this.device.destroy();
    return OK;
  }

  /** Test hook: lose the device as a driver reset would. */
  forceLoss() { this.device.destroy(); }

  /** Report a new drawable extent in physical pixels (the ResizeObserver calls this). */
  resize(w, h) {
    if (this.headless || !(w > 0 && h > 0)) return;
    if (w !== this.width || h !== this.height) this.pendingSize = [w >>> 0, h >>> 0];
  }

  setPresentMode(mode) {
    if (mode > PRESENT_FIFO_VSYNC) return this._refuse(ERR_INVALID_ARG, 'unknown present mode');
    // The browser owns presentation; the mode is kept for the caller.
    this.presentMode = mode;
    return OK;
  }

  surfaceInfo(out) {
    if (!out || out.length < 6) return this._refuse(ERR_INVALID_ARG, 'surface info needs 6 words');
    out[0] = this.width; out[1] = this.height;
    out[2] = Math.round((this.headless ? 1 : globalThis.devicePixelRatio || 1) * 120);
    out[3] = 60000;
    out[4] = BACKEND_WEBGPU;
    out[5] = this.caps();
    return OK;
  }

  caps() { return CAP_ALPHA_TO_COVERAGE | CAP_MSAA_4X | (this.headless ? CAP_HEADLESS : 0); }

  validationErrorCount() { return this.validationErrors.length; }


  /** hgfx_poll_input: drains whole 16-byte events into `out`; fills raw mouse words when given. */
  pollInput(out, rawMouse = null) {
    if (this.destroyed) return this._refuse(ERR_INVALID_ARG, 'context destroyed');
    if (rawMouse && rawMouse.length >= 6) this.input.drainMouse(rawMouse);
    return this.input.drainEvents(out);
  }

  /** hgfx_poll_pointer_samples: drains whole 48-byte samples; meta = [dropped_total, epoch, flags]. */
  pollPointerSamples(out, meta) {
    if (this.destroyed) return this._refuse(ERR_INVALID_ARG, 'context destroyed');
    if (!meta || meta.length < 3) return this._refuse(ERR_INVALID_ARG, 'pointer poll needs 3 metadata words');
    return this.input.drainSamples(out, meta);
  }

  /** hgfx_drain_raw_mouse: [dx_fp16, dy_fp16, wheel_x_fp16, wheel_y_fp16, buttons_mask, last_event_ns]. */
  drainRawMouse(out) {
    if (this.destroyed) return this._refuse(ERR_INVALID_ARG, 'context destroyed');
    if (!out || out.length < 6) return this._refuse(ERR_INVALID_ARG, 'raw mouse needs 6 words');
    this.input.drainMouse(out);
    return OK;
  }

  /** Unix-epoch nanoseconds of time zero of HGFX_POINTER_CLOCK_BROWSER in this realm. */
  clockOriginNs() { return BigInt(Math.round(performance.timeOrigin * 1e6)); }

  /**
   * hgfx_set_cursor_locked: requests pointer lock, unadjusted when the browser
   * supports it. The outcome arrives as HGFX_POINTER_CAPTURED (and
   * HGFX_POINTER_RAW for unadjusted movement) at the next epoch boundary.
   */
  setCursorLocked(locked) {
    if (this.destroyed) return this._refuse(ERR_INVALID_ARG, 'context destroyed');
    if (this.headless) return OK;
    if (locked) this.input.requestLock();
    else if (document.pointerLockElement === this.canvas) document.exitPointerLock();
    return OK;
  }

  /**
   * hgfx_set_clipboard_text: writes UTF-8 `text` (a Uint8Array) with
   * navigator.clipboard.writeText, which needs a focused document and
   * usually transient user activation; a refusal is HGFX_ERR_UNSUPPORTED.
   * A headless context keeps one clipboard per realm, as native headless does.
   */
  async setClipboardText(text) {
    if (this.destroyed) return this._refuse(ERR_INVALID_ARG, 'context destroyed');
    let str;
    try { str = new TextDecoder('utf-8', { fatal: true }).decode(text); }
    catch { return this._refuse(ERR_INVALID_ARG, 'clipboard text is not UTF-8'); }
    if (this.headless) { headlessClipboard = str; return OK; }
    try { await navigator.clipboard.writeText(str); }
    catch (e) { return this._refuse(ERR_UNSUPPORTED, `clipboard write refused: ${e}`); }
    return OK;
  }

  /**
   * hgfx_get_clipboard_text: resolves to { status, bytes } with status OK and
   * the UTF-8 bytes, STATUS_NO_TEXT, or a negative error. readText needs the
   * page's clipboard-read permission; a refusal is HGFX_ERR_UNSUPPORTED.
   */
  async getClipboardText() {
    if (this.destroyed) return { status: this._refuse(ERR_INVALID_ARG, 'context destroyed') };
    let str = headlessClipboard;
    if (!this.headless) {
      try { str = await navigator.clipboard.readText(); }
      catch (e) { return { status: this._refuse(ERR_UNSUPPORTED, `clipboard read refused: ${e}`) }; }
    }
    if (str === null) return { status: STATUS_NO_TEXT };
    return { status: OK, bytes: new TextEncoder().encode(str) };
  }

  /** hgfx_get_displays and hgfx_get_display_modes: a page cannot list displays or modes. */
  getDisplays() { return this._refuse(ERR_UNSUPPORTED, 'a page cannot list displays'); }
  getDisplayModes() { return this._refuse(ERR_UNSUPPORTED, 'a page cannot list display modes'); }

  /**
   * hgfx_set_window_placement. Kind 1 (borderless) requests fullscreen on the
   * canvas and needs transient user activation; kind 0 (windowed) leaves
   * fullscreen, and the page's layout sizes the canvas, so the size and the
   * display id are not used; kind 2 (exclusive) is refused. A new canvas size
   * arrives as HGFX_EVENT_RESIZE.
   */
  setWindowPlacement(kind, displayId, width, height, refreshMhz) {
    if (this.destroyed) return this._refuse(ERR_INVALID_ARG, 'context destroyed');
    if (kind > 2 || (kind === 0 && !(width > 0 && height > 0))) return this._refuse(ERR_INVALID_ARG, 'bad placement');
    if (kind === 2) return this._refuse(ERR_UNSUPPORTED, 'a page cannot switch display modes');
    if (this.headless) return OK;
    if (kind === 1 && !document.fullscreenElement) this.canvas.requestFullscreen?.().catch(() => {});
    else if (kind === 0 && document.fullscreenElement) document.exitFullscreen().catch(() => {});
    return OK;
  }


  /**
   * hgfx_load_shader_library. `library` is { manifest, sources }: the
   * manifest.json written by shaders/build_wgsl.py and a map from each
   * record's `file` to its WGSL text. Pipelines name entries by their
   * shader entry point, as on Metal.
   */
  async loadShaderLibrary(library) {
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, 'device lost');
    const entries = library?.manifest?.entries;
    if (!entries || !library.sources) return this._refuse(ERR_INVALID_ARG, 'library needs manifest and sources');
    const byEntry = new Map();
    const modules = new Map();
    for (const [name, rec] of Object.entries(entries)) {
      if (byEntry.has(rec.entry)) return this._refuse(ERR_INVALID_ARG, `entry ${rec.entry} appears twice in the library`);
      const code = library.sources[rec.file];
      if (typeof code !== 'string') return this._refuse(ERR_INVALID_ARG, `library has no source for ${rec.file}`);
      let mod = modules.get(rec.file);
      if (!mod) {
        const patched = patchWgsl(code, this.useImmediates, this.f32Filterable);
        mod = this.device.createShaderModule({ label: name, code: patched });
        const info = await mod.getCompilationInfo();
        const errs = info.messages.filter(m => m.type === 'error');
        if (errs.length) return this._refuse(ERR_INVALID_ARG, `${rec.file}:${errs[0].lineNum}: ${errs[0].message}`);
        modules.set(rec.file, mod);
      }
      const usesPush = (rec.push_bytes >>> 0) > 0 || /\bvar\s*<\s*immediate\s*>/.test(code);
      byEntry.set(rec.entry, { ...rec, module: mod, usesPush });
    }
    this.library = byEntry;
    return OK;
  }

  _entry(name, stage) {
    const rec = this.library?.get(name);
    if (!rec) return this._null(`shader entry ${name} is not in the loaded library`);
    if (rec.stage !== stage) return this._null(`shader entry ${name} is a ${rec.stage} entry, not ${stage}`);
    return rec;
  }

  _reservePso(requested) {
    const slot = slotAlloc(this.pipelines, this.nextPso, MAX_PIPELINES, requested);
    if (slot) { this.nextPso = slot + 1; this.pipelines[slot] = { pending: true }; }
    return slot;
  }

  /** hgfx_create_compute_pipeline(entry, spec, push_const_bytes). spec[0] requests a slot. */
  async createComputePipeline(entry, spec = [], pushBytes = 0) {
    if (this._gone()) return this._null('device lost');
    if (spec.length > 1) return this._null('compute specialization constants are not supported');
    const rec = this._entry(entry, 'compute');
    if (!rec) return null;
    const imm = Math.max(pushBytes >>> 0, rec.push_bytes >>> 0);
    if (imm > this.maxPushBytes) return this._null(`push constants ${imm} B exceed push limit ${this.maxPushBytes}`);
    const slot = this._reservePso(spec.length ? spec[0] >>> 0 : 0);
    if (!slot) return this._null('no free pipeline slot');
    const needsPush = !this.useImmediates && (imm > 0 || rec.usesPush);
    const layout = this.device.createPipelineLayout(this.useImmediates
      ? { bindGroupLayouts: [this.cmpLayout], immediateSize: imm }
      : { bindGroupLayouts: needsPush ? [this.cmpLayout, this.pushLayout] : [this.cmpLayout] });
    let pipeline;
    try {
      pipeline = await this.device.createComputePipelineAsync({ label: entry, layout,
        compute: { module: rec.module, entryPoint: rec.entry } });
    } catch (e) {
      this.pipelines[slot] = null;
      return this._null(`compute pipeline ${entry}: ${e.message}`);
    }
    if (this.destroyed) return null;
    const pso = new Pipeline(this, slot, true, imm, needsPush);
    pso.pipeline = pipeline;
    this.pipelines[slot] = pso;
    return pso;
  }

  /**
   * hgfx_create_graphics_pipeline(vs_entry, fs_entry, desc). desc follows the
   * native layout: [slot, color_fmt, depth_fmt, samples, flags, push_bytes,
   * vs_entry_len, fs_entry_len, (id, value)...]; words 6 and 7 are ignored
   * since the entries are passed as strings. Specialization pairs become WGSL
   * override constants.
   */
  async createGraphicsPipeline(vsEntry, fsEntry, desc) {
    if (this._gone()) return this._null('device lost');
    if (!desc || desc.length < 6) return this._null('graphics desc needs 6 words');
    if ((desc.length - 8) % 2 === 1 && desc.length > 8) return this._null('specialization pairs are incomplete');
    const vs = this._entry(vsEntry, 'vertex');
    if (!vs) return null;
    const fs = this._entry(fsEntry, 'fragment');
    if (!fs) return null;
    const colorFmt = desc[1] >>> 0, depthFmt = desc[2] >>> 0, flags = desc[4] >>> 0;
    const samples = desc[3] === 4 ? 4 : 1;
    if (flags & ~PSO_KNOWN) return this._null('unknown pipeline flag bits');
    if (colorFmt > 8 || (colorFmt && (colorFmt === FORMAT_D32_FLOAT))) return this._null('bad color format');
    if (depthFmt && depthFmt !== FORMAT_D32_FLOAT) return this._null('depth format must be D32_FLOAT');
    if ((flags & PSO_ALPHA_TO_COVERAGE) && samples === 1) {
      return this._null('alpha-to-coverage needs 4x MSAA in WebGPU');
    }
    const imm = Math.max(desc[5] >>> 0, vs.push_bytes >>> 0, fs.push_bytes >>> 0);
    if (imm > this.maxPushBytes) return this._null(`push constants ${imm} B exceed push limit ${this.maxPushBytes}`);
    const constants = {};
    for (let i = 8; i + 1 < desc.length; i += 2) constants[String(desc[i] >>> 0)] = desc[i + 1] >>> 0;
    const slot = this._reservePso(desc[0] >>> 0);
    if (!slot) return this._null('no free pipeline slot');
    const needsPush = !this.useImmediates && (imm > 0 || vs.usesPush || fs.usesPush);
    const pso = new Pipeline(this, slot, false, imm, needsPush);
    pso.colorFmt = colorFmt; pso.depthFmt = depthFmt; pso.samples = samples; pso.flags = flags;
    pso.layout = this.device.createPipelineLayout(this.useImmediates
      ? { bindGroupLayouts: [this.gfxLayout], immediateSize: imm }
      : { bindGroupLayouts: needsPush ? [this.gfxLayout, this.pushLayout] : [this.gfxLayout] });
    pso.vs = vs; pso.fs = fs; pso.constants = constants;
    pso.baseKey = pso.key(flags & PSO_CULL_BACK ? 2 : flags & PSO_CULL_FRONT ? 1 : 0, false, 0, 0);
    try {
      pso.variants.set(pso.baseKey, await this.device.createRenderPipelineAsync(pso.descriptor(pso.baseKey)));
    } catch (e) {
      this.pipelines[slot] = null;
      return this._null(`graphics pipeline ${vsEntry}+${fsEntry}: ${e.message}`);
    }
    if (this.destroyed) return null;
    this.pipelines[slot] = pso;
    return pso;
  }

  savePsoCache() { return 0; }


  createBuffer(size, usage) {
    if (this._gone()) return this._null('device lost');
    if (!(size > 0)) return this._null('buffer size must be nonzero');
    if (usage & ~USAGE_KNOWN) return this._null('unknown buffer usage bits');
    const slot = slotAlloc(this.buffers, this.nextBuf, MAX_BUFFERS, 0);
    if (!slot) return this._null('no free buffer slot');
    const atomic = (usage & USAGE_INDIRECT) !== 0;
    const rel = (atomic ? this.atomic : this.general).alloc(size);
    if (rel < 0) return this._null(`${atomic ? 'atomic' : 'general'} arena region is full (HGFX_ERR_OOM)`);
    this.nextBuf = slot + 1;
    const b = new Buffer(this, slot, size, usage >>> 0, atomic, rel);
    this.buffers[slot] = b;
    this.device.queue.writeBuffer(this.bufBase, slot * 4, new Uint32Array([atomic ? (ATOMIC_TAG | rel) >>> 0 : rel]));
    return b;
  }

  _buf(b) { return b instanceof Buffer && b.ctx === this && !b.dead ? b : null; }

  upload(dst, off, data) {
    const b = this._buf(dst);
    if (!b) return this._refuse(ERR_INVALID_ARG, 'upload target is not a live buffer of this context');
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, 'device lost');
    const bytes = data instanceof Uint8Array ? data : new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
    off = Number(off);
    if (!(off >= 0) || off > b.size || bytes.length > b.size - off) return this._refuse(ERR_INVALID_ARG, 'upload range outside the buffer');
    if (bytes.length === 0) return OK;
    // WebGPU writes whole 4-byte words. A tail that ends at the
    // buffer end pads into allocation slack; any other unaligned write would
    // clobber neighbouring bytes and is refused.
    let payload = bytes;
    if (off % 4) return this._refuse(ERR_UNSUPPORTED, 'upload offset must be 4-byte aligned on WebGPU');
    if (bytes.length % 4) {
      if (off + bytes.length !== b.size) {
        return this._refuse(ERR_UNSUPPORTED, 'upload length must be a multiple of 4 unless it ends at the buffer end');
      }
      payload = new Uint8Array(align(bytes.length, 4));
      payload.set(bytes);
    }
    if (b.usage & USAGE_DEVICE_ONLY) {
      // Native stages DEVICE_ONLY uploads and copies them at the top of the next encode.
      this.pendingDeviceOnly.push([b, off, payload.slice()]);
    } else {
      this.device.queue.writeBuffer(this.arena, b.arenaOffset() + off, payload);
    }
    return OK;
  }
  uploadU8(dst, off, src) { return this.upload(dst, off, src); }
  uploadU32(dst, off, src) { return this.upload(dst, off, src instanceof Uint32Array ? src : new Uint32Array(src)); }
  uploadF32(dst, off, src) { return this.upload(dst, off, src instanceof Float32Array ? src : new Float32Array(src)); }

  /** hgfx_download_u8: resolves to a status after `dst` holds the bytes. */
  async download(src, off, dst) {
    const b = this._buf(src);
    if (!b || !(b.usage & USAGE_READBACK)) return this._refuse(ERR_INVALID_ARG, 'download needs a live READBACK buffer');
    off = Number(off);
    const len = dst?.length ?? -1;
    if (len < 0 || !(off >= 0) || off > b.size || len > b.size - off) return this._refuse(ERR_INVALID_ARG, 'download range outside the buffer');
    return this._readback(b, off, dst);
  }

  /** Test hook mirroring hgfx_internal_readback_buffer: reads any live buffer. */
  async readback(src, off, dst) {
    const b = this._buf(src);
    off = Number(off);
    if (!b || !dst || !(off >= 0) || off > b.size || dst.length > b.size - off) return this._refuse(ERR_INVALID_ARG, 'readback range outside the buffer');
    return this._readback(b, off, dst);
  }

  async _readback(b, off, dst) {
    const len = dst.length;
    if (len === 0) return OK;
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, 'device lost');
    const start = b.arenaOffset() + off;
    const lo = start - (start % 4), hi = align(start + len, 4);
    const staging = this.device.createBuffer({ size: hi - lo, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
    const enc = this.device.createCommandEncoder();
    enc.copyBufferToBuffer(this.arena, lo, staging, 0, hi - lo);
    this.device.queue.submit([enc.finish()]);
    try {
      await staging.mapAsync(GPUMapMode.READ);
    } catch {
      return this._refuse(ERR_DEVICE_LOST, 'readback map failed: device lost');
    }
    dst.set(new Uint8Array(staging.getMappedRange(), start - lo, len));
    staging.destroy();
    return OK;
  }


  _allocSampledSlot(fmt) {
    if (!this.f32Filterable && fmt === FORMAT_R32_FLOAT) {
      for (let i = FILTERABLE_SLOTS; i < SAMPLED_SLOTS; i++) {
        if (!this.sampledSlots[i]) return i;
      }
      return -1;
    }
    return this.sampledSlots.indexOf(null);
  }

  createTexture(desc) {
    if (this._gone()) return this._null('device lost');
    if (!desc || desc.length < 6) return this._null('texture desc needs 6 words');
    const w = desc[0] >>> 0, h = desc[1] >>> 0, mips = desc[2] || 1, layers = desc[3] || 1;
    const fmt = desc[4] >>> 0, uflags = desc[5] >>> 0;
    const samples = desc.length >= 7 && desc[6] > 0 ? desc[6] >>> 0 : (uflags & TEX_MSAA_4X ? 4 : 1);
    if (!w || !h || !FORMATS[fmt]) return this._null('texture needs an extent and a known format');
    if (uflags & ~TEX_KNOWN) return this._null('unknown texture usage bits');
    if (samples !== 1 && samples !== 4) return this._null('sample count must be 1 or 4');
    const sampled = (uflags & TEX_SAMPLED) !== 0;
    if (sampled && ((uflags & TEX_DEPTH) || samples !== 1 || layers !== 1)) {
      return this._null('a sampled texture must be single-sample, single-layer color (UNSUPPORTED)');
    }
    if ((uflags & TEX_DEPTH) !== (fmt === FORMAT_D32_FLOAT ? TEX_DEPTH : 0)) {
      return this._null('HGFX_TEX_DEPTH goes with D32_FLOAT exactly');
    }
    let sampledSlot = -1;
    if (sampled) {
      sampledSlot = this._allocSampledSlot(fmt);
      if (sampledSlot < 0) {
        if (!this.f32Filterable && fmt === FORMAT_R32_FLOAT) {
          return this._null(`all ${UNFILTERABLE_SLOTS} unfilterable sampled texture slots are live (UNSUPPORTED)`);
        }
        return this._null(`all ${SAMPLED_SLOTS} sampled texture slots are live (UNSUPPORTED)`);
      }
    }
    const slot = slotAlloc(this.textures, this.nextTex, MAX_TEXTURES, 0);
    if (!slot) return this._null('no free texture slot');
    const U = GPUTextureUsage;
    let usage = 0;
    if (sampled) usage |= U.TEXTURE_BINDING | U.COPY_DST;
    if (uflags & TEX_STORAGE) usage |= U.STORAGE_BINDING;
    if (uflags & (TEX_RT | TEX_DEPTH)) usage |= U.RENDER_ATTACHMENT;
    if (uflags & TEX_TRANSFER_SRC) usage |= U.COPY_SRC;
    if (!usage) usage = U.TEXTURE_BINDING | U.COPY_DST;
    this.device.pushErrorScope('validation');
    const gpu = this.device.createTexture({ size: [w, h, layers], format: FORMATS[fmt], mipLevelCount: mips,
      sampleCount: samples, usage });
    // Invalid combinations (e.g. storage on sRGB) surface asynchronously; keep them out of the frame count.
    this.device.popErrorScope().then(err => { if (err) { t.invalid = err.message; } });
    this.nextTex = slot + 1;
    const t = new Texture(this, slot, gpu, { w, h, mips, layers, fmt, uflags, samples, sampledSlot });
    this.textures[slot] = t;
    if (sampled) {
      this.sampledSlots[sampledSlot] = t;
      this.device.queue.writeBuffer(this.texSlot, slot * 4, new Uint32Array([sampledSlot]));
      this.gfxGroups.clear();
      this.cmpGroup = null;
    }
    return t;
  }

  _tex(t) { return t instanceof Texture && t.ctx === this && !t.dead ? t : null; }

  uploadTexture(dst, mip, layer, data) {
    const t = this._tex(dst);
    const bytes = data instanceof Uint8Array ? data : data && new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
    if (!t || !bytes || mip >= t.mips || layer >= t.layers || t.samples !== 1 || !TEXEL_BYTES[t.fmt] ||
        !(t.uflags & TEX_SAMPLED) || this.frameActive) {
      return this._refuse(ERR_INVALID_ARG, 'texture upload arguments do not match the texture');
    }
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, 'device lost');
    const w = mipExtent(t.w, mip), h = mipExtent(t.h, mip), row = w * TEXEL_BYTES[t.fmt];
    if (bytes.length !== row * h) return this._refuse(ERR_INVALID_ARG, 'texture upload length must be height * row bytes');
    this.device.queue.writeTexture({ texture: t.gpu, mipLevel: mip, origin: { x: 0, y: 0, z: layer } }, bytes,
      { bytesPerRow: row, rowsPerImage: h }, { width: w, height: h });
    return OK;
  }


  _timing(out, now) {
    if (!out || out.length < 7) return;
    out[0] = this.frameId; out[1] = now; out[2] = now + REFRESH_NS;
    out[3] = 0;                 // on-glass time: unavailable in browsers
    out[4] = 0;                 // GPU time: no timestamp queries on this backend
    out[5] = REFRESH_NS; out[6] = this.caps();
  }

  _beginCommon(tryOnly) {
    if (this.frameActive) return this._refuse(ERR_INVALID_ARG, 'a frame is already active');
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, this.lost || 'context destroyed');
    if (!this.headless) {
      if (globalThis.document?.visibilityState === 'hidden') return STATUS_OCCLUDED;
      if (this.pendingSize) {
        if (tryOnly) return STATUS_RECREATE;
        [this.width, this.height] = this.pendingSize;
        this.pendingSize = null;
        this.canvas.width = this.width; this.canvas.height = this.height;
        return STATUS_RESIZED;
      }
    }
    return null;
  }

  _acquire(timing) {
    const slot = this.frameId % FRAMES_IN_FLIGHT;
    this.acquired = null;
    if (!this.headless) {
      if (this.canvas.width !== this.width || this.canvas.height !== this.height) {
        this.canvas.width = this.width; this.canvas.height = this.height;
      }
      this.acquired = this.gpuCanvas.getCurrentTexture();
    }
    this.frameSlot = slot;
    this.frameActive = true;
    this.frameEncoded = false;
    this.recorded = null;
    this.pendingPushUploads = null;
    this.frameId++;
    this._timing(timing, performance.now() * 1e6);
    return OK;
  }

  /** hgfx_frame_begin: waits for the frame slot without blocking the event loop. */
  async frameBegin(timing) {
    const rc = this._beginCommon(false);
    if (rc !== null) return rc;
    const s = this.slots[this.frameId % FRAMES_IN_FLIGHT];
    if (!s.done) await s.promise;
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, this.lost || 'context destroyed');
    if (this.frameActive) return this._refuse(ERR_INVALID_ARG, 'a frame became active while waiting');
    return this._acquire(timing);
  }

  /** hgfx_try_frame_begin: BUSY while the slot's previous frame is on the GPU. */
  tryFrameBegin(timing) {
    const rc = this._beginCommon(true);
    if (rc !== null) return rc;
    if (!this.slots[this.frameId % FRAMES_IN_FLIGHT].done) return STATUS_BUSY;
    return this._acquire(timing);
  }

  /** hgfx_frame_encode: a later call replaces the earlier recording. */
  frameEncode(cmd) {
    if (!this.frameActive) return this._refuse(ERR_INVALID_ARG, 'no active frame');
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, this.lost || 'context destroyed');
    const bytes = cmd instanceof Uint8Array ? cmd : new Uint8Array(cmd.buffer, cmd.byteOffset, cmd.byteLength);
    const mem = this.decoder.memory;
    const base = this.decoder.hgfx_cmd_buffer();
    const need = base + bytes.length;
    if (need > mem.buffer.byteLength) mem.grow(Math.ceil((need - mem.buffer.byteLength) / 65536));
    new Uint8Array(mem.buffer, base, bytes.length).set(bytes);
    const slot = this.slots[this.frameSlot];
    this.enc = new Encoder(this, slot);
    for (const [b, off, payload] of this.pendingDeviceOnly) {
      if (!b.dead) this.device.queue.writeBuffer(this.arena, b.arenaOffset() + off, payload);
    }
    this.pendingDeviceOnly.length = 0;
    let rc;
    try {
      rc = this.decoder.hgfx_cmd_run(bytes.length);
    } finally {
      this.enc.close();
    }
    const e = this.enc;
    this.enc = null;
    if (rc !== OK) {
      this.frameEncoded = false;
      this.recorded = null;
      this.pendingPushUploads = null;
      if (!this.lastError || e.errored) this.lastError = e.why || `command stream rejected (${rc})`;
      return rc;
    }
    this.recorded = e.gpu.finish();
    this.pendingPushUploads = e.pushUploads;
    this.frameEncoded = true;
    return OK;
  }

  _op(name, args) {
    const e = this.enc;
    if (!e) return ERR_INVALID_CMD;
    const rc = e[name](...args);
    if (rc !== OK) { e.errored = true; this.lastError = e.why; }
    return rc;
  }

  /** hgfx_frame_latch_and_submit: writes the camera words, then submits once. */
  latchAndSubmit(cameraBuf, cameraOff, camera) {
    if (!this.frameActive || !this.frameEncoded) return this._refuse(ERR_INVALID_ARG, 'no encoded frame');
    if (cameraBuf && camera && camera.length > 0) {
      const b = this._buf(cameraBuf);
      const bytes = camera.length * 4;
      cameraOff = Number(cameraOff);
      if (!b || (b.usage & USAGE_DEVICE_ONLY) || !(cameraOff >= 0) || cameraOff > b.size || bytes > b.size - cameraOff) {
        return this._refuse(ERR_INVALID_ARG, 'camera latch target must be a host-visible buffer range');
      }
      if (cameraOff % 4) return this._refuse(ERR_UNSUPPORTED, 'camera latch offset must be 4-byte aligned on WebGPU');
      if (!this._gone()) {
        this.device.queue.writeBuffer(this.arena, b.arenaOffset() + cameraOff,
          camera instanceof Float32Array ? camera : new Float32Array(camera));
      }
    }
    if (this._gone()) {
      this.frameActive = false; this.frameEncoded = false; this.recorded = null; this.pendingPushUploads = null;
      return this._refuse(ERR_DEVICE_LOST, this.lost || 'context destroyed');
    }
    if (this.pendingPushUploads) {
      for (const u of this.pendingPushUploads) {
        if (u) this.device.queue.writeBuffer(u.slab.buf, 0, u.slab.staging.subarray(0, u.end));
      }
      this.pendingPushUploads = null;
    }
    this.device.queue.submit([this.recorded]);
    const s = this.slots[this.frameSlot];
    s.done = false;
    s.promise = this.device.queue.onSubmittedWorkDone().then(() => {
      s.done = true; this.lastGpuDoneNs = performance.now() * 1e6;
    }, () => { s.done = true; });
    this.recorded = null;
    this.acquired = null;
    this.frameActive = false;
    this.frameEncoded = false;
    return OK;
  }

  async waitIdle() {
    if (this._gone()) return this._refuse(ERR_DEVICE_LOST, this.lost || 'context destroyed');
    await this.device.queue.onSubmittedWorkDone();
    return this._gone() ? this._refuse(ERR_DEVICE_LOST, this.lost || 'context destroyed') : OK;
  }


  _gfxGroup(excluded) {
    let g = this.gfxGroups.get(excluded);
    if (g) return g;
    g = this.device.createBindGroup({ layout: this.gfxLayout, entries: [
      { binding: 0, resource: { buffer: this.arena } }, ...this._sharedEntries(excluded)] });
    this.gfxGroups.set(excluded, g);
    return g;
  }

  _cmpGroupGet() {
    if (!this.cmpGroup) {
      this.cmpGroup = this.device.createBindGroup({ layout: this.cmpLayout, entries: [
        { binding: 0, resource: { buffer: this.arena, offset: 0, size: this.generalBytes } },
        ...this._sharedEntries(0),
        { binding: 13, resource: { buffer: this.arena, offset: this.generalBytes, size: this.atomicBytes } }] });
    }
    return this.cmpGroup;
  }

  _sharedEntries(excluded) {
    return [
      { binding: 1, resource: { buffer: this.bufBase } },
      { binding: 2, resource: { buffer: this.texSlot } },
      ...this.sampledSlots.map((t, i) => ({ binding: 3 + i,
        resource: t && !(excluded & (1 << i)) ? t.sampledView : this.placeholder })),
      { binding: 11, resource: this.samplerLinear },
      { binding: 12, resource: this.samplerNearest },
    ];
  }

  _scratchBuffer(size) {
    if (!this.scratch || this.scratch.size < size) {
      this.scratch?.destroy();
      this.scratch = this.device.createBuffer({ label: 'hgfx_copy_scratch', size: align(Math.max(size, 65536), ALLOC_ALIGN),
        usage: GPUBufferUsage.COPY_SRC | GPUBufferUsage.COPY_DST });
    }
    return this.scratch;
  }
}

class Buffer {
  constructor(ctx, slot, size, usage, atomic, rel) {
    Object.assign(this, { ctx, slot, size, usage, atomic, rel, dead: false });
  }
  arenaOffset() { return this.atomic ? this.ctx.generalBytes + this.rel : this.rel; }
  get id() { return this.dead ? 0 : this.slot; }
  destroy() {
    if (this.dead) return OK;
    this.dead = true;
    const c = this.ctx;
    if (c.buffers[this.slot] === this) c.buffers[this.slot] = null;
    // Queue order retires the range: later writes land after submitted reads.
    (this.atomic ? c.atomic : c.general).release(this.rel, this.size);
    return OK;
  }
}

class Texture {
  constructor(ctx, slot, gpu, d) {
    Object.assign(this, { ctx, slot, gpu, dead: false, invalid: null }, d);
    this.attachView = gpu.createView({ dimension: '2d', baseMipLevel: 0, mipLevelCount: 1, baseArrayLayer: 0, arrayLayerCount: 1 });
    this.sampledView = d.sampledSlot >= 0 ? gpu.createView({ dimension: '2d' }) : null;
  }
  get id() { return this.dead ? 0 : this.slot; }
  bindlessId(_mip) { return this.id; }
  destroy() {
    if (this.dead) return OK;
    this.dead = true;
    const c = this.ctx;
    if (c.textures[this.slot] === this) c.textures[this.slot] = null;
    if (this.sampledSlot >= 0) {
      c.sampledSlots[this.sampledSlot] = null;
      c.gfxGroups.clear();
      c.cmpGroup = null;
    }
    this.gpu.destroy(); // WebGPU defers destruction past submitted work
    return OK;
  }
}

class Pipeline {
  constructor(ctx, slot, compute, imm, usesPush = false) {
    Object.assign(this, { ctx, slot, compute, imm, usesPush, dead: false, pending: false });
    this.variants = new Map();
  }
  get id() { return this.dead ? 0 : this.slot; }
  destroy() {
    if (this.dead) return OK;
    this.dead = true;
    if (this.ctx.pipelines[this.slot] === this) this.ctx.pipelines[this.slot] = null;
    return OK;
  }
  key(cull, cw, bias, slope) {
    return `${cull}|${cw ? 1 : 0}|${this.flags & PSO_DEPTH_BIAS ? `${bias}|${slope}` : '-'}`;
  }
  descriptor(key) {
    const [cull, cw, bias, slope] = key.split('|');
    const f = this.flags;
    const source = f & PSO_PREMULTIPLIED_ALPHA ? 'one' : 'src-alpha';
    const blend = { color: { srcFactor: source, dstFactor: 'one-minus-src-alpha', operation: 'add' },
      alpha: { srcFactor: 'one', dstFactor: 'one-minus-src-alpha', operation: 'add' } };
    const d = {
      label: `${this.vs.entry}+${this.fs.entry}#${key}`,
      layout: this.layout,
      vertex: { module: this.vs.module, entryPoint: this.vs.entry, constants: this.constants },
      fragment: { module: this.fs.module, entryPoint: this.fs.entry, constants: this.constants,
        targets: this.colorFmt ? [{ format: FORMATS[this.colorFmt], blend: f & PSO_BLEND_ENABLE ? blend : undefined }] : [] },
      primitive: { topology: 'triangle-list', frontFace: cw === '1' ? 'cw' : 'ccw',
        cullMode: cull === '1' ? 'front' : cull === '2' ? 'back' : 'none' },
      multisample: { count: this.samples, alphaToCoverageEnabled: (f & PSO_ALPHA_TO_COVERAGE) !== 0 },
    };
    if (this.depthFmt) {
      const test = (f & PSO_DEPTH_TEST) !== 0;
      d.depthStencil = { format: FORMATS[this.depthFmt], depthWriteEnabled: test && (f & PSO_DEPTH_WRITE) !== 0,
        depthCompare: test ? (f & PSO_REVERSE_Z ? 'greater-equal' : 'less-equal') : 'always' };
      if (f & PSO_DEPTH_BIAS) {
        d.depthStencil.depthBias = Number(bias);
        d.depthStencil.depthBiasSlopeScale = Number(slope);
        d.depthStencil.depthBiasClamp = 0;
      }
    }
    return d;
  }
  // Native sets cull mode, front face and depth bias as dynamic state. Each
  // combination other than the pipeline's own is a variant, compiled on first
  // use and kept.
  variant(key) {
    let p = this.variants.get(key);
    if (!p) {
      p = this.ctx.device.createRenderPipeline(this.descriptor(key));
      this.variants.set(key, p);
    }
    return p;
  }
}

// One frame's recording. Each method handles one opcode with the arguments
// web/hgfx_cmd_wasm.c passes, and returns a status code.
class Encoder {
  constructor(ctx, slot) {
    this.ctx = ctx;
    this.slot = slot;
    this.gpu = ctx.device.createCommandEncoder({ label: `hgfx frame ${ctx.frameId}` });
    this.cpass = null;
    this.rpass = null;
    this.pass = null;
    this.gpso = null; this.cpso = null;
    this.setRender = null; this.setCompute = null;
    this.push = new Uint8Array(MAX_PUSH_BYTES);
    this.pushDirty = true;
    this.pushUsed = 0;
    this.pushUploads = [];
    this.index = null; this.indexApplied = false;
    this.dynCull = null; this.dynCw = false; this.dynBias = 0; this.dynSlope = 0;
    this.viewport = null; this.scissor = null;
    this.ringUsed = 0;
    this.lastStored = TEX_ID_NONE; this.activeStored = TEX_ID_NONE;
    this.why = ''; this.errored = false;
  }
  bad(code, why) { this.why = why; return code; }
  close() {
    this.cpass?.end(); this.cpass = null;
    this.rpass?.end(); this.rpass = null;
  }
  buf(id) { return id > 0 && id < MAX_BUFFERS ? this.ctx.buffers[id] : null; }
  tex(id) { return id > 0 && id < MAX_TEXTURES ? this.ctx.textures[id] : null; }
  pso(id) { const p = id > 0 && id < MAX_PIPELINES ? this.ctx.pipelines[id] : null; return p && !p.pending ? p : null; }
  outsidePasses() { if (this.cpass) { this.cpass.end(); this.cpass = null; } }
  range(b, off, size) { return off >= 0 && size >= 0 && off <= b.size && size <= b.size - off; }

  barrier(flags) {
    if ((flags & 16) && this.rpass) return this.bad(ERR_INVALID_CMD, 'RENDER_TO_SAMPLED barrier inside a render pass');
    if (flags & 16) this.lastStored = TEX_ID_NONE;
    // WebGPU orders and makes visible every access between commands itself.
    return OK;
  }

  copy_buffer(src, dst, srcOff, dstOff, size) {
    const s = this.buf(src), d = this.buf(dst);
    if (!s || !d) return this.bad(ERR_INVALID_CMD, 'COPY_BUFFER names a missing buffer');
    if (size === 0) return OK;
    if (this.rpass) return this.bad(ERR_INVALID_CMD, 'COPY_BUFFER inside a render pass');
    if (!this.range(s, srcOff, size) || !this.range(d, dstOff, size)) return this.bad(ERR_INVALID_CMD, 'COPY_BUFFER range outside a buffer');
    if (srcOff % 4 || dstOff % 4 || size % 4) return this.bad(ERR_UNSUPPORTED, 'COPY_BUFFER offsets and size must be 4-byte aligned on WebGPU');
    this.outsidePasses();
    // Every buffer lives in the arena, and WebGPU forbids a copy within one GPUBuffer.
    const scratch = this.ctx._scratchBuffer(size);
    this.gpu.copyBufferToBuffer(this.ctx.arena, s.arenaOffset() + srcOff, scratch, 0, size);
    this.gpu.copyBufferToBuffer(scratch, 0, this.ctx.arena, d.arenaOffset() + dstOff, size);
    return OK;
  }

  fill_zero(dst, off, size) {
    const d = this.buf(dst);
    if (!d) return this.bad(ERR_INVALID_CMD, 'FILL_ZERO names a missing buffer');
    if (size === 0) return OK;
    if (this.rpass) return this.bad(ERR_INVALID_CMD, 'FILL_ZERO inside a render pass');
    if (!this.range(d, off, size) || off % 4 || size % 4) return this.bad(ERR_INVALID_CMD, 'FILL_ZERO range must be 4-byte aligned inside the buffer');
    this.outsidePasses();
    this.gpu.clearBuffer(this.ctx.arena, d.arenaOffset() + off, size);
    return OK;
  }

  bind_compute(id) {
    const p = this.pso(id);
    if (!p || !p.compute) return this.bad(ERR_INVALID_CMD, `BIND_COMPUTE ${id} is not a compute pipeline`);
    this.cpso = p;
    return OK;
  }

  bind_graphics(id) {
    const p = this.pso(id);
    if (!p || p.compute) return this.bad(ERR_INVALID_CMD, `BIND_GRAPHICS ${id} is not a graphics pipeline`);
    this.gpso = p;
    return OK;
  }

  push_const(_stages, offset, len, ptr) {
    this.push.set(new Uint8Array(this.ctx.decoder.memory.buffer, ptr, len), offset);
    this.pushDirty = true;
    return OK;
  }

  applyPush(pass, pso) {
    if (this.ctx.useImmediates) {
      if (this.pushDirty && pso.imm > 0) pass.setImmediates(0, this.push, 0, pso.imm);
      this.pushDirty = false;
      return;
    }
    if (!this.pushDirty || !pso.usesPush) return;
    const stride = this.ctx.pushAlign;
    const slabIndex = this.pushUsed >> 8, entry = this.pushUsed & 255;
    let slab = this.slot.pushSlabs[slabIndex];
    if (!slab) {
      const buf = this.ctx.device.createBuffer({
        label: 'hgfx_push_slab',
        size: PUSH_SLAB_ENTRIES * stride,
        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST,
      });
      const group = this.ctx.device.createBindGroup({
        layout: this.ctx.pushLayout,
        entries: [{ binding: 0, resource: { buffer: buf, offset: 0, size: MAX_PUSH_BYTES } }],
      });
      slab = { buf, group, staging: new Uint8Array(PUSH_SLAB_ENTRIES * stride) };
      this.slot.pushSlabs[slabIndex] = slab;
    }
    const off = entry * stride;
    slab.staging.set(this.push, off);
    const end = off + MAX_PUSH_BYTES;
    if (!this.pushUploads[slabIndex]) this.pushUploads[slabIndex] = { slab, end };
    else this.pushUploads[slabIndex].end = end;
    this.pushUsed++;
    pass.setBindGroup(1, slab.group, [off]);
    this.pushDirty = false;
  }

  computeReady() {
    if (this.rpass) return this.bad(ERR_INVALID_CMD, 'dispatch inside a render pass');
    if (!this.cpso) return this.bad(ERR_INVALID_CMD, 'dispatch without a compute pipeline');
    if (!this.cpass) {
      this.cpass = this.gpu.beginComputePass();
      this.cpass.setBindGroup(0, this.ctx._cmpGroupGet());
      this.setCompute = null;
    }
    if (this.setCompute !== this.cpso) {
      this.cpass.setPipeline(this.cpso.pipeline);
      this.setCompute = this.cpso;
      this.pushDirty = true;
    }
    this.applyPush(this.cpass, this.cpso);
    return OK;
  }

  dispatch(x, y, z) {
    const lim = this.ctx.device.limits.maxComputeWorkgroupsPerDimension;
    if (x > lim || y > lim || z > lim) return this.bad(ERR_INVALID_CMD, 'DISPATCH exceeds maxComputeWorkgroupsPerDimension');
    const rc = this.computeReady();
    if (rc !== OK) return rc;
    if (x && y && z) this.cpass.dispatchWorkgroups(x, y, z);
    return OK;
  }

  dispatch_indirect(id, off) {
    const b = this.buf(id);
    if (!b) return this.bad(ERR_INVALID_CMD, 'DISPATCH_INDIRECT names a missing buffer');
    if (!(b.usage & USAGE_INDIRECT)) return this.bad(ERR_INVALID_CMD, 'DISPATCH_INDIRECT buffer lacks HGFX_USAGE_INDIRECT');
    if (off % 4 || !this.range(b, off, 12)) return this.bad(ERR_INVALID_CMD, 'DISPATCH_INDIRECT arguments outside the buffer');
    if (this.rpass) return this.bad(ERR_INVALID_CMD, 'dispatch inside a render pass');
    if (!this.cpso) return this.bad(ERR_INVALID_CMD, 'dispatch without a compute pipeline');
    // The arena is bound writable in compute, and an indirect read of the
    // same GPUBuffer in that pass is a usage conflict. The arguments move to
    // this frame slot's ring between passes.
    this.outsidePasses();
    const ringIndex = this.ringUsed >> 8, entry = this.ringUsed & 255;
    if (!this.slot.rings[ringIndex]) {
      this.slot.rings[ringIndex] = this.ctx.device.createBuffer({ label: 'hgfx_dispatch_ring', size: 256 * 16,
        usage: GPUBufferUsage.INDIRECT | GPUBufferUsage.COPY_DST });
    }
    const ring = this.slot.rings[ringIndex];
    this.ringUsed++;
    this.gpu.copyBufferToBuffer(this.ctx.arena, b.arenaOffset() + off, ring, entry * 16, 12);
    const rc = this.computeReady();
    if (rc !== OK) return rc;
    this.cpass.dispatchWorkgroupsIndirect(ring, entry * 16);
    return OK;
  }

  attachment(id, what) {
    const t = this.tex(id);
    if (!t) return [null, `BEGIN_RENDER ${what} ${id} is not a texture`];
    return [t, ''];
  }

  begin_render(color, resolve, depth, flags, r, g, b, a, clearDepth, rw, rh) {
    if (this.rpass) return this.bad(ERR_INVALID_CMD, 'BEGIN_RENDER inside a render pass');
    const cl = flags & 3, cs = (flags >> 2) & 3, dl = (flags >> 4) & 3, ds = (flags >> 6) & 3;
    const loadOp = l => (l === 1 ? 'load' : 'clear'); // DONT_CARE becomes a clear: contents are undefined either way
    const desc = { colorAttachments: [] };
    let w = 0, h = 0, colorFmt = 0, depthFmt = 0, samples = 0, excluded = 0, colorTex = null;
    const fit = (tw, th, ts) => {
      if (w && (tw !== w || th !== h)) return false;
      if (samples && ts !== samples) return false;
      w = tw; h = th; samples = ts; return true;
    };
    if (color === TEX_ID_SWAPCHAIN) {
      if (!this.ctx.acquired) return this.bad(ERR_INVALID_CMD, 'BEGIN_RENDER on the swapchain without an acquired image');
      fit(this.ctx.width, this.ctx.height, 1);
      colorFmt = FORMAT_BGRA8_SRGB;
      desc.colorAttachments.push({ view: this.ctx.acquired.createView({ format: 'bgra8unorm-srgb' }),
        loadOp: loadOp(cl), storeOp: cs === 0 ? 'discard' : 'store', clearValue: [r, g, b, a] });
    } else if (color !== TEX_ID_NONE) {
      const [t, why] = this.attachment(color, 'color');
      if (!t) return this.bad(ERR_INVALID_CMD, why);
      if (!(t.uflags & TEX_RT)) return this.bad(ERR_INVALID_CMD, 'color attachment lacks HGFX_TEX_RT');
      fit(t.w, t.h, t.samples);
      colorFmt = t.fmt; colorTex = t;
      if (t.sampledSlot >= 0) excluded |= 1 << t.sampledSlot;
      const att = { view: t.attachView, loadOp: loadOp(cl), storeOp: cs === 0 ? 'discard' : 'store', clearValue: [r, g, b, a] };
      if (cs === 2 && resolve !== TEX_ID_NONE) {
        att.storeOp = 'discard';
        // WebGPU has no resolve for r32float; native resolves it.
        if (t.fmt === FORMAT_R32_FLOAT) return this.bad(ERR_UNSUPPORTED, 'R32_FLOAT is not resolvable on WebGPU');
        if (resolve === TEX_ID_SWAPCHAIN) {
          if (!this.ctx.acquired) return this.bad(ERR_INVALID_CMD, 'resolve to the swapchain without an acquired image');
          if (t.fmt !== FORMAT_BGRA8_SRGB || this.ctx.width !== t.w || this.ctx.height !== t.h) {
            return this.bad(ERR_INVALID_CMD, 'resolve source must match the swapchain format and extent');
          }
          att.resolveTarget = this.ctx.acquired.createView({ format: 'bgra8unorm-srgb' });
        } else {
          const rt = this.tex(resolve);
          if (!rt || !(rt.uflags & TEX_RT) || rt.samples !== 1 || rt.fmt !== t.fmt || rt.w !== t.w || rt.h !== t.h) {
            return this.bad(ERR_INVALID_CMD, 'resolve target must be a single-sample RT of the same format and extent');
          }
          if (rt.sampledSlot >= 0) excluded |= 1 << rt.sampledSlot;
          att.resolveTarget = rt.attachView;
        }
        if (t.samples !== 4) return this.bad(ERR_INVALID_CMD, 'resolve needs a multisampled color attachment');
      }
      desc.colorAttachments.push(att);
    }
    if (depth !== TEX_ID_NONE) {
      const [t, why] = this.attachment(depth, 'depth');
      if (!t) return this.bad(ERR_INVALID_CMD, why);
      if (!(t.uflags & TEX_DEPTH)) return this.bad(ERR_INVALID_CMD, 'depth attachment lacks HGFX_TEX_DEPTH');
      if (!fit(t.w, t.h, t.samples)) return this.bad(ERR_INVALID_CMD, 'depth and color attachments differ in extent or samples');
      if (dl === 2 && !(clearDepth >= 0 && clearDepth <= 1)) return this.bad(ERR_INVALID_CMD, 'depth clear value outside [0, 1]');
      depthFmt = t.fmt;
      desc.depthStencilAttachment = { view: t.attachView, depthLoadOp: loadOp(dl), depthStoreOp: ds === 0 ? 'discard' : 'store',
        depthClearValue: dl === 1 ? undefined : Math.min(1, Math.max(0, clearDepth)) };
    }
    if (!w) return this.bad(ERR_INVALID_CMD, 'BEGIN_RENDER without attachments');
    if ((rw && rw !== w) || (rh && rh !== h)) {
      return this.bad(ERR_UNSUPPORTED, 'a render area smaller than the attachments is not supported on WebGPU');
    }
    this.outsidePasses();
    this.rpass = this.gpu.beginRenderPass(desc);
    this.pass = { w, h, colorFmt, depthFmt, samples };
    this.rpass.setBindGroup(0, this.ctx._gfxGroup(excluded));
    this.setRender = null;
    this.indexApplied = false;
    this.pushDirty = true;
    if (this.viewport) this.applyViewport();
    if (this.scissor) this.applyScissor();
    const stored = cs === 1 ? color : cs === 2 ? resolve : TEX_ID_NONE;
    const st = stored !== TEX_ID_SWAPCHAIN ? this.tex(stored) : null;
    this.activeStored = st && (st.uflags & (TEX_SAMPLED | TEX_MEMORYLESS)) === TEX_SAMPLED ? stored : TEX_ID_NONE;
    void colorTex;
    return OK;
  }

  applyViewport() {
    const [x, y, w, h, lo, hi] = this.viewport;
    this.rpass.setViewport(x, y, w, h, lo, hi);
  }
  applyScissor() {
    const [x, y, w, h] = this.scissor, P = this.pass;
    const x0 = Math.max(0, Math.min(P.w, x)), y0 = Math.max(0, Math.min(P.h, y));
    const x1 = Math.max(x0, Math.min(P.w, x + w)), y1 = Math.max(y0, Math.min(P.h, y + h));
    this.rpass.setScissorRect(x0, y0, x1 - x0, y1 - y0);
  }

  dynamic_state(mask, x, y, w, h, sx, sy, sw, sh, cull, bias, lo, hi) {
    if (mask & 1) {
      if (!(w >= 0 && h >= 0 && x >= 0 && y >= 0) || (this.pass && (x + w > this.pass.w || y + h > this.pass.h))) {
        return this.bad(ERR_UNSUPPORTED, 'viewport outside the render target is not supported on WebGPU');
      }
      if (!(lo >= 0 && lo <= 1 && hi >= 0 && hi <= 1 && lo <= hi)) {
        return this.bad(ERR_UNSUPPORTED, 'viewport depth range must satisfy 0 <= min <= max <= 1 on WebGPU');
      }
      this.viewport = [x, y, w, h, lo, hi];
      if (this.rpass) this.applyViewport();
    }
    if (mask & 2) {
      this.scissor = [sx, sy, sw, sh];
      if (this.rpass) this.applyScissor();
    }
    if (mask & 4) {
      const cm = cull & 3;
      this.dynCull = cm === 1 ? 1 : cm === 2 ? 2 : 0;
      this.dynCw = (cull & 4) !== 0;
    }
    if (mask & 8) this.dynBias = bias;
    return OK;
  }

  bind_index(id, off, type) {
    const b = this.buf(id);
    if (!b) return this.bad(ERR_INVALID_CMD, 'BIND_INDEX names a missing buffer');
    if (!(b.usage & USAGE_INDEX)) return this.bad(ERR_INVALID_CMD, 'BIND_INDEX buffer lacks HGFX_USAGE_INDEX');
    const size = type === 1 ? 4 : 2;
    if (off % size || off > b.size) return this.bad(ERR_INVALID_CMD, 'BIND_INDEX offset is unaligned or outside the buffer');
    this.index = { b, off, size, fmt: size === 4 ? 'uint32' : 'uint16' };
    this.indexApplied = false;
    return OK;
  }

  drawReady(indexed) {
    if (!this.rpass) return this.bad(ERR_INVALID_CMD, 'draw outside a render pass');
    const p = this.gpso;
    if (!p || p.dead) return this.bad(ERR_INVALID_CMD, 'draw without a graphics pipeline');
    const P = this.pass;
    if (p.colorFmt !== P.colorFmt || p.depthFmt !== P.depthFmt || p.samples !== P.samples) {
      return this.bad(ERR_INVALID_CMD, 'graphics pipeline formats or samples differ from the render pass');
    }
    if (indexed) {
      if (!this.index || this.index.b.dead) return this.bad(ERR_INVALID_CMD, 'indexed draw without an index buffer');
      if (!this.indexApplied) {
        const { b, off, fmt } = this.index;
        this.rpass.setIndexBuffer(this.ctx.arena, fmt, b.arenaOffset() + off, b.size - off);
        this.indexApplied = true;
      }
    }
    const cull = this.dynCull ?? (p.flags & PSO_CULL_BACK ? 2 : p.flags & PSO_CULL_FRONT ? 1 : 0);
    if ((p.flags & PSO_DEPTH_BIAS) && !Number.isInteger(this.dynBias)) {
      return this.bad(ERR_UNSUPPORTED, 'WebGPU depth bias constants are integers');
    }
    const key = p.key(cull, this.dynCw, this.dynBias, this.dynSlope);
    const pipeline = p.variant(key);
    if (this.setRender !== pipeline) {
      this.rpass.setPipeline(pipeline);
      this.setRender = pipeline;
      this.pushDirty = true;
    }
    this.applyPush(this.rpass, p);
    return OK;
  }

  draw_indexed(count, instances, first, vertexOffset, firstInstance) {
    const rc = this.drawReady(true);
    if (rc !== OK) return rc;
    const { b, off, size } = this.index;
    if (first + count > (b.size - off) / size) return this.bad(ERR_INVALID_CMD, 'DRAW_INDEXED reads past the index buffer');
    this.rpass.drawIndexed(count, instances, first, vertexOffset, firstInstance);
    return OK;
  }

  draw_indexed_indirect(id, off, count, stride) {
    const b = this.buf(id);
    if (!b) return this.bad(ERR_INVALID_CMD, 'DRAW_INDEXED_INDIRECT names a missing buffer');
    if (!(b.usage & USAGE_INDIRECT)) return this.bad(ERR_INVALID_CMD, 'indirect buffer lacks HGFX_USAGE_INDIRECT');
    stride = stride || 20;
    if (off % 4 || stride % 4 || stride < 20) return this.bad(ERR_INVALID_CMD, 'indirect offset or stride is invalid');
    if (count && !this.range(b, off, (count - 1) * stride + 20)) return this.bad(ERR_INVALID_CMD, 'indirect records outside the buffer');
    const rc = this.drawReady(true);
    if (rc !== OK) return rc;
    for (let i = 0; i < count; i++) this.rpass.drawIndexedIndirect(this.ctx.arena, b.arenaOffset() + off + i * stride);
    return OK;
  }

  draw_indexed_indirect_count() {
    return this.bad(ERR_UNSUPPORTED, 'DRAW_INDEXED_INDIRECT_COUNT needs HGFX_CAP_DRAW_INDIRECT_COUNT');
  }

  end_render() {
    if (this.rpass) {
      this.rpass.end();
      this.rpass = null;
      this.pass = null;
      this.lastStored = this.activeStored;
    }
    return OK;
  }

  timestamp() { return OK; } // no timestamp pool on this backend (timing words report 0)

  copy_texture_to_buffer(texId, bufId, mipLayer, off, w, h) {
    const t = this.tex(texId), b = this.buf(bufId);
    if (!t || !b) return this.bad(ERR_INVALID_CMD, 'COPY_TEXTURE_TO_BUFFER names a missing resource');
    if (this.rpass) return this.bad(ERR_INVALID_CMD, 'COPY_TEXTURE_TO_BUFFER inside a render pass');
    const depth = t.fmt === FORMAT_D32_FLOAT;
    const mip = mipLayer & 0xFFFF, layer = mipLayer >>> 16, tb = depth ? 4 : TEXEL_BYTES[t.fmt];
    if (!(t.uflags & TEX_TRANSFER_SRC) || t.samples !== 1 || !tb) {
      return this.bad(ERR_INVALID_CMD, 'copy source must be a single-sample texture with HGFX_TEX_TRANSFER_SRC');
    }
    if (mip >= t.mips || layer >= t.layers || w > mipExtent(t.w, mip) || h > mipExtent(t.h, mip)) {
      return this.bad(ERR_INVALID_CMD, 'copy region outside the texture');
    }
    const row = w * tb;
    if (!this.range(b, off, row * h)) return this.bad(ERR_INVALID_CMD, 'copy destination outside the buffer');
    if (!w || !h) return OK;
    if (off % 4 || row % 4) return this.bad(ERR_UNSUPPORTED, 'copy rows and offset must be 4-byte aligned on WebGPU');
    this.outsidePasses();
    const src = { texture: t.gpu, mipLevel: mip, origin: { x: 0, y: 0, z: layer } };
    if (depth) {
      if (w !== mipExtent(t.w, mip) || h !== mipExtent(t.h, mip)) {
        return this.bad(ERR_INVALID_CMD, 'WebGPU depth copies require the full mip');
      }
      src.aspect = 'depth-only';
    }
    const base = b.arenaOffset() + off;
    if (row % 256 === 0) {
      this.gpu.copyTextureToBuffer(src, { buffer: this.ctx.arena, offset: base, bytesPerRow: row, rowsPerImage: h }, [w, h]);
      return OK;
    }
    // WebGPU rows are 256-byte aligned; native rows are tight. Repack per row.
    const padded = align(row, 256);
    const scratch = this.ctx._scratchBuffer(padded * h);
    this.gpu.copyTextureToBuffer(src, { buffer: scratch, offset: 0, bytesPerRow: padded, rowsPerImage: h }, [w, h]);
    for (let y = 0; y < h; y++) this.gpu.copyBufferToBuffer(scratch, y * padded, this.ctx.arena, base + y * row, row);
    return OK;
  }

  draw_sdf_decals(psoId, decals, atlas, camera, cameraOff, indexId, first, count, biasConst, biasSlope, sampler) {
    if (psoId >= MAX_PIPELINES || indexId >= MAX_BUFFERS || decals >= MAX_BUFFERS || camera >= MAX_BUFFERS || atlas >= MAX_TEXTURES) {
      return this.bad(ERR_INVALID_CMD, 'DRAW_SDF_DECALS id out of range');
    }
    const p = this.pso(psoId), ib = this.buf(indexId);
    if (!p || p.compute || !ib) return this.bad(ERR_INVALID_CMD, 'DRAW_SDF_DECALS names a missing pipeline or index buffer');
    if (count === 0) return OK;
    if (!(ib.usage & USAGE_INDEX) || ib.size < 12) return this.bad(ERR_INVALID_CMD, 'decal index buffer needs INDEX usage and 6 u16 indices');
    this.gpso = p;
    this.index = { b: ib, off: 0, size: 2, fmt: 'uint16' };
    this.indexApplied = false;
    this.push.set(new Uint8Array(new Uint32Array([decals, atlas, sampler, camera, cameraOff, first, 0, 0]).buffer), 0);
    this.pushDirty = true;
    const keep = this.dynBias;
    this.dynBias = biasConst; this.dynSlope = biasSlope;
    const rc = this.drawReady(true);
    if (rc === OK) this.rpass.drawIndexed(6, count, 0, 0, first);
    this.dynBias = 0; this.dynSlope = 0;
    void keep;
    return rc;
  }
}
