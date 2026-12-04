// Replays a native call trace (tests/c/hgfx_trace.h) through web/hgfx_webgpu.js
// and compares every return code, resource ID and readback with the native run.
import * as hgfx from '../../web/hgfx_webgpu.js';

const hex = s => {
  const out = new Uint8Array(s.length / 2);
  for (let i = 0; i < out.length; i++) out[i] = parseInt(s.substr(i * 2, 2), 16);
  return out;
};

// Readback comparison. Rasterization, depth and blending are exact across
// conforming implementations at one sample per pixel up to rounding of the
// final unorm conversion, so each byte may differ by 1. Multisampled
// coverage (sample positions, alpha-to-coverage dithering) is
// implementation-defined: those readbacks are compared per pixel with a
// bounded count of pixels allowed to differ by more.
function compare(expect, got, rec) {
  let worst = 0, over = 0, firstBad = -1;
  const pixels = Math.floor(expect.length / 4) || 1;
  for (let i = 0; i < expect.length; i += 4) {
    let px = 0;
    for (let c = 0; c < 4 && i + c < expect.length; c++) px = Math.max(px, Math.abs(expect[i + c] - got[i + c]));
    worst = Math.max(worst, px);
    if (px > 1) { over++; if (firstBad < 0) firstBad = i / 4; }
  }
  const allowed = rec.msaa ? Math.ceil(pixels * 0.02) : 0;
  return { ok: over <= allowed, worst, over, allowed, pixels, firstBad };
}

// Variants rewrite each command stream into one that must render the same
// bytes, so the native readbacks stay the oracle:
//   dispatch_indirect: DISPATCH(x, y, z) becomes DISPATCH_INDIRECT reading
//     (x, y, z) from the tail of an HGFX_USAGE_INDIRECT buffer.
//   split_push: each PUSH_CONST longer than 16 bytes becomes two packets,
//     the second at offset +16.
function rewrite(variant, cmd, ctx) {
  if (!variant) return cmd;
  const dv = new DataView(cmd.buffer, cmd.byteOffset, cmd.byteLength);
  const parts = [];
  for (let o = 0; o + 8 <= cmd.length;) {
    const op = dv.getUint16(o, true), sz = dv.getUint16(o + 2, true);
    if (sz < 8 || o + sz > cmd.length) { parts.push(cmd.slice(o)); break; }
    const pkt = cmd.slice(o, o + sz);
    const pv = new DataView(pkt.buffer);
    if (variant === 'dispatch_indirect' && op === 6) {
      const ind = ctx.buffers.find(b => b && (b.usage & hgfx.USAGE_INDIRECT) && b.size >= 64);
      if (!ind) throw new Error('dispatch_indirect variant needs an INDIRECT buffer of 64 bytes');
      const args = new Uint32Array([pv.getUint32(4, true), pv.getUint32(8, true), pv.getUint32(12, true), 0]);
      if (ctx.upload(ind, ind.size - 16, args) !== hgfx.OK) throw new Error(ctx.lastError);
      pv.setUint16(0, 7, true);
      pv.setUint32(4, ind.id, true);
      pv.setBigUint64(8, BigInt(ind.size - 16), true);
      parts.push(pkt);
    } else if (variant === 'split_push' && op === 5 && pkt[7] > 16) {
      const off = pkt[6], len = pkt[7];
      const mk = (o2, l2, from) => {
        const q = new Uint8Array(8 + Math.ceil(l2 / 8) * 8);
        const qv = new DataView(q.buffer);
        qv.setUint16(0, 5, true); qv.setUint16(2, q.length, true); qv.setUint16(4, pv.getUint16(4, true), true);
        q[6] = o2; q[7] = l2; q.set(pkt.subarray(8 + from, 8 + from + l2), 8);
        return q;
      };
      parts.push(mk(off + 16, len - 16, 16), mk(off, 16, 0)); // second half first: offsets must land independently
    } else {
      parts.push(pkt);
    }
    o += sz;
  }
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let at = 0;
  for (const p of parts) { out.set(p, at); at += p.length; }
  return out;
}

// `refusals` lists lastError texts of documented WebGPU refusals
// (docs/webgpu.md#refusals) that this trace is expected to hit where native
// returned OK. Such a frame is closed with an empty stream and its readbacks
// are skipped. Each listed refusal must occur.
export async function replay(trace, library, variant = null, refusals = []) {
  const handles = [null];
  const log = [];
  const failures = [];
  let ctx = null;
  let msaaFrame = false;
  let refusedFrame = false;
  const refusedSeen = new Set();
  const fail = (i, rec, why) => failures.push({ line: i + 1, op: rec.op, why });
  for (let i = 0; i < trace.length; i++) {
    const rec = trace[i];
    const h = n => handles[n] ?? null;
    let got;
    switch (rec.op) {
      case 'create':
        try {
          ctx = await hgfx.create({ width: rec.width, height: rec.height, flags: rec.flags });
          handles.push(ctx);
          const rc = await ctx.loadShaderLibrary(library);
          if (rc !== hgfx.OK) fail(i, rec, `loadShaderLibrary ${rc}: ${ctx.lastError}`);
        } catch (e) {
          fail(i, rec, `create threw ${e.code}: ${e.message}`);
          return { failures, log };
        }
        continue;
      case 'surface_info': {
        const out = new Uint32Array(6);
        got = ctx.surfaceInfo(out);
        if (out[4] !== hgfx.BACKEND_WEBGPU || !(out[5] & hgfx.CAP_HEADLESS)) fail(i, rec, `surface info ${[...out]}`);
        break;
      }
      case 'create_compute_pipeline':
      case 'create_graphics_pipeline': {
        const fn = n => library.manifest.entries[n]?.entry ?? `missing:${n}`;
        const p = rec.op === 'create_compute_pipeline'
          ? await ctx.createComputePipeline(fn(rec.entry), rec.spec, rec.push)
          : await ctx.createGraphicsPipeline(fn(rec.vs), fn(rec.fs), rec.desc);
        handles.push(p);
        if (!p !== !rec.ret) fail(i, rec, `pipeline ${p ? 'created' : 'refused: ' + ctx.lastError}`);
        else if (p && p.id !== rec.id) fail(i, rec, `pipeline id ${p.id}, native ${rec.id}`);
        continue;
      }
      case 'create_buffer':
      case 'create_texture': {
        const r = rec.op === 'create_buffer' ? ctx.createBuffer(rec.size, rec.usage) : ctx.createTexture(rec.desc);
        handles.push(r);
        if (!r !== !rec.ret) fail(i, rec, `${r ? 'created' : 'refused: ' + ctx.lastError}`);
        else if (r && r.id !== rec.id) fail(i, rec, `id ${r.id}, native ${rec.id}`);
        continue;
      }
      case 'upload': got = ctx.upload(h(rec.dst), rec.off, hex(rec.data)); break;
      case 'upload_texture': got = ctx.uploadTexture(h(rec.dst), rec.mip, rec.layer, hex(rec.data)); break;
      case 'frame_begin': got = await ctx.frameBegin(new Float64Array(7)); msaaFrame = false; refusedFrame = false; break;
      case 'frame_encode': {
        const cmd = rewrite(variant, hex(rec.cmd), ctx);
        msaaFrame = usesMultisample(cmd, handles, ctx);
        got = ctx.frameEncode(cmd);
        const why = got === hgfx.ERR_UNSUPPORTED && rec.ret === hgfx.OK ? refusals.find(r => ctx.lastError.includes(r)) : undefined;
        if (why !== undefined) {
          refusedSeen.add(why);
          refusedFrame = true;
          log.push({ line: i + 1, op: rec.op, refused: ctx.lastError });
          got = ctx.frameEncode(new Uint8Array(0));
        }
        break;
      }
      case 'latch_and_submit': {
        const d = hex(rec.data);
        got = ctx.latchAndSubmit(h(rec.camera), rec.off, new Float32Array(d.buffer, 0, d.length / 4));
        break;
      }
      case 'wait_idle': got = await ctx.waitIdle(); break;
      case 'download':
      case 'readback': {
        const dst = new Uint8Array(rec.len);
        got = rec.op === 'download' ? await ctx.download(h(rec.src), rec.off, dst) : await ctx.readback(h(rec.src), rec.off, dst);
        if (refusedFrame) {
          log.push({ line: i + 1, op: rec.op, skipped: 'frame refused' });
        } else if (got === hgfx.OK && rec.ret === hgfx.OK) {
          const c = compare(hex(rec.expect), dst, { msaa: msaaFrame });
          log.push({ line: i + 1, op: rec.op, msaa: msaaFrame, ...c });
          if (!c.ok) fail(i, rec, `readback differs: ${c.over} of ${c.pixels} pixels by >1 (allowed ${c.allowed}), worst ${c.worst}, first at ${c.firstBad}`);
        }
        break;
      }
      case 'destroy_buffer': case 'destroy_texture': case 'destroy_pipeline':
        got = h(rec.h)?.destroy() ?? hgfx.ERR_INVALID_ARG; break;
      case 'destroy': got = ctx.destroy(); break;
      default: fail(i, rec, 'unknown op'); continue;
    }
    if (got !== rec.ret) fail(i, rec, `returned ${got}, native ${rec.ret}${got !== hgfx.OK ? ': ' + ctx.lastError : ''}`);
  }
  for (const r of refusals) if (!refusedSeen.has(r)) failures.push({ op: 'refusal', why: `expected refusal never occurred: ${r}` });
  const errors = ctx ? ctx.validationErrors.slice() : [];
  for (const e of errors) failures.push({ op: 'webgpu', why: e.split('\n')[0] });
  const ai = ctx?.adapter.info;
  return { failures, log, adapter: ai ? { vendor: ai.vendor, architecture: ai.architecture, device: ai.device, description: ai.description } : null };
}

// True when a frame renders into a multisampled target (see compare()).
function usesMultisample(cmd, handles, ctx) {
  const dv = new DataView(cmd.buffer, cmd.byteOffset, cmd.byteLength);
  for (let o = 0; o + 8 <= cmd.length;) {
    const op = dv.getUint16(o, true), sz = dv.getUint16(o + 2, true);
    if (sz < 8) break;
    if (op === 8 && ((dv.getUint32(o + 16, true) >> 8) & 0xFF) > 1) return true; // BEGIN_RENDER samples
    if (op === 8) {
      const t = ctx.textures[dv.getUint32(o + 4, true)];
      if (t && t.samples > 1) return true;
    }
    o += sz;
  }
  void handles;
  return false;
}
