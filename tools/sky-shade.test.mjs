import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import test from 'node:test';

// Clouds of an open sky shade the sun and the moon. A program that adds this light somewhere has to ask for that shade, or a room
// under a closed deck gets the bounce of full sunshine. So every shader that names the light is in this list.
const folder = new URL('../engine/device/shaders/', import.meta.url), light = /frame\.radiance\.(rgb|xyz)/;
const known = {
  'air-light.slang': 'airSun() for fog, smoke and rain, which ask cloudSun()',
  'bounce.slang': 'cloudLeft',
  'diffuse.slang': 'UNDER_CLOUDS',
  'fog.slang': 'cloudSun(',
  'path-lights.slang': 'airSunShare(',
  'transport.slang': 'airSunShare(',
  'resolve-input.slang': 'a value for the resolve of a host',
  'atmosphere.slang': 'never with an open sky', 'forward.slang': 'never with an open sky', 'queries.slang': 'never with an open sky',
};

test('what the sun lights asks for the shade of clouds', () => {
  const read = (name) => readFileSync(new URL(name, folder), 'utf8'), named = readdirSync(folder).filter((name) => name.endsWith('.slang') && light.test(read(name)));
  assert.deepEqual(named.sort(), Object.keys(known).sort(), 'A shader that names the light of the sun is new or gone. See how it asks for the shade');
  for (const [name, word] of Object.entries(known)) if (!word.includes(' ')) assert.ok(read(name).includes(word), `${name} asks for the shade`);
  for (const name of ['fog-passes.slang', 'volume-light.slang', 'weather-rain.slang']) assert.ok(read(name).includes('airSun()') && read(name).includes('cloudSun('), `${name} asks for the shade`);
  const added = read('diffuse.slang').split('\n').filter((line) => /=frame\.radiance\.rgb\*/.test(line));
  assert.equal(added.length, 3, 'It finds the sun at the hits of rays');
  assert.ok(added.every((line) => line.includes('UNDER_CLOUDS(')), 'All of them stand under clouds');
  assert.match(read('ambient-occlusion.slang'), /light\+=direct UNDER_CLOUDS\(/);
});
