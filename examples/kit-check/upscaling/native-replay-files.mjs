// CPU-only conversion to the browser replay's file and picture protocol.
import assert from 'node:assert/strict';
import { copyFileSync, readFileSync, readdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { display, half, picture, png, recorded, rgba16 } from './compare.mjs';
import { ReplayExports } from './replay-files.mjs';

const stem = frame => String(frame).padStart(4, '0');
export function sequenceNames(directory, sequence = '') {
  const names = readdirSync(directory, { withFileTypes: true }).filter(entry => entry.isDirectory() &&
    (!sequence || sequence === entry.name) && readdirSync(join(directory, entry.name)).some(name => name.endsWith('.rsup')))
    .map(entry => entry.name).sort();
  assert.ok(names.length, 'no recorded sequences matched');
  for (const name of names) assert.match(name, /^[a-z][a-z0-9-]{0,79}$/, 'invalid sequence name');
  return names;
}
export function frameFiles(directory) {
  const files = readdirSync(directory).filter(name => name.endsWith('.rsup')).sort();
  assert.ok(files.length > 0 && files.length <= 240, 'sequence needs 1..240 frames');
  assert.deepEqual(files, files.map((_, i) => `${stem(i + 1)}.rsup`), 'frames must be contiguous from 0001');
  return files;
}
// Used only for the matching three diagnostic captures, never as graph input.
export function bilinearPicture(bytes) {
  const { width, height, rw, rh } = recorded(bytes);
  const jitter = [bytes.readFloatLE(52), bytes.readFloatLE(56)];
  const result = new Float64Array(width * height * 3);
  const load = (x, y, c) => half(bytes.readUInt16LE(92 + 8 * (Math.max(0, Math.min(rh - 1, y)) * rw + Math.max(0, Math.min(rw - 1, x))) + 2 * c));
  const lerp = (a, b, t) => a + (b - a) * t;
  for (let y = 0; y < height; ++y) for (let x = 0; x < width; ++x) {
    const fx = (x + .5) * rw / width + jitter[0] - .5, fy = (y + .5) * rh / height + jitter[1] - .5;
    const ix = Math.floor(fx), iy = Math.floor(fy), tx = fx - ix, ty = fy - iy;
    for (let c = 0; c < 3; ++c)
      result[3 * (y * width + x) + c] = display(lerp(lerp(load(ix, iy, c), load(ix + 1, iy, c), tx), lerp(load(ix, iy + 1, c), load(ix + 1, iy + 1, c), tx), ty));
  }
  return result;
}
function identity(value) {
  assert.ok(value && typeof value === 'object', 'adapter identity is missing');
  for (const key of ['vendorId', 'deviceId', 'subSysId', 'revision'])
    assert.ok(Number.isInteger(value[key]) && value[key] >= 0 && value[key] <= 0xffffffff, `invalid adapter ${key}`);
  assert.ok(Number.isInteger(value.luid?.low) && value.luid.low >= 0 && value.luid.low <= 0xffffffff, 'invalid adapter LUID low');
  assert.ok(Number.isInteger(value.luid?.high) && value.luid.high >= -0x80000000 && value.luid.high <= 0x7fffffff, 'invalid adapter LUID high');
  return value;
}
export function sameAdapter(native, reference) {
  assert.equal(reference.backend, 'Direct3D12', 'reference backend');
  assert.equal(reference.mode, 'runtime', 'comparison requires the signed runtime');
  assert.equal(reference.expectedVersion, '3.1.6', 'comparison requires AMD FSR 3.1.6');
  assert.ok(typeof reference.provider?.name === 'string' && reference.provider.name.length > 0, 'selected AMD provider is missing');
  assert.equal(native.adapter, reference.adapter, 'adapter names differ');
  assert.equal(typeof reference.softwareAdapter, 'boolean', 'reference adapter kind is missing');
  assert.equal(native.softwareAdapter, reference.softwareAdapter, 'adapter kinds differ');
  // A LUID names one card in one session of Windows. The software adapter may
  // draw the two sides on different computers; a graphics card may not.
  const kind = value => { const { luid, ...rest } = identity(value); return native.softwareAdapter ? rest : { ...rest, luid }; };
  assert.deepEqual(kind(native.adapterIdentity), kind(reference.adapterIdentity), 'adapter identities differ');
}
export function exportReplay(raw, output) {
  const exports = new ReplayExports(output, false);
  const names = sequenceNames(raw), rows = [];
  let common;
  for (const sequence of names) {
    const folder = join(raw, sequence), files = frameFiles(folder);
    const native = JSON.parse(readFileSync(join(folder, 'native.json'), 'utf8'));
    assert.equal(native.schema, 1); assert.equal(native.complete, true); assert.equal(native.frames, files.length);
    assert.equal(native.backend, 'Direct3D12'); assert.equal(native.provider, 'FSR 3.1.6 FP32'); assert.equal(native.tier, 'narrow');
    assert.equal(native.debugMessages, 0, 'native debug messages');
    assert.equal(typeof native.debug, 'boolean'); assert.equal(typeof native.softwareAdapter, 'boolean');
    assert.equal(native.memory?.tracked, true);
    for (const field of ['bytes', 'peak']) assert.ok(Number.isSafeInteger(native.memory[field]) && native.memory[field] >= 0 && native.memory[field] <= 512 * 1024 ** 2, 'native committed memory exceeds 512 MiB');
    assert.ok(typeof native.adapter === 'string' && native.adapter.length); identity(native.adapterIdentity);
    const provenance = Object.fromEntries(['schema', 'backend', 'provider', 'tier', 'adapter', 'adapterIdentity', 'softwareAdapter', 'debug', 'debugMessages'].map(key => [key, native[key]]));
    if (common) assert.deepEqual(provenance, common, 'native sequences used different devices/programs');
    else common = provenance;
    const captures = new Set([1, 8, 32, files.length].filter(frame => frame <= files.length));
    for (const [index, file] of files.entries()) {
      const frame = index + 1, input = readFileSync(join(folder, file));
      const { width, height, rw, rh } = recorded(input, `${sequence}/${file}`);
      const descriptor = { tier: 'narrow', sequence, frame, frames: files.length, width, height, renderWidth: rw, renderHeight: rh };
      const actual = readFileSync(join(folder, `${stem(frame)}.rgba16f`));
      const pixels = rgba16(actual, width, height); // Finite alpha as well as RGB.
      const exact = readFileSync(join(folder, `${stem(frame)}.reference.rgb32f`));
      assert.equal(exact.length, width * height * 12, 'exact reference length');
      const exactPicture = new Float64Array(width * height * 3);
      for (let i = 0; i < exactPicture.length; ++i) {
        const value = exact.readFloatLE(4 * i); assert.ok(Number.isFinite(value), 'nonfinite exact reference');
        exactPicture[i] = display(value);
      }
      for (const [extension, data] of [['rsup', input], ['rgba16f', actual], ['reference.rgb32f', exact]])
        exports.file({ ...descriptor, extension, base64: data.toString('base64') });
      if (captures.has(frame)) for (const [name, data] of [['fsr', picture(pixels, width, height)], ['bilinear', bilinearPicture(input)], ['reference', exactPicture]])
        exports.picture({ ...descriptor, name, png: png(width, height, [data]).toString('base64') });
    }
    copyFileSync(join(folder, 'native.json'), join(output, 'port-narrow', sequence, 'native.json'));
    rows.push({ sequence, frames: files.length, seconds: native.seconds });
  }
  const counts = exports.finish();
  const result = { ...common, complete: true, sequences: rows, exports: counts };
  writeFileSync(join(output, 'port-narrow', 'native.json'), JSON.stringify(result, null, 2) + '\n');
  return result;
}
