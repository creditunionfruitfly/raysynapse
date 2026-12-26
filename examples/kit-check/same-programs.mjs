// SPDX-License-Identifier: MIT
// Does a change to the engine leave the programs of games that do not use it alone? Compares every shader program of the
// kit check, for Windows and for browsers, with that of an engine before the change, as the text that Slang makes of it.
//   node same-programs.mjs <folder of the engine before> <new folder> [windows|web]... [--jobs=3] [--only=<part of a name>] [--keep=<folder>] [--minutes=<n>] [--wanted=<name>,...]
// It needs CMake, Ninja, Slang and for `web` the Emscripten SDK, on any computer. Nothing is linked or drawn, and Windows
// is not needed for its programs. A program whose sources and options are the same byte for byte is not compiled twice.
// It prints programs that differ and that are gone, and what each player ships that it did not ship before. A full run
// takes about an hour on a laptop. With --keep the next run finds the texts that it needs again in that folder. So
// --keep and --minutes together do the work in parts: it stops after that time, ends with 3 and goes on in the next run.
// --wanted names programs that may differ, without their endings: they are listed and do not fail.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { availableParallelism } from 'node:os';
import { basename, dirname, join, resolve } from 'node:path';

const args = process.argv.slice(2), option = (name, otherwise) => args.find((a) => a.startsWith(`--${name}=`))?.slice(name.length + 3) ?? otherwise;
const [before, out, ...kinds] = args.filter((a) => !a.startsWith('--')), only = option('only', ''), keep = option('keep', ''), minutes = Number(option('minutes', 'Infinity')), end = Date.now() + 60000 * minutes, wanted = option('wanted', '').split(',').filter(Boolean), jobs = Number(option('jobs', Math.min(3, availableParallelism())));
if (minutes < Infinity && !keep) throw new Error('--minutes needs --keep, or the next run starts again');
if (!before || !out || kinds.some((k) => k !== 'windows' && k !== 'web')) {
  console.error('Usage: node same-programs.mjs <folder of the engine before> <new folder> [windows|web]... [--jobs=3] [--only=<part of a name>] [--keep=<folder>] [--minutes=<n>] [--wanted=<name>,...]');
  process.exit(2);
}
const here = import.meta.dirname, roots = { now: resolve(here, '../..'), before: resolve(before) };
mkdirSync(out, { recursive: minutes < Infinity });
if (keep) mkdirSync(keep, { recursive: true });

// The commands of a build without running them. A Mac or Linux compiler stands in for that of Windows, which compiles nothing here.
function configure(kind, name) {
  const folder = resolve(out, `${kind}-${name}`), common = ['-S', here, '-B', folder, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', `-DRAYSYNAPSE_ROOT=${roots[name]}`];
  const windows = process.platform === 'win32' ? [] : ['-DCMAKE_SYSTEM_NAME=Windows', '-DCMAKE_SYSTEM_PROCESSOR=AMD64', '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_CXX_COMPILER_WORKS=1',
    '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY', '-DCMAKE_CXX_SCAN_FOR_MODULES=OFF'];
  const made = kind === 'web' ? spawnSync('emcmake', ['cmake', ...common], { encoding: 'utf8', shell: process.platform === 'win32' }) : spawnSync('cmake', [...common, ...windows], { encoding: 'utf8' });
  assert.equal(made.status, 0, `${kind} ${name}: ${made.error ?? made.stderr?.slice(-2000)}`);
  const list = spawnSync('ninja', ['-C', folder, '-t', 'commands'], { encoding: 'utf8', maxBuffer: 1 << 30 });
  assert.equal(list.status, 0, list.stderr);
  return { folder, lines: list.stdout.split('\n') };
}
const words = (text) => [...text.matchAll(/"((?:[^"\\]|\\.)*)"|(\S+)/g)].map((m) => m[1] ?? m[2]);
// Every slangc command, by the name of what it writes.
function programs({ folder, lines }, name) {
  const found = new Map();
  for (const line of lines) for (const part of line.split(' && ')) {
    if (!/slangc(\.exe)?"? /.test(part)) continue;
    const [tool, source, ...rest] = words(part), at = rest.indexOf('-o'), file = rest[at + 1];
    rest.splice(at, 2);
    const plain = (text) => text.replaceAll(folder, '<build>').replaceAll(roots[name], '<engine>');
    found.set(plain(resolve(folder, file)), { tool, source, options: rest, said: plain([source, ...rest].join(' ')), name, folder });
  }
  return found;
}
// What each player copies beside itself or into its download, by the folder it goes to.
function shipped({ folder, lines }) {
  const all = new Map();
  for (const line of lines) for (const part of line.split(' && ')) if (part.includes('copy_if_different')) {
    const list = words(part), to = list.at(-1).replaceAll('\\', '/').replace(folder.replaceAll('\\', '/'), '').replace(/^\//, '');
    for (const word of list) if (/\.(dxil|wgsl)$/.test(word)) all.set(to, (all.get(to) ?? new Set()).add(basename(word)));
  }
  return all;
}
// The source with everything it includes, whichever of it the options leave out.
const files = new Map(), read = (path) => { if (!files.has(path)) files.set(path, existsSync(path) ? readFileSync(path, 'utf8') : null); return files.get(path); };
function sources({ source, options }) {
  const folders = options.flatMap((o, i) => o === '-I' ? [options[i + 1]] : []), seen = new Map();
  const visit = (path) => {
    if (seen.has(path)) return;
    const text = read(path);
    seen.set(path, text);
    for (const [, name] of text.matchAll(/^\s*#\s*include\s+"([^"]+)"/gm)) {
      const next = [dirname(path), ...folders].map((f) => resolve(f, name)).find((p) => read(p) !== null);
      if (next) visit(next);
    }
  };
  visit(resolve(source));
  return [...seen.values()].join('\0');
}
async function text(program, kind, file) {
  const kept = keep && join(resolve(keep), createHash('sha256').update([kind, program.said, sources(program)].join('\0')).digest('hex'));
  if (kept && existsSync(kept)) return readFileSync(kept, 'utf8');
  const options = [...program.options];
  options[options.indexOf('-target') + 1] = kind === 'web' ? 'wgsl' : 'hlsl';
  if (kind === 'windows') options.splice(options.indexOf('-profile'), 2);
  const said = [];
  const code = await new Promise((done) => {
    const child = spawn(program.tool, [program.source, ...options, '-line-directive-mode', 'none', '-o', file], { cwd: program.folder });
    child.stderr.on('data', (chunk) => said.push(chunk));
    child.once('error', (error) => { said.push(String(error)); done(-1); }).once('exit', done);
  });
  assert.equal(code, 0, `${program.name} ${basename(file)}: ${said.join('').slice(0, 2000)}`);
  const made = readFileSync(file, 'utf8');
  if (kept) writeFileSync(kept, made);
  return made;
}

let failed = 0, rest = 0;
for (const kind of kinds.length ? kinds : ['windows', 'web']) {
  const builds = { now: configure(kind, 'now'), before: configure(kind, 'before') };
  const now = programs(builds.now, 'now'), old = programs(builds.before, 'before'), waiting = [...old].filter(([file]) => file.includes(only));
  const count = { unchanged: 0, same: 0 }, differ = [], gone = [];
  await Promise.all(Array.from({ length: jobs }, async () => {
    for (let next; Date.now() < end && (next = waiting.shift());) {
      const [file, was] = next, is = now.get(file), name = file.replace('<build>/', '');
      if (!is) { gone.push(name); continue; }
      if (is.said === was.said && sources(is) === sources(was)) { ++count.unchanged; continue; }
      const place = join(resolve(out), `${kind}-${name.replaceAll('/', '~')}`);
      const [a, b] = [await text(is, kind, `${place}.now`), await text(was, kind, `${place}.before`)];
      if (a === b) ++count.same; else differ.push(`${name}, ${b.length} characters before and ${a.length} now`);
    }
  }));
  rest += waiting.length;
  const [ships, shipsBefore] = [shipped(builds.now), shipped(builds.before)], fresh = [...now.keys()].filter((file) => !old.has(file)).map((file) => basename(file));
  console.log(`${kind}: ${old.size} programs before. ${count.unchanged} have the same sources, ${count.same} more the same text, ${differ.length} differ, ${gone.length} are gone, ${fresh.length} are new${waiting.length ? `, ${waiting.length} still to compare` : ''}`);
  const expected = (line) => wanted.includes(basename(line.split(',')[0]).replace(/\.\w+$/, ''));
  for (const line of differ.sort()) console.log(`  ${expected(line) ? 'WANTED ' : 'DIFFERS'}  ${line}`);
  for (const line of gone.sort()) console.log(`  GONE     ${line}`);
  for (const [player, had] of shipsBefore) {
    const more = [...ships.get(player) ?? []].filter((f) => !had.has(f)).sort(), less = [...had].filter((f) => !ships.get(player)?.has(f)).sort();
    if (more.length || less.length) console.log(`  ${player} ships ${more.length} more: ${more.join(' ') || '-'}${less.length ? `, and no longer ${less.join(' ')}` : ''}`);
  }
  writeFileSync(join(out, `${kind}.json`), JSON.stringify({ before: old.size, ...count, differ, gone, fresh }, null, 1));
  failed += differ.filter((line) => !expected(line)).length + gone.length;
}
assert.equal(failed, 0, `${failed} programs are not those of the engine before`);
if (rest) {
  console.log(`${rest} programs are still to compare. Run it again.`);
  process.exitCode = 3;
}
