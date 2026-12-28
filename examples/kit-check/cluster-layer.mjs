// SPDX-License-Identifier: MIT
// check.mjs --cluster-layer: PictureLayer::clusters drawn by kit-check --cluster-layer (cluster-layer.hpp).
// Proves more than 20 cluster colours, identical colours in two frames of a still camera, other colours once
// the camera comes much closer, and neutral grey where triangles draw instead of clusters.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { PNG } from 'pngjs';

export function checkClusterLayer(dir) {
  const { states } = JSON.parse(readFileSync(join(dir, 'cluster-layer.json'), 'utf8'));
  const image = (name) => PNG.sync.read(readFileSync(join(dir, `${name}.png`)));
  // Group colourful pixels by normalized chromaticity so shading across one cluster counts as one colour.
  const palette = (png) => {
    const counts = new Map();
    let grey = 0, coloured = 0;
    for (let i = 0; i < png.data.length; i += 4) {
      const r = png.data[i], g = png.data[i + 1], b = png.data[i + 2];
      const hi = Math.max(r, g, b), lo = Math.min(r, g, b);
      if (hi < 12) continue;
      if (hi - lo <= 2) { ++grey; continue; }
      if (hi - lo < 24) continue;
      ++coloured;
      const key = `${Math.round((r / hi) * 31)},${Math.round((g / hi) * 31)},${Math.round((b / hi) * 31)}`;
      counts.set(key, (counts.get(key) ?? 0) + 1);
    }
    const colours = new Set([...counts.entries()].filter(([, n]) => n >= 16).map(([k]) => k));
    return { colours, grey, coloured };
  };

  for (const name of ['far-a', 'far-b', 'near']) {
    assert.equal(states[name].technique, 'clusters', `${name}: ${JSON.stringify(states[name])}`);
    assert.equal(states[name].layer, 'clusters', `${name}: ${JSON.stringify(states[name])}`);
  }
  assert.equal(states.triangles.technique, 'off', `triangles: ${JSON.stringify(states.triangles)}`);
  assert.equal(states.triangles.layer, 'clusters', `triangles: ${JSON.stringify(states.triangles)}`);

  const farA = image('far-a'), farB = image('far-b'), near = image('near'), triangles = image('triangles');
  // 1. Same colours in two frames of a still camera.
  let diff = 0;
  for (let i = 0; i < farA.data.length; i += 4)
    if (farA.data[i] !== farB.data[i] || farA.data[i + 1] !== farB.data[i + 1] || farA.data[i + 2] !== farB.data[i + 2]) ++diff;
  assert.equal(diff, 0, `far-a and far-b differ at ${diff} pixels under a still camera`);

  // 2. More than 20 distinct cluster colours, beside a neutral-grey triangle plate.
  const farSet = palette(farA), nearSet = palette(near), triSet = palette(triangles);
  assert(nearSet.colours.size > 20, `near shows only ${nearSet.colours.size} cluster colours (need > 20)`);
  assert(farSet.colours.size > 10, `far-a shows only ${farSet.colours.size} cluster colours`);
  assert(nearSet.grey > 5000, `near shows only ${nearSet.grey} neutral-grey plate pixels`);

  // 3. Other colours after the camera came much closer (clusters split into finer ones).
  const added = [...nearSet.colours].filter((c) => !farSet.colours.has(c));
  assert(added.length > 20, `only ${added.length} new colours appeared after moving closer (far ${farSet.colours.size}, near ${nearSet.colours.size})`);

  // 4. What draws from triangles is neutral grey.
  assert.equal(triSet.coloured, 0, `triangles has ${triSet.coloured} coloured pixels`);
  assert(triSet.grey > 50000, `triangles shows only ${triSet.grey} grey pixels`);

  console.log(`cluster-layer: far ${farSet.colours.size} colours (0 pixels changed in second still frame), near ${nearSet.colours.size} colours (${added.length} new after moving closer), triangles ${triSet.grey} neutral-grey pixels and 0 coloured`);
}
