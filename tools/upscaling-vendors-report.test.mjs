// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { compareAdapters } from '../examples/kit-check/upscaling/adapters-compare.mjs';

const root = resolve(import.meta.dirname, '..'), out = join(root, 'out/upscaling-vendors/report-tests');
mkdirSync(out, { recursive: true });
function fixture() {
  const folder = mkdtempSync(join(out, 'run-')), sequence = 'moving-control-quality', width = 32, height = 24;
  const roots = ['reference', 'amd', 'dlss'].map(name => join(folder, name));
  for (const [providerIndex, destination] of roots.entries()) {
    mkdirSync(join(destination, sequence), { recursive: true });
    for (let frame = 1; frame <= 2; ++frame) {
      const input = Buffer.alloc(92 + width * height * 22), rgba = Buffer.alloc(width * height * 8), exact = Buffer.alloc(width * height * 12);
      Buffer.from([82, 83, 85, 80, 73, 78, 0, 1]).copy(input); input.writeUInt32LE(frame === 1 ? 2 : 0, 8);
      for (let i = 0; i < 6; ++i) input.writeUInt32LE(i % 2 ? height : width, 12 + i * 4);
      input.writeUInt32LE(frame, 88);
      for (let p = 0; p < width * height; ++p) {
        for (let c = 0; c < 3; ++c) { rgba.writeUInt16LE(providerIndex === 2 && frame === 2 ? 0x3c80 : 0x3c00, p * 8 + c * 2); exact.writeFloatLE(1, p * 12 + c * 4); }
        rgba.writeUInt16LE(0x3c00, p * 8 + 6);
      }
      const stem = String(frame).padStart(4, '0');
      writeFileSync(join(destination, sequence, `${stem}.rsup`), input);
      writeFileSync(join(destination, sequence, `${stem}.rgba16f`), rgba);
      writeFileSync(join(destination, sequence, `${stem}.reference.rgb32f`), exact);
    }
  }
  const reference = { schema: 1, mode: 'runtime', backend: 'Direct3D12', adapter: 'Synthetic test GPU', expectedVersion: '3.1.6', provider: { id: '1', name: '3.1.6' } };
  const runtimeFiles = ['loader', 'upscaler'].map((part, i) => ({ name: `amd_fidelityfx_${part}_dx12.dll`, signer: 'Synthetic test signer', version: '4.1.2.0', sha256: (i ? 'b' : 'a').repeat(64) }));
  const amd = { ...reference, mode: 'adapter', vendor: 'amd', provider: { name: '3.1.6', version: '3.1.6' }, runtimeFiles };
  const dlss = { ...amd, vendor: 'dlss', expectedVersion: '310.5.0.0', provider: { name: '310.5.0.0', version: '310.5.0.0' } };
  writeFileSync(join(roots[0], 'reference.json'), JSON.stringify(reference));
  writeFileSync(join(roots[1], 'adapter.json'), JSON.stringify(amd)); writeFileSync(join(roots[2], 'adapter.json'), JSON.stringify(dlss));
  const lock = `amd_fidelityfx_loader_dx12.dll\tSynthetic test signer\t4.1.2.0\t${'a'.repeat(64)}\namd_fidelityfx_upscaler_dx12.dll\tSynthetic test signer\t4.1.2.0\t${'b'.repeat(64)}\n`;
  for (const destination of roots.slice(0, 2)) writeFileSync(join(destination, 'runtime-lock.tsv'), lock);
  return { folder, sequence, roots, options: { amdReference: roots[0], amd: roots[1], dlss: roots[2], output: join(folder, 'report'), quiet: true }, amd };
}
test('one table uses the existing fine-reference measurement window without imposing DLSS equivalence', () => {
  const f = fixture(), result = compareAdapters(f.options);
  assert.equal(result.exitCode, 0); assert.equal(result.amdIdentical, true); assert.equal(result.rows.length, 3);
  assert.equal(result.rows[0].metrics.rmse, 0); assert.equal(result.rows[1].metrics.rmse, 0);
  assert.equal(result.rows[2].metrics.brightness, 0.0625);
  assert.equal(result.rows[2].metrics.rmse, Math.sqrt(0.125 ** 2 / 2));
  assert.equal(result.rows[2].metrics.temporal, 0.125);
  assert.equal(result.rows[2].metrics.centroid.applicable, false);
  assert.match(result.dlssQualification, /measurement only/);
  assert.match(readFileSync(join(f.options.output, 'table.md'), 'utf8'), /DLSS production adapter/);
  assert.deepEqual(readFileSync(join(f.options.output, 'worst.png')).subarray(0, 8), Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]));
});
test('AMD identity checks every stored byte, including alpha and subthreshold half differences', () => {
  const f = fixture(), path = join(f.roots[1], f.sequence, '0002.rgba16f'), data = readFileSync(path);
  data.writeUInt16LE(0x3c01, 6); writeFileSync(path, data);
  const result = compareAdapters(f.options);
  assert.equal(result.exitCode, 1); assert.equal(result.amdIdentical, false);
  assert.equal(result.sequences[0].amdIdentity[1].firstDifferentByte, 6);
  assert.equal(result.rows[1].metrics.rmse, 0);
});
test('a different provider, GPU or source frame stops comparison instead of creating a parity claim', () => {
  const f = fixture(), path = join(f.roots[1], 'adapter.json');
  writeFileSync(path, JSON.stringify({ ...f.amd, provider: { name: '4.0.0' } }));
  assert.throws(() => compareAdapters(f.options), /provider\/version differs/);
  writeFileSync(path, JSON.stringify({ ...f.amd, adapter: 'Different GPU' }));
  assert.throws(() => compareAdapters(f.options), /GPU differs/);
  writeFileSync(path, JSON.stringify(f.amd));
  const inputPath = join(f.roots[2], f.sequence, '0001.rsup'), data = readFileSync(inputPath);
  data[92] ^= 1; writeFileSync(inputPath, data);
  assert.throws(() => compareAdapters(f.options), /input bytes differ/);
});
test('report refuses overlapping/self inputs and CLI emits the same report', () => {
  const f = fixture();
  assert.throws(() => compareAdapters({ ...f.options, output: f.roots[0] }), /separate/);
  assert.throws(() => compareAdapters({ ...f.options, output: join(f.roots[1], 'report') }), /separate/);
  assert.throws(() => compareAdapters({ ...f.options, amd: f.roots[0] }), /independent/);
  const run = spawnSync(process.execPath, [join(root, 'examples/kit-check/upscaling/adapters-compare.mjs'),
    '--amd-reference', f.roots[0], '--amd', f.roots[1], '--dlss', f.roots[2], '--out', f.options.output],
  { encoding: 'utf8', timeout: 10000 });
  assert.ifError(run.error); assert.equal(run.status, 0, run.stderr);
  assert.match(run.stdout, /LIMITS seconds=290/); assert.match(run.stdout, /AMD byte identity: pass/);
});
test('same provider with different DLL identities is refused, and DLSS pixels are validated independently', () => {
  const f = fixture(), lockPath = join(f.roots[1], 'runtime-lock.tsv'), lock = readFileSync(lockPath, 'utf8');
  writeFileSync(lockPath, lock.replace('a'.repeat(64), 'c'.repeat(64)));
  assert.throws(() => compareAdapters(f.options), /runtime file locks differ/);
  writeFileSync(lockPath, lock);
  const pixelsPath = join(f.roots[2], f.sequence, '0002.rgba16f'), pixels = readFileSync(pixelsPath);
  const bad = Buffer.from(pixels); bad.writeUInt16LE(0x7e00, 0); writeFileSync(pixelsPath, bad);
  assert.throws(() => compareAdapters(f.options), /nonfinite/);
  writeFileSync(pixelsPath, pixels.subarray(0, -1));
  assert.throws(() => compareAdapters(f.options), /payload length/);
});
