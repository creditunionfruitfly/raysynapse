// SPDX-License-Identifier: MIT
// Test-only output protocol. No browser/GPU work; imported by replay.mjs.
import assert from 'node:assert/strict';
import { existsSync, lstatSync, mkdirSync, readdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const formats = { r8Unorm: 1, rg8Unorm: 2, rgba8Unorm: 4, r16Float: 2, rg16Float: 4, rgba16Float: 8, r32Float: 4, rgba32Float: 16 };
const safe = value => typeof value === 'string' && /^[a-z][a-z0-9-]{0,79}$/.test(value);
const index = frame => String(frame).padStart(4, '0');
function existingBytes(path) {
  if (!existsSync(path)) return 0;
  assert.ok(!lstatSync(path).isSymbolicLink(), 'export paths cannot be symlinks');
  return readdirSync(path, { withFileTypes: true }).reduce((sum, entry) => {
    const file = join(path, entry.name);
    assert.ok(!entry.isSymbolicLink(), 'export paths cannot be symlinks');
    return sum + (entry.isDirectory() ? existingBytes(file) : lstatSync(file).size);
  }, 0);
}
export class ReplayExports {
  constructor(directory, dumpPasses) {
    this.directory = directory; this.dumpPasses = dumpPasses;
    this.bytes = existingBytes(join(directory, 'port-wide')) + existingBytes(join(directory, 'port-narrow'));
    this.sequences = new Map(); this.files = new Set(); this.captures = new Set(); this.passes = new Map();
  }
  path(frame) {
    assert.ok(['wide', 'narrow'].includes(frame.tier) && safe(frame.sequence), 'unexpected sequence/tier');
    assert.ok(Number.isInteger(frame.frame) && frame.frame >= 1 && frame.frame <= 9999, 'unexpected frame index');
    return join(this.directory, `port-${frame.tier}`, frame.sequence);
  }
  dimensions(frame) {
    assert.ok(Number.isInteger(frame.width) && frame.width > 0 && frame.width <= 1024);
    assert.ok(Number.isInteger(frame.height) && frame.height > 0 && frame.height <= 1024);
  }
  write(path, data) {
    if (existsSync(path)) assert.ok(!lstatSync(path).isSymbolicLink(), 'export files cannot be symlinks');
    const replaced = existsSync(path) ? lstatSync(path).size : 0;
    assert.ok(this.bytes - replaced + data.length <= 1024 ** 3, 'replay exports exceed 1 GiB; use a separate out/ artifact folder for pass dumps');
    writeFileSync(path, data); this.bytes += data.length - replaced;
  }
  binary(encoded) {
    assert.ok(typeof encoded === 'string' && encoded.length < 8 * 1024 * 1024, 'invalid export payload');
    return Buffer.from(encoded, 'base64');
  }
  file(frame) {
    const directory = this.path(frame); this.dimensions(frame);
    assert.ok(['rsup', 'rgba16f', 'reference.rgb32f'].includes(frame.extension), 'unexpected replay extension');
    assert.ok(Number.isInteger(frame.frames) && frame.frames >= 1 && frame.frames <= 9999 && frame.frame <= frame.frames);
    assert.ok(frame.renderWidth >= 64 && frame.renderWidth <= frame.width && frame.renderHeight >= 64 && frame.renderHeight <= frame.height);
    const data = this.binary(frame.base64), pixels = frame.width * frame.height;
    const expected = frame.extension === 'rgba16f' ? pixels * 8 : frame.extension === 'reference.rgb32f' ? pixels * 12 : 92 + frame.renderWidth * frame.renderHeight * 8 + pixels * 14;
    assert.equal(data.length, expected, 'tight frame byte count');
    if (frame.extension === 'rsup') {
      assert.equal(data.subarray(0, 8).toString('hex'), '52535550494e0001', 'recorded v1 magic');
      assert.equal(data.readUInt32LE(12), frame.renderWidth); assert.equal(data.readUInt32LE(16), frame.renderHeight);
      assert.equal(data.readUInt32LE(20), frame.width); assert.equal(data.readUInt32LE(24), frame.height);
      assert.equal(data.readUInt32LE(28), frame.width); assert.equal(data.readUInt32LE(32), frame.height);
    }
    const descriptor = { version: 1, sequence: frame.sequence, tier: frame.tier, frames: frame.frames,
      render: [frame.renderWidth, frame.renderHeight], output: [frame.width, frame.height], scene: [frame.width, frame.height],
      input: 'rsup-v1', outputFormat: 'rgba16Float', referenceFormat: 'rgb32Float', referenceSamplesPerAxis: 16,
      byteOrder: 'little-endian', rows: 'top-left-first', pictureMapping: 'linear/(1+linear), then sRGB', complete: false };
    if (this.sequences.has(directory)) assert.deepEqual(this.sequences.get(directory), descriptor, 'sequence metadata stays fixed');
    else {
      mkdirSync(directory, { recursive: true });
      this.write(join(directory, 'manifest.json'), JSON.stringify(descriptor, null, 2) + '\n');
      this.sequences.set(directory, descriptor);
    }
    const file = join(directory, `${index(frame.frame)}.${frame.extension}`);
    assert.ok(!this.files.has(file), 'direct frame exported only once'); this.write(file, data); this.files.add(file);
    return file;
  }
  picture(frame) {
    const directory = this.path(frame); this.dimensions(frame);
    assert.ok(['fsr', 'bilinear', 'reference'].includes(frame.name), 'unexpected capture name');
    const png = this.binary(frame.png);
    assert.equal(png.subarray(0, 8).toString('hex'), '89504e470d0a1a0a');
    assert.equal(png.toString('ascii', 12, 16), 'IHDR');
    assert.equal(png.readUInt32BE(16), frame.width); assert.equal(png.readUInt32BE(20), frame.height);
    const folder = join(directory, 'captures'); mkdirSync(folder, { recursive: true });
    const file = join(folder, `${index(frame.frame)}-${frame.name}.png`);
    assert.ok(!this.captures.has(file), 'duplicate PNG capture'); this.write(file, png); this.captures.add(file);
    return file;
  }
  pass(frame) {
    assert.ok(this.dumpPasses, 'unexpected pass export');
    const directory = join(this.path(frame), 'passes', index(frame.frame)); this.dimensions(frame);
    assert.ok(safe(frame.stage) && safe(frame.resource) && Object.hasOwn(formats, frame.format), 'invalid pass descriptor');
    assert.ok([1, 2, 3, 4].includes(frame.channels), 'invalid logical channel count');
    assert.ok(frame.channels <= (frame.format.startsWith('rgba') ? 4 : frame.format.startsWith('rg') ? 2 : 1), 'logical channels exceed physical channels');
    const data = this.binary(frame.base64);
    assert.equal(data.length, frame.width * frame.height * formats[frame.format], 'tight pass byte count');
    const file = `${frame.stage}-${frame.resource}.bin`, path = join(directory, file);
    assert.ok(!this.files.has(path), 'pass exported only once');
    mkdirSync(directory, { recursive: true }); this.write(path, data);
    const images = [...(this.passes.get(directory) || []),
      { stage: frame.stage, resource: frame.resource, file, width: frame.width, height: frame.height, format: frame.format, channels: frame.channels }];
    assert.ok(images.length <= 19, 'unexpected pass image count');
    this.write(join(directory, 'manifest.json'), JSON.stringify({ version: 1, images }, null, 2) + '\n');
    this.files.add(path); this.passes.set(directory, images);
    return path;
  }
  finish() {
    assert.ok(this.sequences.size > 0, 'at least one sequence exported');
    for (const [directory, descriptor] of this.sequences) {
      for (let frame = 1; frame <= descriptor.frames; ++frame) {
        for (const extension of ['rsup', 'rgba16f', 'reference.rgb32f']) assert.ok(this.files.has(join(directory, `${index(frame)}.${extension}`)), `missing frame ${frame} ${extension}`);
        if (this.dumpPasses) assert.equal(this.passes.get(join(directory, 'passes', index(frame)))?.length, 19, 'all 19 pass images exported');
      }
      for (const frame of new Set([1, 8, 32, descriptor.frames].filter(frame => frame <= descriptor.frames)))
        for (const name of ['fsr', 'bilinear', 'reference']) assert.ok(this.captures.has(join(directory, 'captures', `${index(frame)}-${name}.png`)), 'all selected PNGs exported');
      this.write(join(directory, 'manifest.json'), JSON.stringify({ ...descriptor, complete: true }, null, 2) + '\n');
    }
    return { sequences: this.sequences.size, files: this.files.size, pictures: this.captures.size, bytes: this.bytes };
  }
}
