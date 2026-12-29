// SPDX-License-Identifier: MIT
// Still photographs of the kit check, using exactly the same window as
// open-sky.mjs. The enhanced path needs real DXR hardware.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { PNG } from 'pngjs';

const fixed = 'width=160 height=90 x=0 y=0 z=4 fov=45 near=.1 far=80 ev=0 temporal=0 cascades=0 nosky=1';
const output = (folder, name) => join(folder, name + '.png');
const room = (index, count, extra = '') =>
  `${fixed} enclosure=${index} path=1 filter=0 seed=417 frames=${count} ${extra}`;
const decode = (file) => {
  // Measurement::exposed puts the high 24 bits of a positive float in RGB.
  const { width, height, data } = PNG.sync.read(readFileSync(file));
  assert.equal(width, 160);
  assert.equal(height, 90);
  const channel = new Float32Array(width * height);
  const raw = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const one = new DataView(new ArrayBuffer(4));
  for (let i = 0; i < channel.length; ++i) {
    one.setUint32(0, raw.getUint32(4 * i) & 0xffffff00);
    channel[i] = one.getFloat32(0);
    assert(Number.isFinite(channel[i]) && channel[i] >= 0, file + ' produced invalid light');
  }
  return channel;
};
function compare(a, b) {
  assert.equal(a.length, b.length);
  let light = 0, delta = 0, worst = 0;
  for (let i = 0; i < a.length; ++i) {
    const d = Math.abs(a[i] - b[i]);
    light += b[i];
    delta += d;
    worst = Math.max(worst, d);
  }
  assert(light > 0, 'Dark reference');
  return { relative: delta / light, worst, mean: light / a.length };
}
function raster(frame) {
  assert(!frame.drawn && !frame.samples && frame.technique === 'Raster' && frame.reason.length, JSON.stringify(frame));
}
const cases = {
  yard: 'yard=1 width=320 height=180 nosky=1 baked=1 ambient=.35 temporal=0 frames=5',
  glass: 'panes=1 width=320 height=180 nosky=1 baked=1 ambient=.35 samples=4 reversed=1 temporal=0 frames=5',
  still: fixed + ' enclosure=3 frames=3',
};
export async function browser(player, out, visit, shoot) {
  mkdirSync(out);
  const results = {};
  await visit(player, async (page) => {
    for (const [name, s] of Object.entries(cases)) {
      const before = await shoot(page, s, output(out, name));
      const asked = await shoot(page, s + ' path=1', output(out, name + '-asked'));
      const path = asked.state.path;
      raster(path);
      assert(path.prepared === false && !path.available && path.reason.startsWith('WebGPU'));
      const pixels = before.picture.data;
      assert(pixels.some((v, i) => i % 4 !== 3 && v > 16), name + ' was black');
      assert.equal(pixels.compare(asked.picture.data), 0, name + ' changed when asking for DXR');
      results[name] = path;
    }
  });
  writeFileSync(join(out, 'result.json'), JSON.stringify(results, null, 2));
  console.log('Raster unchanged for three WebGPU views. ' + results.yard.reason);
}

function nativeViews(player, out, id, shots, pack) {
  const folder = join(out, id);
  const list = join(out, id + '.txt');
  const entries = Object.entries(shots);
  writeFileSync(list, entries.map(([name, s]) => name + ' | ' + s).join('\n') + '\n');
  const call = spawnSync(resolve(player, 'kit-check-open-sky.exe'), [folder, list, ...(pack ? [pack] : []), '--debug'],
    { encoding: 'utf8', timeout: 1800000, windowsHide: true });
  if (call.error) throw call.error;
  const log = call.stdout + call.stderr;
  writeFileSync(join(out, id + '.log'), log);
  assert.equal(call.status, 0, log.slice(-3000));
  assert.doesNotMatch(log, /D3D12 \[\d+\]|^fault /m);
  const states = {};
  const lines = readFileSync(join(folder, 'states.txt'), 'utf8').trim().split(/\r?\n/);
  assert.equal(lines.length, entries.length);
  for (const [i, line] of lines.entries()) {
    const name = entries[i][0];
    assert(line.startsWith(name + ' '));
    states[name] = JSON.parse(line.slice(name.length + 1)).path;
  }
  return { states, file: (name) => output(folder, name) };
}

export async function native(player, out, reference) {
  mkdirSync(out);
  const controls = nativeViews(player, out, 'controls', {
    off: cases.yard + ' path=0',
    four: cases.glass + ' path=1',
    jitter: cases.yard + ' path=1 temporal=1',
    ask: cases.yard + ' path=1',
    offAgain: cases.yard + ' path=0',
  });
  raster(controls.states.off);
  raster(controls.states.four);
  raster(controls.states.jitter);
  raster(controls.states.offAgain);
  const { ask } = controls.states;
  const same = (file, other) => assert.equal(PNG.sync.read(readFileSync(file)).data.compare(PNG.sync.read(readFileSync(other)).data), 0);
  same(controls.file('off'), controls.file('offAgain'));
  if (!ask.available) {
    raster(ask);
    assert.equal(ask.prepared, false);
    assert.match(ask.reason, /^Path tracing needs DXR/);
    same(controls.file('off'), controls.file('ask'));
    assert(!reference, 'The requested comparison needs a DXR 1.1 card');
    console.log('Skipped native DXR. ' + ask.reason);
    return;
  }
  const traced = (frame, samples) => {
    assert(frame.available && frame.drawn && frame.bytes > 0 && frame.bounces === 8 && frame.reason === '', JSON.stringify(frame));
    assert.equal(frame.samples, samples);
    assert.match(frame.technique, /DXR 1\.1/);
  };
  traced(ask, 5);
  for (const state of Object.values(controls.states)) assert.equal(state.prepared, true);
  assert.match(controls.states.four.reason, /one sample/);
  assert.match(controls.states.jitter.reason, /single-frame|temporal/);
  const photos = nativeViews(player, out, 'room', {
    reference: room(1, 2, 'channel=1'),
    uniform: room(2, 128, 'channel=1'),
    repeat: room(2, 128, 'channel=1'),
    raw: room(2, 1, 'channel=1'),
    white: room(3, 64, 'channel=1'),
    moving: room(3, 6, 'x-step=.05'),
    cut: room(3, 7, 'cut=5'),
    steady: room(3, 8, 'filter=1 reversed=1'),
  });
  for (const [name, count] of Object.entries({ reference: 2, uniform: 128, repeat: 128, raw: 1, white: 64, moving: 1, cut: 2, steady: 8 }))
    traced(photos.states[name], count);
  same(photos.file('uniform'), photos.file('repeat'));
  const referenceLight = decode(photos.file('reference'));
  const ones = referenceLight.map(() => 1);
  const absolute = compare(referenceLight, ones);
  const uniform = compare(decode(photos.file('uniform')), referenceLight);
  const white = compare(decode(photos.file('white')), referenceLight);
  const initial = compare(decode(photos.file('raw')), referenceLight);
  const results = { absolute, uniform, white, initial };
  writeFileSync(join(out, 'analytic.json'), JSON.stringify(results, null, 2));
  assert(absolute.worst < .002 && uniform.relative < .025 && white.relative < .01, JSON.stringify(results));
  assert(uniform.relative < initial.relative / 3, 'No convergence');
  console.log(results);
  if (!reference) return;
  const { importModel } = await import('../../engine/animation/model.mjs');
  const pack = join(out, 'studio.pack');
  await importModel(join(reference, 'studio.glb'), pack);
  const shots = { studio: room(4, 512) };
  for (let channel = 0; channel < 3; ++channel) shots[channel] = room(4, 512, 'channel=' + channel);
  const studio = nativeViews(player, out, 'studio', shots, pack);
  const comparison = [];
  const data = readFileSync(join(reference, 'studio.f32'));
  assert.equal(data.length, 160 * 90 * 3 * 4);
  for (let c = 0; c < 3; ++c) {
    traced(studio.states[c], 512);
    const measured = decode(studio.file(c));
    const expected = measured.map((_, i) => data.readFloatLE((3 * i + c) * 4));
    assert(Math.max(...expected) - Math.min(...expected) > .3, 'The Cycles studio must show contrast');
    comparison.push(compare(measured, expected));
  }
  writeFileSync(join(out, 'cycles.json'), JSON.stringify(comparison, null, 2));
  console.log(comparison);
  assert(comparison.every((c) => c.relative < .08), 'Relative L1 error exceeded 8% in one or more channels');
}
