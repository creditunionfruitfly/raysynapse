// Runs the native graph and writes the browser replay protocol; no browser or package install.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { isAbsolute, join, relative, resolve, sep } from 'node:path';
import { compare } from './compare.mjs';
import { exportReplay, sameAdapter, sequenceNames } from './native-replay-files.mjs';

const options = { player: '', shaders: '', input: '', out: '', sequence: '', reference: '' };
let software = false, debug = false;
const args = process.argv.slice(2);
for (let i = 0; i < args.length; ++i) {
  if (args[i] === '--software') { software = true; continue; }
  if (args[i] === '--debug') { debug = true; continue; }
  const key = args[i].slice(2);
  assert.ok(args[i].startsWith('--') && Object.hasOwn(options, key) && args[i + 1],
    'Usage: native-replay.mjs --player exe --shaders folder --input folder --out new/folder [--sequence name] [--software] [--debug] [--reference signed-runtime-folder]');
  options[key] = args[++i];
}
for (const key of ['player', 'shaders', 'input', 'out']) assert.ok(options[key], `--${key} is required`);
assert.equal(process.platform, 'win32', 'Native replay runs only on Windows');
const player = resolve(options.player), shaders = resolve(options.shaders), input = resolve(options.input), output = resolve(options.out);
const inside = (parent, child) => { const path = relative(parent, child); return path === '' || !isAbsolute(path) && path !== '..' && !path.startsWith(`..${sep}`); };
assert.ok(inside(resolve('out'), output) && output !== resolve('out'), '--out must be a new folder below out/');
assert.ok(!inside(input, output) && !inside(output, input), 'input and output overlap');
assert.ok(existsSync(player) && existsSync(shaders), 'Build the native replay and shaders first');
assert.ok(!existsSync(output), 'Choose a fresh output folder');
const selected = sequenceNames(input, options.sequence);
mkdirSync(output, { recursive: true });
const raw = join(output, 'raw'), logs = [], began = performance.now();
let child, timer;
function stop() {
  if (child?.exitCode === null) spawnSync('taskkill', ['/PID', String(child.pid), '/T', '/F'], { timeout: 2000, stdio: 'ignore', windowsHide: true });
}
const command = ['--input', input, '--output', raw, '--shaders', shaders,
  ...(options.sequence ? ['--sequence', options.sequence] : []), ...(software ? ['--software'] : []), ...(debug ? ['--debug'] : [])];
writeFileSync(join(output, 'command.json'), JSON.stringify({ player, args: command, selected, started: new Date().toISOString() }, null, 2) + '\n');
try {
  timer = setTimeout(() => { stop(); console.error('CHECK FAIL: native replay exceeded 570 seconds'); process.exitCode = 1; }, 570000);
  await new Promise((done, reject) => {
    child = spawn(player, command, { windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
    for (const stream of [child.stdout, child.stderr]) stream.on('data', bytes => { const text = bytes.toString(); logs.push(text); process.stdout.write(text); });
    child.once('error', reject);
    child.once('close', (code, signal) => code === 0 ? done() : reject(Error(`Native replay exited ${code ?? signal}`)));
  });
  const native = exportReplay(raw, output);
  assert.deepEqual(native.sequences.map(row => row.sequence), selected, 'native replay omitted a sequence');
  assert.equal(native.softwareAdapter, software); assert.equal(native.debug, debug);
  rmSync(raw, { recursive: true }); // Completed exports retain every raw frame exactly once.
  if (options.reference) {
    const reference = resolve(options.reference);
    sameAdapter(native, JSON.parse(readFileSync(join(reference, 'reference.json'), 'utf8')));
    const report = compare(join(output, 'port-narrow'), reference,
      { output: join(output, 'comparison'), ...(options.sequence ? { sequence: options.sequence } : {}) });
    assert.equal(report.pass, true, 'native FSR differs from the signed AMD reference; inspect comparison/report.json');
  }
  assert.ok(performance.now() - began < 570000, 'native replay exceeded 570 seconds');
  console.log(`CHECK PASS: ${native.sequences.length} native sequences exported${options.reference ? ' and matched to AMD' : ''}`);
} catch (error) {
  console.error(`CHECK FAIL: ${error.message}`); process.exitCode = 1;
} finally {
  clearTimeout(timer); stop(); writeFileSync(join(output, 'native-replay.log'), logs.join(''));
}
