// SPDX-License-Identifier: MIT
// Prints the ordered JSON list of effect scene names from effects.hpp and its
// included group headers, so the workflow matrix and tests share one source.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

function parseGroupScenes(source, group) {
  const signature = source.indexOf(` ${group}Effects()`);
  assert.ok(signature >= 0, `effects-${group}.hpp: missing ${group}Effects()`);
  const returned = source.indexOf('return', signature);
  assert.ok(returned >= 0, `effects-${group}.hpp: missing return in ${group}Effects()`);
  const start = source.indexOf('{', returned);
  assert.ok(start >= 0, `effects-${group}.hpp: missing scene list in ${group}Effects()`);
  const names = [];
  let depth = 0, itemStart = -1, quote = '', escaped = false, lineComment = false, blockComment = false;
  for (let i = start; i < source.length; ++i) {
    const c = source[i], next = source[i + 1];
    if (lineComment) { if (c === '\n') lineComment = false; continue; }
    if (blockComment) { if (c === '*' && next === '/') { blockComment = false; ++i; } continue; }
    if (quote) {
      if (escaped) escaped = false;
      else if (c === '\\') escaped = true;
      else if (c === quote) quote = '';
      continue;
    }
    if (c === '/' && next === '/') { lineComment = true; ++i; continue; }
    if (c === '/' && next === '*') { blockComment = true; ++i; continue; }
    if (c === '"' || c === "'") { quote = c; continue; }
    if (c === '{') {
      ++depth;
      if (depth === 2) itemStart = i + 1;
    } else if (c === '}') {
      if (depth === 2 && itemStart >= 0) {
        const entry = source.slice(itemStart, i).replace(/^(?:\s|\/\/[^\n]*|\/\*[\s\S]*?\*\/)+/, '');
        const match = entry.match(/^(?:\.name\s*=\s*)?"([a-z0-9-]+)"/);
        assert.ok(match, `effects-${group}.hpp: scene entry without valid name: ${entry.slice(0, 60)}`);
        names.push(match[1]);
        itemStart = -1;
      }
      --depth;
      if (depth === 0) break;
    }
  }
  assert.equal(depth, 0, `effects-${group}.hpp: unclosed scene list`);
  assert.ok(names.length > 0, `effects-${group}.hpp: empty scene list`);
  return names;
}

export function catalogEffectNames(directory = import.meta.dirname) {
  const index = readFileSync(resolve(directory, 'effects.hpp'), 'utf8');
  const groups = [...index.matchAll(/^#include\s+"effects-([a-z0-9-]+)\.hpp"/gm)].map(match => match[1]);
  assert.ok(groups.length > 0, 'effects.hpp: no effects-*.hpp group headers found');
  const names = [], seen = new Set();
  for (const group of groups) {
    const source = readFileSync(resolve(directory, `effects-${group}.hpp`), 'utf8');
    for (const name of parseGroupScenes(source, group)) {
      assert.ok(!seen.has(name), `Duplicate effect scene: ${name}`);
      seen.add(name);
      names.push(name);
    }
  }
  return names;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const directory = process.argv[2] ? resolve(process.argv[2]) : import.meta.dirname;
  process.stdout.write(`${JSON.stringify(catalogEffectNames(directory))}\n`);
}
