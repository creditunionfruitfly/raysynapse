import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

// A browser counts every texture that a pipeline's layouts name, used or not, and gives a stage 16. open-sky-tests.cpp counts the
// passes that make the clouds. These draw them into the scene, with the scene's own group beside theirs.
const read = (name) => readFileSync(new URL(`../engine/device/webgpu/${name}`, import.meta.url), 'utf8').replace(/\/\/.*/g, '');
const count = (code) => (code.match(/\bsampled\(|\bpicture\(|\bexact\(|\.texture = \{/g) ?? []).length;
const list = (code, name) => {
  const found = code.match(new RegExp(String.raw`std::array ${name}\{([\s\S]*?)\};\n`))?.[1];
  assert.ok(found, `The list ${name} is there`);
  return count(found);
};

test('what draws the sky, clouds and lightning binds at most 16 textures with the scene', () => {
  const code = read('transport.cpp'), schema = code.match(/BindGroupLayout sceneSchema\([\s\S]*?\n {4}\}/)?.[0] ?? '';
  const own = [...code.matchAll(/sceneLayout = sceneSchema\(([\s\S]*?)\);\n/g)].map(([, entries]) => count(entries));
  const more = schema.split('\n').map((line) => (/\blayout\(|\bschema\(/.test(line) ? count(line) : 0)); // A line for each.
  assert.equal(own.length, 2, 'It finds the layouts of the scene');
  const scene = Math.max(...own) + Math.max(...more) + 1; // One more without a colour image.
  assert.ok(scene >= 7, `It sees the textures of the scene: ${scene}`);
  const sky = read('open-sky.hpp'), parts = { sees: list(sky, 'sees'), layers: list(sky, 'layers'), lines: list(sky, 'lines') };
  assert.ok(Object.values(parts).every((each) => each >= 2), `It sees the textures of each: ${JSON.stringify(parts)}`);
  for (const [name, each] of Object.entries(parts)) assert.ok(scene + each <= 16, `${name}: ${each} beside the ${scene} of the scene`);
});
