// SPDX-License-Identifier: MIT
// Which programs engine/device/stage.cmake builds for a game. Nothing is compiled.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

const project = fileURLToPath(new URL('staging', import.meta.url));
const cmake = spawnSync('cmake', ['--version']).status === 0;
const lists = browser => {
  const folder = mkdtempSync(join(tmpdir(), 'raysynapse-staging-'));
  try {
    const run = spawnSync('cmake', ['-S', project, '-B', folder, `-DBROWSER=${browser ? 'ON' : 'OFF'}`], { encoding: 'utf8' });
    assert.equal(run.status, 0, run.stderr);
    return Object.fromEntries([...run.stdout.matchAll(/^-- (none|last|first|twice): (.*)$/gm)].map(([, name, files]) => [name, files.trim().split(' ')]));
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
};
const cameras = files => files.filter(f => /center-pages-ps/.test(f)).sort();

test('Only a game that stages ray shadows gets cameras that read rays', { skip: !cmake && 'needs CMake' }, () => {
  const { none, last, first, twice } = lists(false);
  assert(!none.some(f => f.includes('rays-')), 'a game without rays builds nothing more');
  const base = cameras(none);
  // Grid, baked light, the program for the sun alone and the plain one of a material.
  for (const name of ['physical', 'bare-physical', 'grid-physical', 'bare-grid-physical', 'baked-physical', 'lobes', 'grid-lobes', 'baked-lobes',
    'material-host', 'plain-material-host', 'grid-material-host', 'baked-material-host',
    // Those that keep the lobes of their material and those that look behind their surface.
    'material-kept-lobes', 'grid-material-kept-lobes', 'baked-material-kept-lobes', 'material-seeing', 'grid-material-seeing'])
    assert(base.includes(name + '-center-pages-ps.dxil'), name);
  const second = base.map(f => f.startsWith('bare-') ? f.replace('bare-', 'bare-rays-') : 'rays-' + f);
  const all = [...base, ...second].sort();
  for (const [name, files] of Object.entries({ last, first, twice })) {
    assert.deepEqual([...new Set(cameras(files))], all, name + ': one more for each camera with shadow pages, in any order of the calls');
    const made = files.filter(f => f.includes('rays-'));
    assert.equal(new Set(made).size, made.length, name + ' builds none twice');
    assert(files.includes('ray-first.dxil'), name);
  }
  assert(!last.some(f => /rays-.*scene-ps/.test(f)), 'rays need shadow pages');
  assert(last.includes('behind-depth-ps.dxil') && !last.includes('rays-behind-depth-ps.dxil'), 'a program that shades nothing has no second one');
});

test('A browser gets no such cameras', { skip: !cmake && 'needs CMake' }, () => {
  const { none, last } = lists(true);
  assert(none.length > 8);
  assert.deepEqual(last, none);
});

test('The check of the installed package asks for every stock effect', () => {
  const read = file => readFileSync(new URL('../engine/device/' + file, import.meta.url), 'utf8');
  const asked = read('tests/installed/CMakeLists.txt');
  // Of these the game writes the shader itself, so the package has no program.
  const own = ['shaders', 'resolve', 'field', 'field_graph', 'field_program'];
  const effects = [...read('stage.cmake').matchAll(/^function\(engine_stage_(\w+)/gm)].map(([, name]) => name);
  assert(effects.length > 30);
  assert.deepEqual(effects.filter(name => !own.includes(name) && !asked.includes(`\nengine_stage_${name}(`)), []);
});
