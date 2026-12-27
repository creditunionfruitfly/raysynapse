// SPDX-License-Identifier: MIT
// Native D3D12 + WebGPU cloud mask transition, lifecycle and ordering contracts.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import test from 'node:test';

const device = resolve(import.meta.dirname, '..');
const read = file => readFileSync(resolve(device, file), 'utf8');
const clean = text => text.replace(/\/\*[^]*?\*\//g, '').replace(/\/\/[^\n]*/g, '');
const nativeBridge = read('d3d12/upscale-part.cpp');
const webBridge = read('webgpu/upscale-part.cpp');
const nativeTransport = clean(read('d3d12/transport.cpp'));
const webTransport = clean(read('webgpu/transport.cpp'));

function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  const open = source.indexOf('{', start);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0) return clean(source.slice(open + 1, i));
  }
  assert.fail(`Unclosed ${signature}`);
}
const state = name => ({ compute: 'NON_PIXEL_SHADER_RESOURCE', pixel: 'PIXEL_SHADER_RESOURCE', writable: 'UNORDERED_ACCESS', drawing: 'RENDER_TARGET' }[name] ?? name.replace('D3D12_RESOURCE_STATE_', ''));

function transitions(source, initial) {
  const current = { ...initial };
  for (const [, resource, before, after] of source.matchAll(/transition\(list, \*((?:inputs\.|images->)\w+)\.Get\(\), (\w+), (\w+)\)/g)) {
    assert.equal(current[resource], state(before), `${resource} enters a transition in the wrong state`);
    current[resource] = state(after);
  }
  return current;
}

test('native cloud pass keeps snapshot/motion states balanced and allocates nothing while recording', () => {
  const clouds = body(nativeBridge, 'bool clouds(');
  const initial = { 'images->snapshot': 'NON_PIXEL_SHADER_RESOURCE', 'inputs.motion': 'RENDER_TARGET' };
  assert.deepEqual(transitions(clouds, initial), initial);
  assert.throws(() => transitions(clouds.replace('transition(list, *images->snapshot.Get(), writable, pixel);', ''), initial), /wrong state/);
  assert.notDeepEqual(transitions(clouds.replace('transition(list, *inputs.motion.Get(), pixel, drawing);', ''), initial), initial);
  for (const fn of ['bool prepareClouds(', 'bool clouds('])
    assert.doesNotMatch(body(nativeBridge, fn), /\b(?:tryCreate|tryBuffer|CreateCommittedResource|CreateDescriptorHeap|CreateGraphicsPipelineState|CreateComputePipelineState|make_unique|make_shared)\s*\(|\.create\s*\(/);
  assert.match(nativeBridge, /CLOUD_STRIDE = 512, CLOUD_BASE = 16, CLOUD_SLOTS = 9;/);
  assert.match(body(nativeBridge, 'void prepare('), /uploadBytes = UINT64\(FRAME_COUNT\) \* CLOUD_STRIDE;[\s\S]*?next->cloudUpload = context->tryBuffer\(uploadBytes/);
  assert.match(body(nativeBridge, 'class Shared final'), /cloudPicture\(directory \/ "upscale-cloud-picture\.dxil"\)[\s\S]*?cloudPictureProgram = build\(gpu, desc/);
  assert.match(body(nativeBridge, 'class Shared final'), /cloudMask\(directory \/ "upscale-cloud-mask\.dxil"\)[\s\S]*?cloudMaskProgram = build\(gpu, cloudDraw\)/);
  assert.match(body(nativeBridge, 'class Shared final'), /merge\.BlendOp = merge\.BlendOpAlpha = D3D12_BLEND_OP_MAX;[\s\S]*?auto cloudDraw = draw;[\s\S]*?BlendEnable = FALSE/);
});

test('both backends treat inactive clouds as ready and commit previous state only on submit', () => {
  for (const [label, source] of [['d3d12', nativeBridge], ['webgpu', webBridge]]) {
    const prepare = body(source, 'bool prepareClouds(');
    assert.match(prepare, /if \(!in\.active\) return true;/, `${label}: inactive clouds must not stall clear open-sky or low-clouds-only`);
    const submit = body(source, 'void submitted(');
    const discard = body(source, 'void discarded(');
    const reset = body(source, 'void reset(');
    assert.match(submit, /if \(cloudRecorded\) \{ cloudBefore = cloudPending; cloudValid = true; cloudRecorded = false; \}/, label);
    assert.match(discard, /cloudRecorded = false;/, label);
    assert.doesNotMatch(discard, /cloudBefore =/, label);
    assert.match(reset, /cloudValid = cloudRecorded = false;/, label);
  }
});

test('clouds borrow the snapshot only after the preceding reflections were compared', () => {
  const ordered = (text, mask, clouds, snap, save) => {
    const at = [mask, clouds, snap, save].map(call => text.indexOf(call));
    assert.ok(at[0] > 0 && at.every((value, i) => i === 0 || value > at[i - 1]), `order of ${at}`);
  };
  const d = ['upPart->reflectionMask(list, base)', 'upPart->clouds(list, flightIndex', 'upPart->snapshot(list, base)', 'upPart->reflectionSnapshot(list, base)'];
  const w = ['upPart->reflectionMask(encoder,', 'upPart->clouds(encoder,', 'upPart->snapshot(encoder,', 'upPart->reflectionSnapshot(encoder,'];
  ordered(nativeTransport, ...d); ordered(webTransport, ...w);
  assert.throws(() => ordered(webTransport.replace(w[0], '').replace(w[1], w[1] + w[0]), ...w));
  for (const [text, reflecting] of [[nativeTransport, 'reflecting'], [webTransport, 'reflections']])
    assert.ok(text.includes(`if (compositeMasks || (fsr && ${reflecting})) `), 'reflections keep their receiver depth without a compositor');
});

test('both transports run cloud masks after opaque+sky and before snapshot/over/composite', () => {
  const dPrep = nativeTransport.indexOf('upPart->prepareClouds(openSky.cloudInputs())');
  const dClouds = nativeTransport.indexOf('upPart->clouds(list, flightIndex, packet.view.reset)');
  const dSnap = nativeTransport.indexOf('upPart->snapshot(list, base)');
  const dOver = nativeTransport.indexOf('openSky.over(context, list,');
  const dComp = nativeTransport.indexOf('upPart->composite(list, base)');
  assert.ok(dPrep > 0 && dPrep < dClouds && dClouds < dSnap && dSnap < dOver && dOver < dComp, 'd3d12 cloud pass order');
  assert.match(nativeTransport, /if \(fsr && opened && pictured && upPart->clouds\(list, flightIndex, packet\.view\.reset\)\)\s*\{[^}]*rebind\(\);/);

  const wPrep = webTransport.indexOf('upPart->prepareClouds(openSky->cloudInputs())');
  const wClouds = webTransport.indexOf('upPart->clouds(encoder, packet.view.reset)');
  const wSnap = webTransport.indexOf('upPart->snapshot(encoder, images.write)');
  const wOver = webTransport.indexOf('openSky->over(encoder,');
  const wComp = webTransport.indexOf('upPart->composite(encoder, images.write)');
  assert.ok(wPrep > 0 && wPrep < wClouds && wClouds < wSnap && wSnap < wOver && wOver < wComp, 'webgpu cloud pass order');
  assert.doesNotMatch(nativeTransport, /if \(fsr && packet\.view\.reset\) upPart->reset\(\);/, 'cut resets are passed to clouds() directly');
  assert.doesNotMatch(webTransport, /if \(fsr && packet\.view\.reset\) upPart->reset\(\);/, 'cut resets are passed to clouds() directly');
});
