// SPDX-License-Identifier: MIT
// Read-only checks on a completed run. The player receives only CPU requests or invalid inputs.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync, realpathSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

const usage = 'node examples/sponza-gi/check.mjs PLAYER INPUT.pack CAPTURE_DIR';

function compare(a, b, name) {
  let changedPixels = 0, absolute = 0, peak = 0;
  for (let i = 0; i < a.length; i += 4) {
    let changed = false;
    for (let c = 0; c < 3; c++) {
      const delta = Math.abs(b[i + c] - a[i + c]);
      absolute += delta;
      peak = Math.max(peak, delta);
      if (delta) changed = true;
    }
    if (changed) changedPixels++;
  }
  assert(changedPixels > 0, name + ' did not change RGB values');
  return { changedPixels, meanAbsoluteRGB8: absolute / (3 * a.length / 4), peakRGB8: peak };
}

function check(args) {
  if (args.length === 1 && args[0] === '--help') return console.log(usage);
  assert.equal(args.length, 3, usage);
  const [player, pack, dir] = args.map(path => realpathSync(path));
  const file = join(dir, 'report.json');
  const report = JSON.parse(readFileSync(file, 'utf8'));
  assert.match(readFileSync(join(dir, 'CREDITS.md'), 'utf8'), /Sponza Addon Package Crew/);
  assert.equal(report.bulbMaterials, 1, 'Expected one light_bulb material in the Intel scene');
  const invoke = (args, failure) => {
    const { error, status, stdout, stderr } = spawnSync(player, args, {
      encoding: 'utf8', windowsHide: true, timeout: 120_000,
    });
    if (error) throw error;
    assert.equal(status, failure ? 1 : 0, args.join(' ') + '\n' + stderr);
    if (failure) assert.match(stderr, failure);
    return stdout;
  };
  assert.match(invoke(['--help']), /--inspect/);
  const scene = JSON.parse(invoke(['--inspect', pack]));
  assert.deepEqual(scene, report.scene, 'The inspected pack and the capture have different scene statistics');
  for (const key of ['draws', 'triangles', 'textures', 'materialsWithNormalMaps'])
    assert(scene[key] > 0, 'Expected a textured scene with normal maps. Check ' + key);

  // The existing directory also protects against accidental rendering if option validation regresses.
  invoke(['--inspect', file], /scene pack/i);
  invoke([pack, dir], /fresh output directory/);
  invoke([pack, dir, '--width', '4097'], /--width expects/);
  invoke([pack, dir, '--warmup', '401'], /--warmup expects/);
  invoke([pack, dir, '--timings', '241'], /--timings expects/);
  invoke([pack, dir, '--exposure', 'NaN'], /--exposure expects/);
  invoke([pack, dir, '--sun', '0', '0', '0'], /nonzero --sun/);
  invoke([pack, dir, '--eye', '1', '0', '1', '--target', '1', '3', '1'], /--eye and --target/);

  const { width, height, captures, adapter } = report;
  assert.equal(report.backend, 'D3D12');
  assert(typeof adapter === 'string' && adapter.trim() && !/WARP|Basic Render Driver/i.test(adapter),
    'Expected a hardware capture');
  for (const size of [width, height]) assert(Number.isInteger(size) && size >= 64 && size <= 4096);
  assert(Number.isInteger(report.timings) && report.timings >= 0 && report.timings <= 240);
  assert(Array.isArray(captures) && [2, 3].includes(captures.length));
  const names = ['off.png', 'probes.png', 'contact.png'];
  const images = captures.map((shot, i) => {
    assert.equal(shot.file, names[i]);
    if (report.taa) assert(['stock', 'shared', 'supersampled'].includes(shot.sampling));
    else if (report.taa !== undefined) assert.equal(shot.sampling, 'single');
    if (i === 0) assert.equal(shot.diffuseLight, 'off');
    else {
      assert(shot.diffuseLight === 'probes' || (report.preferHardware && shot.diffuseLight === 'hardwareProbes'));
      assert(shot.diffuseBytes > 0);
    }
    assert.equal(typeof shot.diffuseLimited, 'boolean');
    assert.equal(typeof shot.lightPoints.probes, 'boolean');
    assert.equal(shot.occlusionTraced, i === 2);
    assert.equal(shot.serializedGpuMs?.length ?? 0, report.timings);
    for (const sample of shot.serializedGpuMs ?? []) {
      for (const key of ['light', 'scene', 'resolve', 'total'])
        assert(Number.isFinite(sample[key]) && sample[key] >= 0, 'Invalid GPU timestamp for ' + key);
      assert(sample.total > 0);
    }
    const data = readFileSync(join(dir, names[i]));
    assert.equal(data.readUInt32BE(16), width);
    assert.equal(data.readUInt32BE(20), height);
    const png = PNG.sync.read(data);
    assert.equal(png.data.length, width * height * 4);
    assert(png.data.some((value, j) => j % 4 !== 3 && value !== png.data[j % 4]), shot.file + ' is flat');
    return png.data;
  });
  const result = {
    adapter, width, height, technique: captures[1].diffuseLight,
    limited: captures.some(shot => shot.diffuseLimited),
    probesVsOff: compare(images[0], images[1], 'Probe light'),
  };
  if (images.length === 3) result.contactVsProbes = compare(images[1], images[2], 'Traced contact');
  console.log(JSON.stringify(result, null, 2));
}

try {
  check(process.argv.slice(2));
} catch (error) {
  console.error('sponza-gi check failed:', error.message);
  process.exitCode = 1;
}
