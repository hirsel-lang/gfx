import { locationKernels, measureLocations } from '../../bench/web/locations.js';

export async function locationProbe(device, products) {
  const kernels = await locationKernels(device, products);
  const texture = new TextEncoder().encode('abc\r\n羊😀\0\n\n\rX');
  const malformed = new Uint8Array([0x0a, 0x80, 0xc0, 0x0a, 0xff, 0, 0xf0, 0x80, 0x0a]);
  const pairs = new Uint8Array(2 * 65536);
  for (let i = 0; i < 65536; i++) {
    pairs[i * 2] = i >>> 8;
    pairs[i * 2 + 1] = i & 255;
  }
  const sources = [texture, malformed, pairs, new Uint8Array(257), new Uint8Array(129).fill(10)];
  for (const n of [0, 1, 2, 3, 4, 5, 31, 32, 33, 63, 64, 65, 2016, 2047, 2048, 2049, 4097]) {
    const bytes = new Uint8Array(n);
    for (let i = 0; i < n; i++) bytes[i] = texture[i % texture.length];
    if (n) bytes[n - 1] = 10;
    sources.push(bytes);
  }
  const checked = [];
  for (const bytes of sources) {
    // Every byte boundary in reverse order, then duplicate zero and EOF.
    const offsets = Uint32Array.from({ length: bytes.length + 3 },
      (_, i) => i <= bytes.length ? bytes.length - i : i === bytes.length + 1 ? 0 : bytes.length);
    const result = await measureLocations(device, kernels, bytes, offsets, { cycles: 0 });
    checked.push({ size: bytes.length, queries: result.queries, steps: result.steps });
  }
  const sparse = new Uint8Array(8388673);
  const edges = [sparse.length, 0, sparse.length];
  for (const level of [2048, 131072, 8388608]) {
    sparse[level - 1] = sparse[level + 32] = 10;
    for (let offset = level - 65; offset <= level + 65; offset++) edges.push(offset);
  }
  const deep = await measureLocations(device, kernels, sparse, new Uint32Array(edges), { cycles: 0 });
  if (deep.steps !== 5) throw Error('Expected three prefix levels between classification and lookup');
  checked.push({ size: sparse.length, queries: deep.queries, steps: deep.steps });
  for (const bad of [new Uint32Array(), new Uint32Array([0, texture.length + 1]), new Uint32Array([0xffffffff])]) {
    const rejected = await measureLocations(device, kernels, texture, bad, { cycles: 0 })
      .then(() => false, err => err instanceof RangeError);
    if (!rejected) throw Error('Invalid byte offset reached the encoder');
  }
  return checked;
}
