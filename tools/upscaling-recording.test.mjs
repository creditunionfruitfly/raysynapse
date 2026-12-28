// SPDX-License-Identifier: MIT
// CPU-only replay-export protocol checks. All synthetic files stay under out/.
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';
import { ReplayExports } from '../examples/kit-check/upscaling/replay-files.mjs';
import { png, recorded, stages } from '../examples/kit-check/upscaling/compare.mjs';

const root = resolve(import.meta.dirname, '..'), out = join(root, 'out/upscaling-1c/recording-tests');
mkdirSync(out, { recursive: true });
const frame = { tier: 'wide', sequence: 'cpu-protocol-quality', frame: 1, frames: 1, renderWidth: 64, renderHeight: 64, width: 64, height: 64 };
const pixels = frame.width * frame.height;
const input = Buffer.alloc(92 + pixels * 22), output = Buffer.alloc(pixels * 8), reference = Buffer.alloc(pixels * 12);
Buffer.from([82, 83, 85, 80, 73, 78, 0, 1]).copy(input); input.writeUInt32LE(2, 8);
for (let i = 0; i !== 6; ++i) input.writeUInt32LE(64, 12 + i * 4);
[1.0001, -.10001, 1, 1].forEach((value, i) => input.writeFloatLE(value, 36 + i * 4));
[1, 1 / 60, 1, 1, 1].forEach((value, i) => input.writeFloatLE(value, 68 + i * 4));
for (let p = 0; p < pixels; ++p) {
  for (let c = 0; c < 3; ++c) { input.writeUInt16LE(0x3400, 92 + p * 8 + c * 2); output.writeUInt16LE(0x3400, p * 8 + c * 2); reference.writeFloatLE(.25, p * 12 + c * 4); }
  input.writeUInt16LE(0x3c00, 92 + p * 8 + 6); output.writeUInt16LE(0x3c00, p * 8 + 6);
  input.writeFloatLE(1, 92 + pixels * 8 + p * 4);
}
const picture = png(frame.width, frame.height, [new Float32Array(pixels * 3).fill(128)]).toString('base64');
const fresh = (passes = false) => new ReplayExports(mkdtempSync(join(out, 'run-')), passes);
const data = { rsup: input, rgba16f: output, 'reference.rgb32f': reference };
function files(writer, extensions = Object.keys(data)) {
  for (const extension of extensions) writer.file({ ...frame, extension, base64: data[extension].toString('base64') });
}
function pictures(writer) {
  for (const name of ['fsr', 'bilinear', 'reference']) writer.picture({ ...frame, name, png: picture });
}

test('complete v1, tight output and float32 reference are readable by the comparator', () => {
  const writer = fresh(); files(writer); pictures(writer);
  const result = writer.finish(), folder = join(writer.directory, 'port-wide', frame.sequence);
  assert.equal(result.sequences, 1); assert.equal(result.files, 3); assert.equal(result.pictures, 3);
  assert.equal(recorded(readFileSync(join(folder, '0001.rsup'))).width, 64);
  assert.deepEqual(readFileSync(join(folder, '0001.rgba16f')), output);
  assert.deepEqual(readFileSync(join(folder, '0001.reference.rgb32f')), reference);
  assert.equal(JSON.parse(readFileSync(join(folder, 'manifest.json'))).complete, true);
});

test('incomplete sequence is rejected, wrong v1 or byte count cannot publish, and recovery works', () => {
  const writer = fresh(); files(writer, ['rsup', 'rgba16f']); pictures(writer);
  assert.throws(() => writer.finish(), /missing frame 1 reference/);
  const folder = join(writer.directory, 'port-wide', frame.sequence);
  assert.equal(JSON.parse(readFileSync(join(folder, 'manifest.json'))).complete, false);
  assert.throws(() => writer.file({ ...frame, extension: 'reference.rgb32f', base64: reference.subarray(0, -4).toString('base64') }), /tight frame/);
  const other = fresh(), bad = Buffer.from(input); bad[7] = 2;
  assert.throws(() => other.file({ ...frame, extension: 'rsup', base64: bad.toString('base64') }), /v1 magic/);
  files(writer, ['reference.rgb32f']); assert.equal(writer.finish().sequences, 1);
});

test('pass exports preserve tight physical bytes and logical RGB or RGBA channels', () => {
  const writer = fresh(true); files(writer); pictures(writer);
  for (const [stage, names] of Object.entries(stages)) for (const resource of names) {
    const pass = { ...frame, stage, resource, width: 2, height: 1, format: 'rgba16Float', channels: resource === 'result' ? 3 : 4 };
    assert.throws(() => writer.pass({ ...pass, base64: Buffer.alloc(8).toString('base64') }), /tight pass/);
    assert.throws(() => writer.pass({ ...pass, channels: 5, base64: Buffer.alloc(16).toString('base64') }), /channel/);
    writer.pass({ ...pass, base64: Buffer.alloc(16).toString('base64') });
  }
  assert.equal(writer.finish().files, 22);
  const manifest = JSON.parse(readFileSync(join(writer.directory, 'port-wide', frame.sequence, 'passes/0001/manifest.json')));
  assert.equal(manifest.images.length, 19);
  assert.equal(manifest.images.find(image => image.resource === 'result').channels, 3);
  assert.equal(manifest.images.find(image => image.resource === 'color-history').channels, 4);
});

test('disk cap refuses before publication and a smaller admitted write recovers', () => {
  const writer = fresh();
  writer.bytes = 1024 ** 3; // Inject accounted usage; do not create a gigabyte fixture.
  assert.throws(() => files(writer, ['rsup']), /exceed 1 GiB/);
  assert.equal(writer.files.size, 0); assert.equal(writer.sequences.size, 0);
  writer.bytes = 0; files(writer, ['rsup']);
  const before = writer.bytes;
  writer.bytes = 1024 ** 3;
  assert.throws(() => files(writer, ['rgba16f']), /exceed 1 GiB/);
  assert.equal(writer.files.size, 1);
  writer.bytes = before;
  files(writer, ['rgba16f', 'reference.rgb32f']); pictures(writer);
  assert.equal(writer.finish().files, 3);
  assert.ok(writer.bytes > before);
});
