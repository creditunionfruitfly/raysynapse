// SPDX-License-Identifier: MIT
// Uses the GPU: node examples/kit-check/upscaling/replay.mjs
// Optional artifact folder under out/, --sequence NAME|all, --tier wide|narrow|both, --dump-passes.
// --direct3d-arithmetic compares with pictures from Direct3D without the rounding of this machine's card.
// Pass dumps require one sequence and tier. Set PLAYWRIGHT_PATH to an installed package.
// Same Playwright Chromium/localhost pattern as package page tests and kit-check.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { isAbsolute, join, relative, resolve, sep } from 'node:path';
import { fileURLToPath } from 'node:url';
import { ReplayExports } from './replay-files.mjs';

const root = resolve(import.meta.dirname, '../../..');
const deadlineMs = 80000, hardLimitMs = 86000; // Leaves even Windows kill's 2 s below 90 s.
const types = { mjs: 'text/javascript', wasm: 'application/wasm', data: 'application/octet-stream' };
const html = '<!doctype html><meta charset="utf-8"><title>FSR replay</title><body>Isolated FSR input replay</body>';

function killTree(pid) {
  if (!pid) return;
  if (process.platform === 'win32') spawnSync('taskkill.exe', ['/pid', String(pid), '/T', '/F'], { stdio: 'ignore', windowsHide: true, timeout: 2000 });
  else {
    try { process.kill(-pid, 'SIGKILL'); }
    catch { try { process.kill(pid, 'SIGKILL'); } catch { /* already stopped */ } }
  }
}
const delay = (ms) => new Promise((done) => { const timer = setTimeout(done, ms); timer.unref(); });

// Runs in the page. Calculates as Direct3D's software card does: no fast arithmetic, and
// neighbouring pixels mixed with weights of 8 bits. A check of the port, never of its speed.
function likeDirect3D() {
  window.likeDirect3D = (device) => {
    const make = device.createShaderModule.bind(device);
    window.mixedReads = 0;
    device.createShaderModule = (description) => {
      let code = description.code;
      for (let from = 0; ;) {
        const at = code.slice(from).search(/textureSampleLevel\s*\(/);
        if (at < 0) break;
        const start = from + at, open = code.indexOf('(', start), commas = [];
        let depth = 0, end = open;
        for (; end < code.length; ++end) {
          if ('(['.includes(code[end])) ++depth;
          else if (')]'.includes(code[end])) { if (--depth === 0) break; }
          else if (code[end] === ',' && depth === 1) commas.push(end);
        }
        code = `${code.slice(0, start)}readMixed(${code.slice(open + 1, commas[0])},${code.slice(commas[1] + 1, end)})${code.slice(end + 1)}`;
        from = start + 'readMixed('.length;
        ++window.mixedReads;
      }
      code += `
fn readMixed(t : texture_2d<f32>, uv : vec2<f32>, level : f32) -> vec4<f32> {
  let lod = i32(level); let size = vec2<f32>(textureDimensions(t, lod));
  let p = floor((uv * size - 0.5) * 256.0 + 0.5) / 256.0; let base = floor(p); let w = p - base;
  let a = vec2<i32>(base); let last = vec2<i32>(size) - vec2<i32>(1); let zero = vec2<i32>(0);
  let c00 = textureLoad(t, clamp(a, zero, last), lod); let c10 = textureLoad(t, clamp(a + vec2<i32>(1, 0), zero, last), lod);
  let c01 = textureLoad(t, clamp(a + vec2<i32>(0, 1), zero, last), lod); let c11 = textureLoad(t, clamp(a + vec2<i32>(1, 1), zero, last), lod);
  return c00 * ((1.0 - w.x) * (1.0 - w.y)) + c10 * (w.x * (1.0 - w.y)) + c01 * ((1.0 - w.x) * w.y) + c11 * (w.x * w.y);
}
`;
      return make({ ...description, code, strictMath: true });
    };
  };
}

export async function replay(directory = join(root, 'out/upscaling-1c'), options = {}) {
  const selection = { sequence: 'all', tier: 'both', dumpPasses: false, direct3d: false, ...options };
  assert.ok(/^[a-z][a-z0-9-]{0,79}$/.test(selection.sequence), 'invalid sequence');
  assert.ok(['wide', 'narrow', 'both'].includes(selection.tier), 'invalid tier');
  assert.ok(!selection.dumpPasses || (selection.sequence !== 'all' && selection.tier !== 'both'), '--dump-passes requires one --sequence and --tier');
  directory = resolve(directory);
  const inside = relative(join(root, 'out'), directory);
  assert.ok(!isAbsolute(inside) && inside !== '..' && !inside.startsWith(`..${sep}`), 'replay artifacts must be under out/');
  for (const extension of Object.keys(types)) assert.ok(existsSync(join(directory, `upscaling-replay.${extension}`)), `Build ${directory}/upscaling-replay.${extension} first`);
  let chromium;
  try { ({ chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright')); }
  catch { throw Error('Set PLAYWRIGHT_PATH to the existing Playwright/playwright-core folder used by the package page tests; nothing is downloaded'); }
  const exports = new ReplayExports(directory, selection.dumpPasses);
  let browserServer, browser, server, timedOut = false;
  const lines = [], errors = [], pending = [];
  let metadataPrinted = false;
  const line = (text) => { for (const part of String(text).split('\n').filter(Boolean)) { lines.push(part); console.log(part); } };
  const browserLine = (text) => { if (metadataPrinted) line(text); else pending.push(text); };
  const hardTimer = setTimeout(() => {
    killTree(browserServer?.process()?.pid);
    server?.closeAllConnections(); server?.close();
    console.error('CHECK FAIL: replay exceeded 86 seconds; browser process tree stopped');
    process.exit(1);
  }, hardLimitMs);
  let timer;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => { timedOut = true; reject(Error('replay exceeded its 80-second work deadline')); }, deadlineMs);
  });
  try {
    await Promise.race([timeout, (async () => {
      server = createServer((request, response) => {
        try {
          const path = new URL(request.url, 'http://127.0.0.1').pathname;
          if (path === '/') return response.writeHead(200, { 'content-type': 'text/html' }).end(html);
          const match = path.match(/^\/upscaling-replay\.(mjs|wasm|data)$/);
          if (!match) return response.writeHead(path === '/favicon.ico' ? 204 : 404).end();
          const data = readFileSync(join(directory, path.slice(1)));
          response.writeHead(200, { 'content-type': types[match[1]], 'cache-control': 'no-store' }).end(data);
        } catch (error) {
          errors.push(error.message); browserLine(`CHECK FAIL: localhost ${error.message}`);
          response.writeHead(500).end();
        }
      });
      await new Promise((done, reject) => { server.once('error', reject); server.listen(0, '127.0.0.1', done); });
      const origin = `http://127.0.0.1:${server.address().port}`;
      // launchServer exposes a public process/kill handle for deadline cleanup.
      browserServer = await chromium.launchServer({ headless: true, channel: 'chromium', timeout: 20000,
        args: ['--enable-unsafe-webgpu', ...(selection.direct3d ? ['--enable-webgpu-developer-features'] : []), '--enable-gpu', '--ignore-gpu-blocklist', '--force-high-performance-gpu', '--disable-background-networking', ...(process.platform === 'darwin' ? ['--use-angle=metal'] : process.platform === 'win32' ? ['--use-angle=d3d11'] : [])] });
      browser = await chromium.connect(browserServer.wsEndpoint(), { timeout: 10000 });
      const page = await browser.newPage();
      page.setDefaultTimeout(75000);
      await page.route('**/*', (route) => new URL(route.request().url()).origin === origin ? route.continue() : route.abort());
      page.on('console', (message) => { if (message.type() === 'error') errors.push(message.text()); browserLine(message.text()); });
      page.on('pageerror', (error) => { errors.push(error.message); browserLine(`CHECK FAIL: page ${error.message}`); });
      await page.exposeBinding('saveReplayFrame', (_, frame) => {
        const path = exports.picture(frame); line(`CAPTURE ${relative(root, path)}`);
      });
      await page.exposeBinding('saveReplayFile', (_, frame) => exports.file(frame));
      await page.exposeBinding('saveReplayPass', (_, frame) => exports.pass(frame));
      await page.goto(origin);
      if (selection.direct3d) await page.evaluate(likeDirect3D);
      const metadata = await page.evaluate(async (direct3d) => {
        if (!navigator.gpu) return { adapter: 'WebGPU unavailable', offered: false, enabled: false };
        const adapter = await navigator.gpu.requestAdapter({ powerPreference: 'high-performance' });
        if (!adapter) return { adapter: 'no adapter', offered: false, enabled: false };
        const offered = adapter.features.has('texture-formats-tier1'), info = adapter.info;
        const label = [info?.vendor, info?.architecture, info?.device, info?.description].filter(Boolean).join(' / ') || 'adapter name withheld';
        try {
          window.replayDevice = await adapter.requestDevice({ requiredFeatures: offered ? ['texture-formats-tier1'] : [] });
          if (direct3d) window.likeDirect3D(window.replayDevice);
          return { adapter: label, offered, enabled: window.replayDevice.features.has('texture-formats-tier1'), fallback: adapter.isFallbackAdapter ?? info?.isFallbackAdapter ?? false };
        } catch (error) { return { adapter: label, offered, enabled: false, error: error.message }; }
      }, selection.direct3d);
      // The first output line precedes every Wasm check and names actual enabled support.
      line(`ADAPTER ${JSON.stringify(metadata.adapter)} BROWSER Chromium ${browser.version()} texture-formats-tier1 offered=${metadata.offered} enabled=${metadata.enabled}`);
      metadataPrinted = true;
      pending.splice(0).forEach(line);
      assert.ok(!metadata.error, metadata.error);
      assert.notEqual(metadata.fallback, true, 'hardware reference cannot use a software adapter');
      assert.ok(await page.evaluate(() => !!window.replayDevice), 'no WebGPU device');
      await page.evaluate(async (selection) => {
        window.replayFinished = false; window.replayCode = null; window.replayCaptures = []; window.replayCaptureErrors = [];
        const base64 = (bytes) => {
          const chunks = [];
          for (let at = 0; at < bytes.length; at += 32768) chunks.push(String.fromCharCode(...bytes.subarray(at, at + 32768)));
          return btoa(chunks.join(''));
        };
        const save = (promise) => window.replayCaptures.push(promise.catch((error) => { window.replayCaptureErrors.push(error.message); }));
        const { default: create } = await import('/upscaling-replay.mjs');
        await create({ preinitializedWebGPUDevice: window.replayDevice,
          replaySequence: selection.sequence, replayTier: selection.tier, replayDumpPasses: selection.dumpPasses,
          print: (text) => console.log(text), printErr: (text) => console.error(text),
          onAbort: (why) => { console.error(`CHECK FAIL: Wasm abort ${why}`); window.replayCode = 1; window.replayFinished = true; },
          onExit: (code) => { window.replayCode = code; window.replayFinished = true; },
          onReplayFrame: (frame) => {
            // Copy synchronously: C++ frees its display bytes when this hook returns.
            // These are already sRGB display bytes; canvas only encodes the PNG.
            const canvas = document.createElement('canvas');
            canvas.width = frame.width; canvas.height = frame.height;
            canvas.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(frame.rgba), frame.width, frame.height), 0, 0);
            const copy = { name: frame.name, tier: frame.tier, sequence: frame.sequence, frame: frame.frame, width: frame.width, height: frame.height,
              png: canvas.toDataURL('image/png').slice('data:image/png;base64,'.length) };
            save(window.saveReplayFrame(copy));
          },
          onReplayFile: (frame) => { const { bytes, ...metadata } = frame; save(window.saveReplayFile({ ...metadata, base64: base64(bytes) })); },
          onReplayPass: (frame) => { const { bytes, ...metadata } = frame; save(window.saveReplayPass({ ...metadata, base64: base64(bytes) })); },
        });
      }, selection);
      await page.waitForFunction(() => window.replayFinished);
      const result = await page.evaluate(async () => {
        await Promise.all(window.replayCaptures);
        return { code: window.replayCode, errors: window.replayCaptureErrors };
      });
      assert.deepEqual(result.errors, []);
      assert.deepEqual(errors, [], 'no browser/Wasm validation errors');
      const saved = exports.finish();
      line(`CHECK PASS: exports complete; ${saved.sequences} sequences, ${saved.files} binary files, ${saved.pictures} PNGs, ${saved.bytes} disk bytes`);
      assert.equal(result.code, 0, 'replay checks failed; inspect the preceding CHECK lines and PNGs');
      line('CHECK PASS: replay runs correctly; exit 0 does not judge picture quality. Waiting for the AMD reference.');
    })()]);
  } finally {
    clearTimeout(timer);
    server?.closeAllConnections();
    const closed = Promise.allSettled([browser?.close(), browserServer?.close(), server && new Promise((done) => server.close(done))]);
    await Promise.race([closed, delay(4000)]);
    if (browserServer?.process()?.exitCode === null) {
      await Promise.race([browserServer.kill(), delay(1000)]);
      if (browserServer.process()?.exitCode === null) killTree(browserServer.process().pid);
    }
    server?.closeAllConnections();
    writeFileSync(join(directory, `replay-${selection.sequence}-${selection.tier}${selection.dumpPasses ? '-passes' : ''}.log`), lines.join('\n') + '\n');
    clearTimeout(hardTimer);
    if (timedOut) process.exitCode = 1;
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    let directory;
    const options = {};
    for (let at = 2; at < process.argv.length; ++at) {
      const arg = process.argv[at];
      if (arg === '--sequence' || arg === '--tier') {
        assert.ok(at + 1 < process.argv.length, `${arg} requires a value`);
        options[arg.slice(2)] = process.argv[++at];
      } else if (arg === '--dump-passes') options.dumpPasses = true;
      else if (arg === '--direct3d-arithmetic') options.direct3d = true;
      else if (!arg.startsWith('-') && !directory) directory = arg;
      else throw Error(`Unknown replay argument: ${arg}`);
    }
    await replay(directory, options);
  } catch (error) { console.error(`CHECK FAIL: ${error.message}`); process.exitCode = 1; }
}
