import assert from 'node:assert/strict';
import { cpSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { turnOn } from './turn-on.mjs';

const template = join(import.meta.dirname, '..', 'examples', 'starter', 'template');
const added = (folder, file) => {
  const before = readFileSync(join(template, file), 'utf8').split('\n'), out = [];
  for (const line of readFileSync(join(folder, file), 'utf8').split('\n')) if (line === before[0]) before.shift(); else out.push(line);
  assert.deepEqual(before, [], `${file} keeps all of its lines`);
  return out;
};

test('What the guides on sky and weather say fits the starter', () => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-turn-on-'));
  try {
    cpSync(template, folder, { recursive: true });
    turnOn(folder, ['open-sky', 'rain-and-snow']);
    assert.deepEqual(added(folder, 'CMakeLists.txt'), ['engine_stage_open_sky(game)', 'engine_stage_weather(game)']);
    assert.deepEqual(added(folder, 'raster.hpp').map((line) => line.trim()), ['q.weather = true;', 'q.openSky = true;',
      'fx.openSky.tier = engine::render::SkyTier::low;', 'fx.weather.precipitation = 10;', 'fx.groundWater.wetness = 1;']);
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});
