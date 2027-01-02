import { createDirectPipeline } from '../../web/hgfx_webgpu.js';

const view = new DataView(new ArrayBuffer(4));
function f16(word) { view.setUint16(0, word); return view.getFloat16(0); }
function f32(word) { view.setUint32(0, word); return view.getFloat32(0); }
function bits16(x) {
  if (Number.isNaN(x)) return 0x7e00;
  view.setFloat16(0, x);
  return view.getUint16(0);
}
function bits32(x) {
  if (Number.isNaN(x)) return 0x7fc00000;
  view.setFloat32(0, x);
  return view.getUint32(0);
}

function inputs() {
  const words = [];
  const both = word => words.push(word, word | 0x80000000);
  for (const word of [0, 1, 0x007fffff, 0x00800000, 0x477fe000,
    0x7f7fffff, 0x7f800000, 0x7f800001, 0x7fc00000, 0x7fffffff]) both(word);
  for (let i = 0; i < 0x7c00; i++) {
    const tie = bits32(i === 0x7bff ? 65520 : (f16(i) + f16(i + 1)) / 2);
    both(tie - 1);
    both(tie);
    both(tie + 1);
  }
  // An odd multiplier visits every encoding in the upper lane in another order.
  for (let i = 0; i < 65536; i++) words.push(i | ((19 * i + 1) << 16));
  return new Uint32Array(words);
}

const clamp = (x, max) => Math.max(-max, Math.min(max, x));
const max32 = f32(0x7f7fffff);
const rounded = word => bits32(f16(bits16(f32(word))));
const saturated = word => bits32(f16(bits16(clamp(f32(word), 65504))));
const checks = [
  ['bits32', word => bits32(f32(word))],
  ['narrow', rounded],
  ['explicit narrow', rounded],
  ['saturating', saturated],
  ['explicit saturating', saturated],
  ['saturating f16 identity', word => bits32(clamp(f16(word), 65504))],
  ['saturating f32 identity', word => bits32(clamp(f32(word), max32))],
  ['packed', word => (bits16(f16(word)) | (bits16(f16(word >>> 16)) << 16)) >>> 0],
];

export async function precisionProbe(device, linked) {
  if (linked?.compute?.stage !== 'map' || linked.compute.entry !== 'observe') throw Error('Expected observe map');
  const pipeline = await createDirectPipeline(device, { linked });
  const words = inputs(), width = linked.compute.workgroup[0];
  const length = Math.ceil(words.length / width) * width, size = length * 4;
  if (length === words.length) throw Error('Expected a partial final workgroup');
  const poison = new Uint32Array(length).fill(0xffffffff);
  const owned = [];
  function make(usage) {
    const buffer = device.createBuffer({ size, usage });
    owned.push(buffer);
    return buffer;
  }
  try {
    const table = make(GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST);
    const output = make(GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC);
    const copy = make(GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
    device.queue.writeBuffer(table, 0, words);
    for (const [kind, [name, expected]] of checks.entries()) {
      device.queue.writeBuffer(output, 0, poison);
      const args = { table, kind, map_output: output, map_count: words.length };
      await pipeline.submit({ args }, (encoder, dispatch) => {
        const pass = encoder.beginComputePass();
        dispatch(pass);
        pass.end();
        encoder.copyBufferToBuffer(output, 0, copy, 0, size);
      });
      await copy.mapAsync(GPUMapMode.READ);
      const actual = new Uint32Array(copy.getMappedRange());
      for (let i = 0; i < length; i++) {
        const want = i < words.length ? expected(words[i]) : poison[i];
        if (actual[i] !== want) {
          const input = i < words.length ? '0x' + words[i].toString(16) : 'tail';
          throw Error(`${name}[${i}] ${input} got 0x${actual[i].toString(16)}, expected 0x${want.toString(16)}`);
        }
      }
      copy.unmap();
    }
    return { inputs: words.length, tail: length - words.length, checks: checks.map(([name]) => name) };
  } finally {
    for (const buffer of owned) buffer.destroy();
  }
}
