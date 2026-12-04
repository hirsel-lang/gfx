// Input fixture: a canvas context that WebDriver drives with trusted pointer
// and key actions (tests/web/run_replay.py). The oracle is the action script.
import * as hgfx from '../../web/hgfx_webgpu.js';

let ctx = null;

export async function inputSetup() {
  const canvas = document.createElement('canvas');
  canvas.id = 'hgfx-input';
  canvas.style.cssText = 'position:fixed;left:20px;top:20px;width:200px;height:150px';
  canvas.width = 200; canvas.height = 150;
  document.body.appendChild(canvas);
  ctx = await hgfx.create({ canvas });
  const meta = new BigUint64Array(3);
  ctx.pollPointerSamples(new Uint8Array(0), meta);
  return { epoch: Number(meta[1]), flags: Number(meta[2]), focus: document.hasFocus() };
}

const decodeSamples = (buf, n) => {
  const dv = new DataView(buf.buffer), out = [];
  for (let i = 0; i < n; i++) {
    const o = i * hgfx.POINTER_SAMPLE_BYTES;
    out.push({ kind: dv.getUint32(o, true), flags: dv.getUint32(o + 4, true), code: dv.getUint32(o + 8, true),
      value: dv.getUint32(o + 12, true), epoch: Number(dv.getBigUint64(o + 16, true)),
      time_ns: Number(dv.getBigUint64(o + 24, true)), dx: Number(dv.getBigInt64(o + 32, true)),
      dy: Number(dv.getBigInt64(o + 40, true)) });
  }
  return out;
};

const decodeEvents = (buf, n) => {
  const dv = new DataView(buf.buffer), out = [];
  for (let i = 0; i < n; i++) {
    const o = i * hgfx.INPUT_EVENT_BYTES;
    out.push({ kind: dv.getUint16(o, true), code: dv.getUint32(o + 4, true), value: dv.getUint32(o + 8, true),
      time_ms: dv.getUint32(o + 12, true) });
  }
  return out;
};

/** Drains everything the actions produced. `cap` limits one poll to that many samples. */
export function inputDrain(cap = 4096) {
  const samples = [], meta = new BigUint64Array(3);
  const buf = new Uint8Array(cap * hgfx.POINTER_SAMPLE_BYTES);
  let polls = 0, n;
  do { n = ctx.pollPointerSamples(buf, meta); samples.push(...decodeSamples(buf, n)); polls++; } while (n === cap);
  const ebuf = new Uint8Array(1024 * hgfx.INPUT_EVENT_BYTES);
  const raw = new BigInt64Array(6);
  const ne = ctx.pollInput(ebuf, raw);
  return { samples, polls, events: decodeEvents(ebuf, ne), raw: [...raw].map(Number),
    meta: { dropped: Number(meta[0]), epoch: Number(meta[1]), flags: Number(meta[2]) } };
}

/** Overflow: `n` synthetic moves of 1..n pixels in one task; the queue keeps the newest 512. */
export function inputFlood(n, cap = 4096) {
  const c = document.getElementById('hgfx-input');
  for (let i = 1; i <= n; i++) c.dispatchEvent(new PointerEvent('pointermove', { movementX: i, movementY: -i, bubbles: true }));
  return inputDrain(cap);
}

export function inputLock() {
  const rc = ctx.setCursorLocked(1);
  return new Promise(res => setTimeout(() => res({ rc, locked: document.pointerLockElement?.id ?? null }), 300));
}

export function inputUnlock() {
  const rc = ctx.setCursorLocked(0);
  return new Promise(res => setTimeout(() => res({ rc, locked: document.pointerLockElement?.id ?? null }), 300));
}
