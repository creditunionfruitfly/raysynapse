import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import test from 'node:test';

// A game without a sky does not download its code. The linker leaves a file out only while no other file reaches into it, so
// in a browser the sky and the weather are asked for through parts.hpp alone.
const engine = new URL('../engine/device/', import.meta.url), read = (name, from = engine) => readFileSync(new URL(name, from), 'utf8');

test('nothing but its own file reaches into the sky and the weather', () => {
  assert.match(read('stage.cmake'), /TOLOWER "raysynapse_\$\{kind\}" code\)\s+target_link_options\([^\n]*--undefined=\$\{code\}/);
  const inside = readdirSync(new URL('webgpu/', engine)).filter((name) => /\.[ch]pp$/.test(name));
  for (const part of ['open-sky', 'weather']) {
    assert.deepEqual(inside.filter((name) => read(`webgpu/${name}`).includes(`#include "${part}.hpp"`)), [`${part}.cpp`], `Ask for ${part}.hpp through parts.hpp`);
    const symbol = `raysynapse_${part.replace('open-', '')}`;
    assert.ok(read(`webgpu/${part}.cpp`).includes(`extern const int ${symbol};`));
    assert.match(read('stage.cmake'), new RegExp(`_engine_stage_air\\(\\$\\{target\\} ${symbol.slice(11).toUpperCase()} `), `A game that stages ${part} links it`);
    assert.ok(read('../packages/raysynapse/native/CMakeLists.txt', new URL('../', engine)).includes(`--undefined=${symbol}`), `The TypeScript package links ${part}`);
  }
});
