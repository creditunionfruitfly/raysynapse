// SPDX-License-Identifier: MIT
// Surface shaders of a game: compile the ones in test-shaders with the finished package, and look at what they draw.
//   make npm
//   RAYSYNAPSE_GPU=1 PLAYWRIGHT_PATH=<folder of playwright-core> RAYSYNAPSE_PACKAGE=out/npm/package node --test packages/raysynapse/shaders.page.test.mjs
import assert from 'node:assert/strict';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { after, before, describe, test } from 'node:test';
import { pathToFileURL } from 'node:url';
import { near, pages, skip } from './page.mjs';

const without = skip || (process.env.RAYSYNAPSE_GPU ? false : 'Set RAYSYNAPSE_GPU=1 on a computer with a graphics card');
const folder = mkdtempSync(join(tmpdir(), 'raysynapse-own-')), made = join(folder, 'shaders.json'), old = join(folder, 'old.json');
after(() => rmSync(folder, { recursive: true, force: true }));
before(async () => {
  if (without) return;
  const { shaders } = await import(pathToFileURL(join(resolve(process.env.RAYSYNAPSE_PACKAGE), 'cli/shaders.mjs')));
  const { data } = await shaders([join(import.meta.dirname, 'test-shaders')], { out: made, json: true });
  assert.deepEqual(data.shaders.map(({ name, behind, lobes, vertex, pictures }) => [name, behind, lobes, vertex, pictures]),
    [['frost', false, true, false, 0], ['lift', false, false, true, 0], ['paint', false, false, false, 0], ['screen', false, false, false, 1], ['wall', true, true, true, 0], ['window', true, false, false, 0]]);
  writeFileSync(old, JSON.stringify({ ...JSON.parse(readFileSync(made, 'utf8')), id: 'of another version' }));
}, { timeout: 180000 });

const game = `
import { createRenderer } from './lib/index.js';
const wait = (ms) => new Promise((go) => setTimeout(go, ms)), canvas = document.querySelector('canvas'), dim = { mode: 'manual', value: 1 };
const open = async (options) => {
  const errors = [], renderer = await createRenderer({ canvas, quality: 'medium', shaders: './shaders.json', pictures: [{ width: 2, height: 2 }], lighting: { clear: [0, 0, 0, 1] }, effects: { exposure: { mode: 'manual' } }, onError: (error) => errors.push(error.message), ...options });
  renderer.camera.position = [0, 0, 6], renderer.camera.target = [0, 0, 0];
  renderer.start();
  return { renderer, errors };
};
// The mean colour around a place of the scene, from 0 to 255.
const colour = async (renderer, place) => {
  const { x, y } = renderer.project(place), small = new OffscreenCanvas(6, 6).getContext('2d'), scale = canvas.width / canvas.clientWidth;
  await new Promise(requestAnimationFrame), small.drawImage(canvas, x * scale - 3, y * scale - 3, 6, 6, 0, 0, 6, 6);
  const { data } = small.getImageData(0, 0, 6, 6), sum = [0, 0, 0];
  for (let i = 0; i < data.length; ++i) if (i % 4 < 3) sum[i % 4] += data[i] / 36;
  return sum.map(Math.round);
};
// A program that is new to the page takes a moment, so ask until it is there.
const until = async (renderer, place, good) => { let now; for (let i = 0; i < 80 && !good(now = await colour(renderer, place)); ++i) await wait(100); return now; };
const kind = ([r, g, b]) => (Math.max(r, g, b) < 12 ? 'black' : [[r, 'r'], [g, 'g'], [b, 'b']].filter(([value]) => value > Math.max(r, g, b) * 0.45).map(([, name]) => name).join(''));
const seen = async (renderer, place, want) => kind(await until(renderer, place, (now) => kind(now) === want));
Object.assign(window, { createRenderer, open, wait, colour, until, kind, seen });
`;

for (const name of without ? ['no graphics card'] : ['chromium']) describe(name, { skip: without }, () => {
  const { logs, run } = without ? {} : pages(name, game, { timeout: 60000, files: { 'shaders.json': made, 'old.json': old }, args: ['--enable-unsafe-webgpu', '--enable-gpu', '--ignore-gpu-blocklist', ...(process.platform === 'darwin' ? ['--use-angle=metal'] : [])] });
  test('a material names a shader, each copy can have its own numbers, and a hole is a hole', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open(), box = renderer.createShape('box', { size: [1, 1, 1], material: { shader: 'paint', parameters: [1, 0, 0, 0] } });
      const [left, right] = [-1.5, 1.5].map((x) => renderer.spawn(box, { position: [x, 0, 0] })), material = box.material(), out = { names: renderer.shaders, reads: [material.shader, material.parameters, left.parameters] };
      out.both = [await seen(renderer, [-1.5, 0, 0.5], 'r'), await seen(renderer, [1.5, 0, 0.5], 'r')];
      right.parameters = [0, 0, 1, 1], out.own = [await seen(renderer, [1.5, -0.25, 0.5], 'b'), await seen(renderer, [1.5, 0.3, 0.5], 'black'), await seen(renderer, [-1.5, 0.3, 0.5], 'r'), right.parameters];
      right.parameters = null, out.back = await seen(renderer, [1.5, 0.3, 0.5], 'r');
      material.parameters = [0, 1, 0, 0], out.changed = await seen(renderer, [-1.5, 0, 0.5], 'g');
      material.shader = null, out.plain = [material.shader, kind(await until(renderer, [-1.5, 0, 0.5], (now) => kind(now) !== 'g'))];
      material.shader = 'paint', out.again = await seen(renderer, [-1.5, 0, 0.5], 'g');
      out.typo = await refusal(() => { material.shader = 'pant'; }), out.wrong = await refusal(() => { material.shader = 3; }), out.errors = errors;
      await renderer.dispose();
      return out;
    });
    assert.deepEqual([got.names, got.reads], [['frost', 'lift', 'paint', 'screen', 'wall', 'window'], ['paint', [1, 0, 0, 0], null]]);
    assert.deepEqual([got.both, got.own, got.back, got.changed, got.plain[0], got.again], [['r', 'r'], ['b', 'black', 'r', [0, 0, 1, 1]], 'r', 'g', null, 'g']);
    assert.notEqual(got.plain[1], 'g'), assert.match(got.typo, /pant.*Did you mean paint\?/), assert.match(got.wrong, /name of a surface shader or null/);
    assert.deepEqual([got.errors, logs], [[], []]);
  });
  test('a shader moves vertices, looks behind itself and reads a picture that the page paints', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open(), box = (name, material) => renderer.createShape('box', { name, size: [1, 1, 1], material }), out = {};
      renderer.spawn(box('lift', { shader: 'lift', parameters: [1.2, 0, 0, 0], displacement: 1.2 }), { position: [-2, -1, 0] });
      out.lift = [await seen(renderer, [-2, 0.2, 0.5], 'g'), await seen(renderer, [-2, -1, 0.5], 'black')];
      renderer.spawn(box('white', { base: [1, 1, 1, 1], unlit: true })), renderer.spawn(box('window', { shader: 'window' }), { position: [0, 0, 1.5], scale: 0.5 });
      out.window = [await seen(renderer, [0, 0, 1.75], 'gb'), await seen(renderer, [0.45, 0.45, 0.5], 'rgb')];
      renderer.paint(0, new Uint8Array(16).fill(255)), renderer.spawn(box('screen', { shader: 'screen' }), { position: [2, 0, 0] });
      out.white = await seen(renderer, [2, 0, 0.5], 'rgb');
      for (let y = 0; y < 2; ++y) renderer.paint(0, Uint8Array.of(255, 0, 0, 255, 255, 0, 0, 255), { y, width: 2, height: 1 });
      out.red = await seen(renderer, [2, 0, 0.5], 'r');
      renderer.setQuality('low'), await wait(3000), out.kept = await seen(renderer, [2, 0, 0.5], 'r'); // Another pipeline has the picture too.
      out.outside = await refusal(() => renderer.paint(0, new Uint8Array(16), { x: 1, width: 2, height: 2 })), out.none = await refusal(() => renderer.paint(1, new Uint8Array(4))), out.errors = errors;
      await renderer.dispose();
      return out;
    });
    assert.deepEqual([got.lift, got.window, got.white, got.red, got.kept], [['g', 'black'], ['gb', 'rgb'], 'rgb', 'r', 'r'], JSON.stringify(got));
    assert.match(got.outside, /outside picture 0/), assert.match(got.none, /no picture 1/), assert.deepEqual([got.errors, logs], [[], []]);
  });
  test('glass, ground with layers and every quality level work beside the shaders of a game', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open({ sky: {} }), out = { levels: [] }, picture = (r, g, b) => new ImageData(Uint8ClampedArray.from({ length: 64 }, (_, i) => [r, g, b, 255][i % 4]), 4, 4);
      renderer.spawn(renderer.createShape('box', { size: [1, 1, 1], material: { shader: 'paint', parameters: [1, 0, 0, 0] } }), { position: [-1.5, 0.5, 0] });
      renderer.spawn(renderer.createShape('sphere', { radius: 0.6, material: { shader: 'frost', lobes: { transmission: 1 } } }), { position: [1.5, 0.5, 0] });
      await renderer.ready;
      const ground = await renderer.createTerrain({ columns: 9, rows: 9, metres: new Float32Array(81), weights: Uint8Array.from({ length: 324 }, (_, i) => (i % 4 ? 0 : 255)), origin: [-4, -1, -4], layers: [{ colour: picture(0, 200, 0), roughness: 1 }] });
      out.ground = await seen(renderer, [0, -1, 2], 'g');
      for (const level of ['low', 'high', 'medium']) renderer.setQuality(level), await wait(2500), out.levels.push(await seen(renderer, [-1.5, 0.5, 0.5], 'r'), await seen(renderer, [0, -1, 2], 'g'));
      out.shader = ground.model.material().shader, out.glass = kind(await colour(renderer, [1.5, 0.5, 0.6])), out.errors = errors;
      await renderer.dispose();
      return out;
    });
    assert.deepEqual([got.ground, got.levels, got.shader, got.errors, logs], ['g', ['r', 'g', 'r', 'g', 'r', 'g'], 'terrain_layers', [], []], JSON.stringify(got)), assert.notEqual(got.glass, 'black');
  });
  test('the largest kind of shader gets wet in the rain under the open sky as a surface without one does', async () => {
    const got = await run(async () => {
      const { renderer, errors } = await open({ quality: 'high', pipeline: { openSky: true, weather: true }, effects: { exposure: { mode: 'manual' }, diffuseLight: 'probes' } }), { weather, weatherLook, openSky, groundWater } = renderer.effects, out = {};
      const box = renderer.createShape('box', { size: [2, 2, 2], material: { base: [0.5, 0.5, 0.5, 1], roughness: 0.8 } }), material = box.material();
      renderer.spawn(box), renderer.spawn(renderer.createShape('box', { size: [30, 1, 30], material: { base: [0.4, 0.4, 0.4, 1], roughness: 0.9 } }), { position: [0, -1.5, 0] });
      renderer.camera.position = [0, 3, 6];
      openSky.sun = [0.3, 0.6, 0.6], renderer.skyFollowsWeather = true;
      Object.assign(weather, { precipitation: 10, temperature: 12, wind: [3, 1], seconds: 100 }), Object.assign(weatherLook, { detail: 0, veil: 0, splashes: false }), groundWater.wetness = 1; // Drops would be chance.
      await renderer.ready, await wait(800);
      const places = [[0, 0, 1], [0, 1, 0]], look = async () => (await Promise.all(places.map((place) => colour(renderer, place)))).flat(), apart = (a, b) => Math.max(...a.map((v, i) => Math.abs(v - b[i])));
      const settled = async () => { // Clouds come over many frames.
        let now = await look();
        for (let same = 0, i = 0; i < 100 && (same < 4 || renderer.stats.openSky.cloudsComing); ++i) { await wait(250); const last = now; now = await look(), same = apart(last, now) <= 1 ? same + 1 : 0; }
        return now;
      };
      // A program that is new to the page may take seconds, so wait for what it changes in the picture.
      const after = async (from, change) => { change(); for (let i = 0; i < 240 && apart(from, await look()) <= 5; ++i) await wait(250); return settled(); };
      groundWater.wetness = 0, out.dry = await settled();
      out.plain = await after(out.dry, () => { groundWater.wetness = 1; });
      out.through = await after(out.plain, () => { material.shader = 'wall', material.parameters = [1, 0, 0, 0]; });
      out.own = await after(out.through, () => { material.parameters = [0, 0, 0, 0]; });
      out.ownDry = await after(out.own, () => { groundWater.wetness = 0; });
      material.shader = null, out.again = await after(out.ownDry, () => { groundWater.wetness = 1; });
      out.apart = { own: apart(out.plain, out.own), again: apart(out.plain, out.again), through: apart(out.own, out.through), wet: apart(out.own, out.ownDry), dry: apart(out.dry, out.ownDry) }, out.errors = errors;
      await renderer.dispose();
      return out;
    });
    console.log('in the rain', JSON.stringify(got));
    const { own, again, through, wet, dry } = got.apart;
    assert.ok(own <= 1 + again && dry <= 1 + again, `the shader changes the wet picture by ${own} and the dry one by ${dry}`);
    assert.ok(through > 5, `what is behind shows by ${through}`), assert.ok(wet > 5, `water shows by ${wet}`), assert.ok(again <= 5, `the same surface differs by ${again}`);
    assert.deepEqual([got.errors, logs], [[], []]);
  });
  test('what is missing is said, with what to do', async () => {
    const got = await run(async () => {
      const wrong = (options) => refusal(() => open(options)), { renderer } = await open({ shaders: undefined, pictures: undefined }), out = { none: await refusal(() => renderer.createShape('box', { material: { shader: 'paint' } })) };
      await renderer.dispose();
      return { ...out, old: await wrong({ shaders: './old.json' }), missing: await wrong({ shaders: './nowhere.json' }), page: await wrong({ shaders: './' }), pictures: await wrong({ pictures: undefined }), alone: await wrong({ shaders: undefined }), format: await wrong({ pictures: [{ width: 2, height: 2, format: 'rgb' }] }), size: await wrong({ pictures: [{ width: 9000, height: 2 }] }) };
    });
    for (const [key, words] of Object.entries({ none: /^option: .*npx raysynapse shaders.*createRenderer/, old: /^asset: .*another version.*npx raysynapse shaders/, missing: /^network: .*404.*npx raysynapse shaders/, page: /^asset: .*npx raysynapse shaders/, pictures: /^option: .*screen reads hostPicture0.*pictures/, alone: /^option: .*shaders/, format: /^option: .*'rgb'/, size: /9000/ })) assert.match(got[key], words, key);
  });
});
