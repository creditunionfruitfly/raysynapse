// What the package does around a call into its WebAssembly module, with a small module in its place.
//   node --test packages/raysynapse/native.test.mjs
import assert from 'node:assert/strict';
import { join } from 'node:path';
import test from 'node:test';
import { build } from 'esbuild';

/** A module whose calls take stack and throw as C++ does: nothing puts the stack back. */
const fake = `export default async () => {
  let stack = 1000;
  const words = new Uint32Array(64);
  return globalThis.fakeModule = {
    HEAPU8: new Uint8Array(words.buffer), HEAPU32: words, specialHTMLTargets: {},
    layoutTable: () => 0, layoutSize: () => 0,
    written: [], writeShader(name, text) { globalThis.fakeModule.written.push([name, text]); },
    stackSave: () => stack, stackRestore: (to) => { stack = to; },
    getExceptionMessage: () => ['std::runtime_error', stack > 0 ? 'The card refused' : 'garbage'], decrementExceptionRefcount() {},
    Renderer: class {
      resetHistory() { stack -= 100; if (stack < 0) throw new RangeError('memory access out of bounds'); throw { cpp: true }; }
      started() { stack -= 100; stack += 100; return true; }
      delete() {}
    },
  };
};`;

async function library() {
  const { outputFiles } = await build({
    entryPoints: [join(import.meta.dirname, 'src/native.ts')], bundle: true, write: false, format: 'esm', logLevel: 'error',
    plugins: [{ name: 'fake', setup(b) {
      b.onResolve({ filter: /\/raysynapse\.js$/ }, () => ({ path: 'fake', namespace: 'fake' }));
      b.onLoad({ filter: /^fake$/, namespace: 'fake' }, () => ({ contents: fake }));
      // The layout of the options comes from the real module, and no call here reads it.
      b.onResolve({ filter: /\/options\.js$/ }, () => ({ path: 'options', namespace: 'fake' }));
      b.onLoad({ filter: /^options$/, namespace: 'fake' }, () => ({ contents: 'export const readLayout = () => new Map(), nearest = () => "", among = () => "";' }));
    } }],
  });
  return import('data:text/javascript;base64,' + Buffer.from(outputFiles[0].contents).toString('base64'));
}

test('a call that fails again and again leaves the stack of the module as it was', async () => {
  const { Native } = await library();
  const fetched = globalThis.fetch;
  globalThis.fetch = async () => new Response(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]), { headers: { 'content-type': 'application/wasm' } });
  try {
    const native = await Native.create({}, {}, false, 'http://localhost/');
    const before = globalThis.fakeModule.stackSave();
    for (let i = 0; i < 50; ++i)
      assert.throws(() => native.run('resetHistory'), (error) => error.name === 'RaySynapseError' && error.message === 'The card refused');
    assert.equal(globalThis.fakeModule.stackSave(), before);
    assert.equal(native.run('started'), true);
  } finally {
    globalThis.fetch = fetched;
    delete globalThis.fakeModule;
  }
});

test('the optional group fetches once and is handed to the existing C++ loader in its own directory', async () => {
  const { Native } = await library(), fetched = globalThis.fetch, requests = [];
  const pack = (name) => ({ format: 2, files: [name], sets: [[0]], of: [0], shared: [], text: '@compute fn main() {}' });
  globalThis.fetch = async (input) => {
    const url = String(input); requests.push(url);
    if (url.endsWith('.wasm')) return new Response(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]), { headers: { 'content-type': 'application/wasm' } });
    return Response.json(pack(url.includes('upscaling') ? 'upscale-compose.wgsl' : 'scene.wgsl'));
  };
  try {
    const native = await Native.create({}, {}, false, 'https://test.invalid/optional/');
    await native.shaders(['base']);
    assert.ok(!requests.some((url) => url.includes('upscaling')));
    assert.equal(globalThis.fakeModule.raysynapseUpscaleGroups, undefined);
    await native.shaders(['base', 'upscaling']);
    await native.shaders(['base', 'upscaling']);
    assert.equal(requests.filter((url) => url.endsWith('/shaders/upscaling.json')).length, 1);
    assert.equal(requests.filter((url) => url.endsWith('.wasm')).length, 1);
    assert.deepEqual(globalThis.fakeModule.written.map(([name]) => name), ['scene.wgsl', 'upscaling/upscale-compose.wgsl']);
    assert.deepEqual(globalThis.fakeModule.raysynapseUpscaleGroups.get('/shaders/upscaling'), { state: 1, error: '' });
    native.delete();
  } finally { globalThis.fetch = fetched; delete globalThis.fakeModule; }
});

test('a missing optional shader group reaches the renderer as a provider refusal, leaving ordinary programs usable', async () => {
  const { Native } = await library(), fetched = globalThis.fetch;
  let attempts = 0;
  globalThis.fetch = async (input) => {
    const url = String(input);
    if (url.endsWith('.wasm')) return new Response(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]), { headers: { 'content-type': 'application/wasm' } });
    if (url.includes('upscaling')) { ++attempts; return new Response('', { status: 404 }); }
    return Response.json({ format: 2, files: ['scene.wgsl'], sets: [[0]], of: [0], shared: [], text: '@compute fn main() {}' });
  };
  try {
    const native = await Native.create({}, {}, false, 'https://test.invalid/missing/');
    await native.shaders(['base', 'upscaling']);
    await native.shaders(['base', 'upscaling']);
    assert.equal(attempts, 1, 'a failed group is not downloaded every frame or pipeline rebuild');
    assert.equal(globalThis.fakeModule.raysynapseUpscaleGroups.get('/shaders/upscaling').state, -1);
    assert.match(globalThis.fakeModule.raysynapseUpscaleGroups.get('/shaders/upscaling').error, /404/);
    assert.deepEqual(globalThis.fakeModule.written.map(([name]) => name), ['scene.wgsl']);
    native.delete();
  } finally { globalThis.fetch = fetched; delete globalThis.fakeModule; }
});


test('biased camera packs reuse their selected parent once and failed cameras keep the fallback ready', async () => {
  const { Native } = await library(), fetched = globalThis.fetch;
  const ordinary = { format: 2, files: ['camera.wgsl'], sets: [[0]], of: [0], shared: [], text: 'fn camera() {}' };
  for (const failure of [false, true]) {
    const requests = [], root = `https://test.invalid/parent-${failure}/`;
    globalThis.fetch = async (input) => {
      const url = String(input); requests.push(url);
      if (url.endsWith('.wasm')) return new Response(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]), { headers: { 'content-type': 'application/wasm' } });
      if (url.endsWith('/upscale-plain.json')) {
        if (failure) return new Response('', { status: 404 });
        return Response.json({ format: 2, parent: 'plain', files: ['upscale-camera.wgsl'], sets: [[0]], of: [0], shared: [[0, 1, 1]], text: 'fn bias() {}' });
      }
      if (url.endsWith('/plain.json')) return Response.json(ordinary);
      return Response.json({ ...ordinary, files: [url.endsWith('/upscaling.json') ? 'upscale-compose.wgsl' : 'base.wgsl'], text: 'fn base() {}' });
    };
    try {
      const native = await Native.create({}, {}, false, root);
      await native.shaders(['base', 'plain', 'upscaling', 'upscale-plain']);
      await native.shaders(['base', 'plain', 'upscaling', 'upscale-plain']);
      for (const name of ['plain', 'upscaling', 'upscale-plain'])
        assert.equal(requests.filter((url) => url.endsWith(`/shaders/${name}.json`)).length, 1);
      assert.equal(globalThis.fakeModule.raysynapseUpscaleGroups.get('/shaders/upscaling').state, failure ? -1 : 1);
      assert.ok(globalThis.fakeModule.written.some(([name]) => name === 'camera.wgsl'));
      const biased = globalThis.fakeModule.written.find(([name]) => name === 'upscaling/upscale-camera.wgsl');
      if (failure) assert.equal(biased, undefined);
      else assert.equal(biased[1], 'fn bias() {}\nfn camera() {}');
      native.delete();
    } finally { globalThis.fetch = fetched; delete globalThis.fakeModule; }
  }
});

test('overlapping camera downloads cannot erase a provider refusal', async () => {
  const { Native } = await library(), fetched = globalThis.fetch;
  const pack = (name) => ({ format: 2, files: [name], sets: [[0]], of: [0], shared: [], text: 'fn valid() {}' });
  let release;
  const delayed = new Promise((resolve) => { release = resolve; });
  globalThis.fetch = async (input) => {
    const url = String(input);
    if (url.endsWith('.wasm')) return new Response(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]), { headers: { 'content-type': 'application/wasm' } });
    if (url.endsWith('/upscale-plain.json')) return new Response('', { status: 404 });
    if (url.endsWith('/upscale-grid-base.json')) {
      await delayed;
      return Response.json({ ...pack('upscale-camera-grid.wgsl'), parent: 'grid-base' });
    }
    return Response.json(pack(url.endsWith('/base.json') ? 'base.wgsl' : 'other.wgsl'));
  };
  try {
    const native = await Native.create({}, {}, false, 'https://test.invalid/race-review/');
    await native.shaders(['base', 'upscaling', 'upscale-base']);
    const bad = native.shaders(['upscale-plain']), good = native.shaders(['upscale-grid-base']);
    await bad;
    assert.equal(globalThis.fakeModule.raysynapseUpscaleGroups.get('/shaders/upscaling').state, -1);
    release();
    await good;
    assert.equal(globalThis.fakeModule.raysynapseUpscaleGroups.get('/shaders/upscaling').state, -1, 'another successful fetch cannot erase the refusal');
    native.delete();
  } finally { release(); globalThis.fetch = fetched; delete globalThis.fakeModule; }
});
