// Invalid-input classes, nonblocking frame begin, and device loss on the
// WebGPU backend. Each expected code is written by hand from the contract:
// c/hgfx_cmd.c for packet framing, c/hgfx_vulkan.c for the native code of
// each class, docs/webgpu.md for refusals that exist only on this backend.
// After every refused stream the same frame re-encodes a valid stream, whose
// pixels must equal the hand-computed clear colour, and no WebGPU
// validation error may be raised at any point.
import * as hgfx from '../../web/hgfx_webgpu.js';

const W = 16, H = 16;
const CLEAR = [0.2, 0.4, 0.6, 1.0];
const CLEAR_BYTES = [51, 102, 153, 255]; // round(c * 255)

class Cmd {
  constructor() { this.b = []; }
  u16(v) { this.b.push(v & 255, (v >> 8) & 255); return this; }
  u32(v) { for (let i = 0; i < 4; i++) this.b.push((v >>> (8 * i)) & 255); return this; }
  u64(v) { return this.u32(v % 2 ** 32).u32(Math.floor(v / 2 ** 32)); }
  f32(v) { const a = new Uint8Array(new Float32Array([v]).buffer); this.b.push(...a); return this; }
  op(op, sz) { return this.u16(op).u16(sz); }
  begin(color, flags, rw = W, rh = H, depth = hgfx.TEX_ID_NONE) {
    this.op(8, 48).u32(color).u32(hgfx.TEX_ID_NONE).u32(depth).u32(flags);
    CLEAR.forEach(c => this.f32(c));
    return this.f32(1).u16(rw).u16(rh).u32(0);
  }
  end() { return this.op(15, 8).u32(0); }
  copy(src, dst, so, d, n) { return this.op(2, 40).u32(src).u32(dst).u32(0).u64(so).u64(d).u64(n); }
  copyTex(tex, buf) { return this.op(17, 32).u32(tex).u32(buf).u32(0).u64(0).u32(W).u32(H); }
  bytes() { return new Uint8Array(this.b); }
}
// load CLEAR, store STORE, depth DONT_CARE, 1 sample
const CLEAR_STORE = 2 | (1 << 2) | (1 << 8);

export async function invalidTable(library) {
  const results = [];
  const check = (name, got, want, why = '') => {
    results.push({ name, ok: got === want, got: String(got), want: String(want), why });
  };
  let ctx = await hgfx.create({ width: W, height: H, flags: hgfx.FLAG_HEADLESS | hgfx.FLAG_VALIDATION });
  check('load shader library', await ctx.loadShaderLibrary(library), hgfx.OK, ctx.lastError);
  const setup = c => {
    const color = c.createTexture([W, H, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_RT | hgfx.TEX_TRANSFER_SRC, 1]);
    const rb = c.createBuffer(W * H * 4, hgfx.USAGE_READBACK);
    const plain = c.createBuffer(256, hgfx.USAGE_STORAGE | hgfx.USAGE_HOST_RING);
    return { color, rb, plain };
  };
  let r = setup(ctx);
  const valid = res => new Cmd().begin(res.color.id, CLEAR_STORE).end().copyTex(res.color.id, res.rb.id).bytes();
  const pixelsOk = async (c, res) => {
    const px = new Uint8Array(W * H * 4);
    const rc = await c.download(res.rb, 0, px);
    if (rc !== hgfx.OK) return `download ${rc}`;
    for (let i = 0; i < px.length; i++) if (px[i] !== CLEAR_BYTES[i % 4]) return `pixel byte ${i} = ${px[i]}`;
    return 'ok';
  };
  // Encode `bad` in a fresh frame, expect `want`, then re-encode the valid
  // stream in the same frame and check its pixels.
  const streamCase = async (name, bad, want) => {
    await ctx.frameBegin(null);
    const got = ctx.frameEncode(bad);
    check(name, got, want, got === hgfx.OK ? '' : ctx.lastError);
    check(`${name}: same frame re-encodes`, ctx.frameEncode(valid(r)), hgfx.OK, ctx.lastError);
    check(`${name}: submit`, ctx.latchAndSubmit(null, 0, null), hgfx.OK, ctx.lastError);
    check(`${name}: pixels`, await pixelsOk(ctx, r), 'ok');
  };
  const v = valid(r);
  const cat = (...parts) => { const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0)); let o = 0; for (const p of parts) { out.set(p, o); o += p.length; } return out; };

  // Framing (c/hgfx_cmd.c): the decoder refuses before any command runs.
  await streamCase('stream length not a multiple of 8', cat(v, new Uint8Array(4)), hgfx.ERR_INVALID_CMD);
  await streamCase('packet size past the stream end', new Cmd().op(8, 48).u32(0).bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('push constants past byte 128', cat(new Cmd().op(5, 48).u16(1).u16(96 | (40 << 8)).bytes(), new Uint8Array(40)), hgfx.ERR_INVALID_CMD);
  await streamCase('packet size disagrees with push length', cat(new Cmd().op(5, 16).u16(1).u16(0 | (16 << 8)).bytes(), new Uint8Array(8)), hgfx.ERR_INVALID_CMD);
  // Command classes with the native code (c/hgfx_vulkan.c).
  await streamCase('copy names a missing buffer', new Cmd().copy(4000, r.plain.id, 0, 0, 16).bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('bind compute names no pipeline', new Cmd().op(4, 8).u32(200).bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('swapchain pass without an acquired image', new Cmd().begin(hgfx.TEX_ID_SWAPCHAIN, CLEAR_STORE).end().bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('render-to-sampled barrier inside a pass', new Cmd().begin(r.color.id, CLEAR_STORE).op(1, 24).u32(16).u32(0).u32(0).u32(0).u32(0).end().bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('indirect count without the capability', new Cmd().begin(r.color.id, CLEAR_STORE).op(14, 40).u32(r.plain.id).u64(0).u32(r.plain.id).u32(1).u64(0).u32(20).u32(0).end().bytes(), hgfx.ERR_UNSUPPORTED);
  await streamCase('depth attachment names no texture', new Cmd().begin(r.color.id, CLEAR_STORE, W, H, 3000).end().bytes(), hgfx.ERR_INVALID_CMD);
  // Classes Vulkan leaves to its validation layer; the browser must never
  // see an invalid command buffer, so the host refuses them (docs/webgpu.md).
  await streamCase('indexed draw outside a pass', new Cmd().op(12, 24).u32(6).u32(1).u32(0).u32(0).u32(0).bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('fill not 4-byte aligned', new Cmd().op(3, 24).u32(r.plain.id).u64(2).u64(8).bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('copy range past the buffer', new Cmd().copy(r.plain.id, r.plain.id, 0, 200, 64).bytes(), hgfx.ERR_INVALID_CMD);
  await streamCase('copy texture without TRANSFER_SRC', (() => {
    const t = ctx.createTexture([W, H, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_RT, 1]);
    return new Cmd().copyTex(t.id, r.rb.id).bytes();
  })(), hgfx.ERR_INVALID_CMD);
  await streamCase('render area smaller than the target', new Cmd().begin(r.color.id, CLEAR_STORE, 8, 8).end().bytes(), hgfx.ERR_UNSUPPORTED);
  await streamCase('copy not 4-byte aligned', new Cmd().copy(r.plain.id, r.plain.id, 0, 64, 6).bytes(), hgfx.ERR_UNSUPPORTED);

  // API classes (c/hgfx_vulkan.c).
  check('latch with no frame', ctx.latchAndSubmit(null, 0, null), hgfx.ERR_INVALID_ARG);
  await ctx.frameBegin(null);
  check('latch before encode', ctx.latchAndSubmit(null, 0, null), hgfx.ERR_INVALID_ARG);
  check('begin while a frame is active', ctx.tryFrameBegin(null), hgfx.ERR_INVALID_ARG);
  check('blocking begin while a frame is active', await ctx.frameBegin(null), hgfx.ERR_INVALID_ARG);
  ctx.frameEncode(v);
  check('latch into a device-only buffer', ctx.latchAndSubmit(ctx.createBuffer(64, hgfx.USAGE_DEVICE_ONLY), 0, new Float32Array(4)), hgfx.ERR_INVALID_ARG);
  check('latch after refused latch', ctx.latchAndSubmit(r.plain, 0, new Float32Array(4)), hgfx.OK);
  check('upload past the buffer end', ctx.upload(r.plain, 250, new Uint8Array(8)), hgfx.ERR_INVALID_ARG);
  check('upload at an unaligned offset', ctx.upload(r.plain, 2, new Uint8Array(4)), hgfx.ERR_UNSUPPORTED);
  check('upload of an unaligned length mid-buffer', ctx.upload(r.plain, 0, new Uint8Array(6)), hgfx.ERR_UNSUPPORTED);
  const odd = ctx.createBuffer(254, hgfx.USAGE_STORAGE | hgfx.USAGE_HOST_RING);
  check('upload of an unaligned tail at the buffer end', ctx.upload(odd, 248, new Uint8Array([1, 2, 3, 4, 5, 6])), hgfx.OK, ctx.lastError);
  const tail = new Uint8Array(6);
  await ctx.readback(odd, 248, tail);
  check('unaligned tail bytes', tail.join(), '1,2,3,4,5,6');
  check('download from a non-READBACK buffer', await ctx.download(r.plain, 0, new Uint8Array(4)), hgfx.ERR_INVALID_ARG);
  const st = ctx.createTexture([4, 4, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_SAMPLED, 1]);
  check('texture upload between frames', ctx.uploadTexture(st, 0, 0, new Uint8Array(64)), hgfx.OK, ctx.lastError);
  await ctx.frameBegin(null);
  check('texture upload during a frame', ctx.uploadTexture(st, 0, 0, new Uint8Array(64)), hgfx.ERR_INVALID_ARG);
  ctx.frameEncode(v); ctx.latchAndSubmit(null, 0, null);
  st.destroy();
  const sampled = [];
  for (let i = 0; i < 9; i++) sampled.push(ctx.createTexture([4, 4, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_SAMPLED, 1]));
  check('ninth live sampled texture', sampled[8] === null, true, ctx.lastError);
  sampled[0].destroy();
  check('sampled slot reused after destroy', ctx.createTexture([4, 4, 1, 1, hgfx.FORMAT_RGBA8_UNORM, hgfx.TEX_SAMPLED, 1]) !== null, true, ctx.lastError);
  check('valid ui pipeline', (await ctx.createGraphicsPipeline('vs_ui', 'fs_ui', [0, 1, 0, 1, 1, 20])) !== null, true, ctx.lastError);
  check('unknown pipeline flag bits', await ctx.createGraphicsPipeline('vs_ui', 'fs_ui', [0, 1, 0, 1, 1 | (1 << 12), 20]), null);

  // Nonblocking begin: a slot is busy until its submission completes, which
  // cannot happen inside the current task.
  await ctx.waitIdle();
  for (let f = 0; f < 2; f++) {
    check(`try begin with slot ${f} idle`, ctx.tryFrameBegin(null), hgfx.OK, ctx.lastError);
    ctx.frameEncode(v);
    ctx.latchAndSubmit(null, 0, null);
  }
  check('try begin while both slots are on the GPU', ctx.tryFrameBegin(null), hgfx.STATUS_BUSY);
  check('blocking begin waits for the slot', await ctx.frameBegin(null), hgfx.OK, ctx.lastError);
  ctx.frameEncode(v); ctx.latchAndSubmit(null, 0, null);
  check('pixels after busy frames', await pixelsOk(ctx, r), 'ok');
  check('validation errors before loss', ctx.validationErrorCount(), 0, ctx.validationErrors[0] || '');

  // Device loss and recovery: every call on the lost context reports it,
  // and a new context renders the same pixels.
  const old = { ctx, r };
  await ctx.frameBegin(null);
  ctx.frameEncode(v);
  ctx.forceLoss();
  await ctx.device.lost;
  check('latch after loss', ctx.latchAndSubmit(null, 0, null), hgfx.ERR_DEVICE_LOST);
  check('begin after loss', ctx.tryFrameBegin(null), hgfx.ERR_DEVICE_LOST);
  check('upload after loss', ctx.upload(r.plain, 0, new Uint8Array(4)), hgfx.ERR_DEVICE_LOST);
  check('wait idle after loss', await ctx.waitIdle(), hgfx.ERR_DEVICE_LOST);
  check('create buffer after loss', ctx.createBuffer(64, hgfx.USAGE_STORAGE), null);
  ctx = await hgfx.create({ width: W, height: H, flags: hgfx.FLAG_HEADLESS | hgfx.FLAG_VALIDATION });
  r = setup(ctx);
  await ctx.frameBegin(null);
  check('recovered context encodes', ctx.frameEncode(valid(r)), hgfx.OK, ctx.lastError);
  check('recovered context submits', ctx.latchAndSubmit(null, 0, null), hgfx.OK, ctx.lastError);
  check('recovered context pixels', await pixelsOk(ctx, r), 'ok');
  check('old buffer on the new context', ctx.upload(old.r.plain, 0, new Uint8Array(4)), hgfx.ERR_INVALID_ARG);
  check('validation errors after recovery', ctx.validationErrorCount(), 0, ctx.validationErrors[0] || '');

  try { await canvasCases(check); } catch (e) { check('canvas cases', String(e.stack), 'no exception'); }

  let hdr = 'resolved';
  try { await hgfx.create({ width: W, height: H, flags: hgfx.FLAG_HEADLESS | hgfx.FLAG_HDR }); } catch (e) { hdr = e.code; }
  check('HDR context', hdr, hgfx.ERR_UNSUPPORTED);
  void library;
  ctx.destroy();
  return results;
}

async function canvasCases(check) {
  // Canvas: the swapchain is bgra8unorm viewed as sRGB (HGFX_FORMAT_BGRA8_SRGB),
  // so the clear colour lands sRGB-encoded: 0.2, 0.4, 0.6 -> 124, 170, 203.
  // A CSS resize reaches the context through its ResizeObserver.
  const canvas = document.createElement('canvas');
  canvas.width = 32; canvas.height = 24;
  canvas.style.width = '32px'; canvas.style.height = '24px';
  document.body.appendChild(canvas);
  const cc = await hgfx.create({ canvas, flags: 0 });
  const frame = () => new Cmd().begin(hgfx.TEX_ID_SWAPCHAIN, CLEAR_STORE, 0, 0).end().bytes();
  const info = new Uint32Array(6);
  cc.surfaceInfo(info);
  check('canvas surface extent', `${info[0]}x${info[1]}`, '32x24');
  check('canvas has no HEADLESS cap', info[5] & hgfx.CAP_HEADLESS, 0);
  const raf = () => new Promise(res => requestAnimationFrame(() => res()));
  // A WebGPU canvas is readable until the browser presents it, so the
  // pixels are copied in the task that submits the frame.
  const snap = (w, h) => {
    const c2 = document.createElement('canvas'); c2.width = w; c2.height = h;
    const g = c2.getContext('2d'); g.drawImage(canvas, 0, 0);
    const px = g.getImageData(0, 0, w, h).data, want = [124, 170, 203, 255];
    for (let i = 0; i < px.length; i++) if (Math.abs(px[i] - want[i % 4]) > 1) return `byte ${i} = ${px[i]}`;
    return 'ok';
  };
  check('canvas frame begins', await cc.frameBegin(null), hgfx.OK, cc.lastError);
  check('swapchain pass encodes', cc.frameEncode(frame()), hgfx.OK, cc.lastError);
  check('swapchain frame submits', cc.latchAndSubmit(null, 0, null), hgfx.OK, cc.lastError);
  check('canvas pixels', snap(32, 24), 'ok');
  check('presented frame completes', await cc.waitIdle(), hgfx.OK, cc.lastError);
  canvas.style.width = '40px'; canvas.style.height = '30px';
  await raf(); await raf();
  check('try begin after a resize', cc.tryFrameBegin(null), hgfx.STATUS_RECREATE);
  check('blocking begin applies the resize', await cc.frameBegin(null), hgfx.STATUS_RESIZED);
  cc.surfaceInfo(info);
  check('surface extent after resize', `${info[0]}x${info[1]}`, '40x30');
  check('begin after the resize', await cc.frameBegin(null), hgfx.OK, cc.lastError);
  check('resized swapchain pass encodes', cc.frameEncode(frame()), hgfx.OK, cc.lastError);
  check('resized frame submits', cc.latchAndSubmit(null, 0, null), hgfx.OK, cc.lastError);
  check('resized canvas pixels', snap(40, 30), 'ok');
  check('resized frame completes', await cc.waitIdle(), hgfx.OK, cc.lastError);
  check('canvas validation errors', cc.validationErrorCount(), 0, cc.validationErrors[0] || '');
  cc.destroy();
  canvas.remove();

}
