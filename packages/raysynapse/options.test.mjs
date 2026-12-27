// Optional settings and owned snapshots, using invented memory rather than a GPU or a server.
import assert from 'node:assert/strict';
import { join } from 'node:path';
import test from 'node:test';
import { build } from 'esbuild';

const { outputFiles } = await build({ entryPoints: [join(import.meta.dirname, 'src/options.ts')], bundle: true, write: false, format: 'esm', logLevel: 'error' });
const { readLayout, viewOf, assign, replace, copyOf } = await import('data:text/javascript;base64,' + Buffer.from(outputFiles[0].contents).toString('base64'));

function fixture() {
  const buffer = new ArrayBuffer(512), memory = { HEAPU8: new Uint8Array(buffer), HEAPU32: new Uint32Array(buffer) };
  const table = [
    ['Quality', [['upscale', 'optional', 'Upscale']]],
    ['Upscale', [['mode', 'enum', 'UpscaleMode'], ['technique', 'enum', 'UpscaleTechnique']]],
    ['Mode', [['available', 'bool'], ['width', 'u32']]],
    ['Support', [['modes', 'list', 'Mode']]],
  ];
  const layout = readLayout(new Uint32Array([12, 0, 8, 0, 4, 8, 0, 4, 48, 0, 0xffffffff, 6]), table,
    { UpscaleMode: [['off', 0], ['quality', 1], ['balanced', 2]], UpscaleTechnique: [['automatic', 0], ['fsr', 1]] });
  const native = {
    memory, layout, defaultsOf: () => 400,
    optional: {
      value: (_index, at) => memory.HEAPU8[at + 8] ? at : 0,
      set: (_index, at, present) => { memory.HEAPU8.fill(0, at, at + 12); memory.HEAPU8[at + 8] = Number(present); return present ? at : 0; },
    },
  };
  return { native, memory };
}

test('absent and prepared-off are distinct; omitted nested fields use header defaults', () => {
  const { native } = fixture(), quality = viewOf(native, 'Quality', () => 32, 'Quality');
  assert.equal(quality.upscale, null);
  assign(quality, { upscale: { mode: 'quality' } });
  assert.deepEqual(copyOf(native, 'Quality', 32), { upscale: { mode: 'quality', technique: 'automatic' } });
  assign(quality, { upscale: { mode: 'off' } });
  assert.equal(quality.upscale.mode, 'off');
  const saved = quality.upscale;
  assign(quality, { upscale: null });
  assert.equal(quality.upscale, null);
  assert.throws(() => saved.mode, /Quality.upscale is absent/);
});

test('invalid enum names reject a pending edit before the live request changes, and a valid edit recovers', () => {
  const { native } = fixture(), quality = viewOf(native, 'Quality', () => 32, 'Quality'), pending = viewOf(native, 'Upscale', () => 80, 'Upscale');
  assign(quality, { upscale: { mode: 'quality', technique: 'fsr' } });
  const set = (request) => { replace(pending, request); quality.upscale = pending; };
  assert.throws(() => set({ mode: 'fast' }), /Upscale.mode.*fast/);
  assert.equal(quality.upscale.mode, 'quality');
  assert.throws(() => set({ technique: 'fsr4' }), /Upscale.technique.*fsr4/);
  assert.equal(quality.upscale.technique, 'fsr');
  set({ mode: 'balanced' });
  assert.deepEqual(copyOf(native, 'Quality', 32), { upscale: { mode: 'balanced', technique: 'automatic' } });
});

test('all six support modes in a snapshot stay owned after the native result changes', () => {
  const { native, memory } = fixture();
  memory.HEAPU8[128] = 1;
  memory.HEAPU32[132 >> 2] = 1280;
  const before = copyOf(native, 'Support', 128);
  memory.HEAPU8[128] = 0;
  memory.HEAPU32[132 >> 2] = 640;
  const after = copyOf(native, 'Support', 128);
  assert.equal(before.modes.length, 6);
  assert.deepEqual(before.modes[0], { available: true, width: 1280 });
  assert.deepEqual(after.modes[0], { available: false, width: 640 });
  assert.ok(Object.isFrozen(before) && Object.isFrozen(before.modes) && before.modes.every(Object.isFrozen));
});
