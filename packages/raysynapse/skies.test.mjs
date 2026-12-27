// The skies of a TypeScript game have the numbers of the C++ starter.
//   node --test packages/raysynapse/skies.test.mjs
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const { blend, show, skies, toward } = await import('./template/src/skies.ts');
const source = readFileSync(join(resolve(import.meta.dirname, '../..'), 'examples/starter/template/skies.hpp'), 'utf8').replaceAll('\r\n', '\n').replace(/\/\/.*/g, '');

/** The lines of one C++ function as JavaScript. They only set fields. */
const script = (text) => text.replace(/(\d|\.)f\b/g, '$1').replace(/\{(-?[\d.]+(?:, -?[\d.]+)*)\}/g, '[$1]').replace(/\.(\w+) = /g, (all, name, at, whole) => (/[{,] ?$/.test(whole.slice(0, at)) ? `${name}: ` : all))
  .replace('State s;', '').replace('return finished(s);', '').replaceAll('render::weather::', '');
const run = (name) => {
  const [, defaults, body] = source.match(new RegExp(`State ${name}\\(([^)]*)\\) \\{\\n([\\s\\S]*?)\\n\\}`)) ?? assert.fail(`skies.hpp has no ${name}`);
  const s = { sky: { air: {}, clouds: { storms: [] }, highClouds: {}, look: {} }, weather: {}, ground: {} };
  const look = script(source.match(/SkyLook blueNight\(\) \{\s*return ([\s\S]*?);/)[1]);
  new Function('s', 'toward', 'snowExposure', 'blueNight', `${defaults.replace('float', 'let')};${script(body)}`)(s, toward, ({ snowWater }) => 1.3 * (1 - Math.exp(-snowWater / 4)), () => new Function(`return ${look}`)());
  if (!s.sky.clouds.storms.length) delete s.sky.clouds.storms;
  for (const [part, of] of [...Object.entries(s.sky).map(([key]) => [key, s.sky]), ['weather', s], ['ground', s]]) if (typeof of[part] === 'object' && !Object.keys(of[part]).length) delete of[part];
  return s;
};

test('every sky has the numbers of skies.hpp', () => {
  const names = [...source.matchAll(/inline State (\w+)\([^)]*\) \{\n\s*State s;\n\s*s\.sky\.sun/g)].map((match) => match[1]);
  assert.equal(names.length, 17);
  assert.deepEqual(Object.keys(skies), names);
  for (const name of names) assert.deepEqual(skies[name], run(name), name);
});

test('a sky replaces the one before it, and only a night is lifted', () => {
  const renderer = { effects: { exposure: {} }, skyFollowsWeather: false };
  let sky = { time: 7, moonlight: 1, stars: 1, look: { nightLight: 1 } };
  Object.defineProperty(renderer.effects, 'openSky', { get: () => sky, set: (given) => { sky = { moonlight: 1, stars: 1, ...given, look: { nightLight: 1, ...given.look } }; } });
  renderer.effects.weather = { seconds: 9, precipitation: 40 };
  show(renderer, skies.clearDay);
  assert.deepEqual([sky.time, sky.tier, sky.moonlight, renderer.effects.weather, renderer.effects.exposure, renderer.skyFollowsWeather], [7, 'medium', 1, { seconds: 9 }, { compensation: skies.clearDay.stops, minimum: -6 }, true]);
  show(renderer, skies.deepBlueNight, 'high');
  const times = 2 ** 11.5;
  assert.deepEqual([sky.tier, sky.moonlight, sky.stars, sky.look.nightLight, renderer.effects.exposure.compensation], ['high', times, 6 * times, 3 * times, 0]);
});

test('the eyes of a night stay until dawn is bright enough, and its light stays until then', () => {
  const renderer = { effects: { exposure: {}, openSky: {} }, blendSky: () => {} };
  // What a change shows while the sun stands so high.
  const at = (from, to, t, height) => {
    renderer.effects.openSky = { sun: toward(height, 80), moonlight: 1, stars: 1, look: { nightLight: 1 } };
    blend(renderer, skies[from], skies[to], t);
    return [renderer.effects.exposure.minimum, renderer.effects.openSky.look.nightLight, renderer.effects.openSky.stars];
  };
  const times = 2 ** 11.5, near = (a, b) => assert.ok(Math.abs(a - b) < 1e-6 * Math.abs(b), `${a} and ${b}`);
  for (const [from, to, share] of [['deepBlueNight', 'clearDay', (t) => t], ['clearDay', 'deepBlueNight', (t) => 1 - t]]) {
    near(at(from, to, share(0.3), -14)[0], -9.1);
    near(at(from, to, share(0.36), -8)[0], -9.1);
    near(at(from, to, share(0.5), 4)[0], -6);
    near(at(from, to, share(0.36), -8)[2], times);
  }
  // The renderer lets the light of the night in from 6 to 13 degrees. With that it does not fall below a half before dusk is as bright.
  const letsIn = (height) => { const x = Math.min(1, Math.max(0, (Math.sin(-height * Math.PI / 180) - 0.1) / 0.13)); return x * x * (3 - 2 * x); };
  for (let height = -40; height <= -7.5; height += 0.5) assert.ok(at('deepBlueNight', 'clearDay', 0.3, height)[1] * letsIn(height) > times / 2, `at ${height} degrees`);
  // Between two nights time decides, and by day nothing is lifted.
  near(at('deepBlueNight', 'moonlitClouds', 0.5, -40)[0], -7.45);
  assert.deepEqual(at('clearDay', 'fairWeather', 0.5, 45), [-6, 1, 1]);
  blend(renderer, {}, skies.clearDay, 0.5); // A sky of a game may leave out everything.
  blend(renderer, { sky: { sun: { x: 0, y: -1, z: 0 } }, darkest: -9 }, skies.clearDay, 0.5); // Or write a direction like this.
  near(renderer.effects.exposure.minimum, -6);
  // The numbers are those of skies.hpp.
  for (const text of ['glm::normalize(sky.sun).y)) / 8)', '- 3) / 5), times = std::exp2(11.5f * lift)', 'std::max(.1f, smooth((-up - .1f) / .13f))']) assert.ok(source.includes(text), text);
});

test('rain begins after the middle of a change and stops before its clouds are gone, as in skies.hpp', () => {
  const smooth = (x) => x * x * (3 - 2 * x), calls = [];
  const renderer = { effects: { exposure: {}, openSky: { sun: [0, 1, 0], moonlight: 1, stars: 1, look: { nightLight: 1 } } }, blendSky: (...given) => calls.push(given) };
  const near = (a, b) => assert.ok(Math.abs(a - b) < 1e-12, `${a} and ${b}`);
  for (const [from, to, sky, weather] of [['fairWeather', 'downpour', 0.7 / 0.85, smooth(0.15 / 0.45)], ['downpour', 'fairWeather', 0.55 / 0.85, 1], ['fairWeather', 'towers', 0.7, smooth(0.7)]]) {
    blend(renderer, skies[from], skies[to], 0.7);
    const [a, b, ...shares] = calls.pop();
    assert.deepEqual([a, b], [skies[from], skies[to]]);
    near(shares[0], sky);
    near(shares[1], weather);
    near(renderer.effects.exposure.compensation, skies[from].stops + (skies[to].stops - skies[from].stops) * sky);
  }
  // The numbers that say when: skies.hpp has them as well.
  for (const text of ['more > 0 ? part(0, .85f) : more < 0 ? part(.15f, 1) : part(0, 1)', 'more > 0 ? part(.55f, 1) : more < 0 ? part(0, .45f) : part(0, 1)']) assert.ok(source.includes(text), text);
});
