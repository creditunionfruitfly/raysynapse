import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const device = new URL('../engine/device/', import.meta.url);
const read = (name) => readFileSync(new URL(name, device), 'utf8');

function recordBody(source) {
  const start = source.indexOf('bool record(const Packet&');
  assert.ok(start >= 0, 'record() not found');
  const end = source.indexOf('\nPipeline::Pipeline(', start);
  const slice = end > start ? source.slice(start, end) : source.slice(start);
  return slice.replace(/\/\*[^]*?\*\/|\/\/[^\n]*/g, '');
}

function checkOrder(source, label) {
  const body = recordBody(source);
  const init = body.match(/auto\s+(\w+)\s*=\s*detail::constants\(/);
  assert.ok(init, `${label}: missing detail::constants() frame setup`);
  const frame = init[1];
  const reversePattern = new RegExp(`detail::reverseDepth\\(\\s*${frame}\\s*,`);
  const contactPattern = new RegExp(`detail::contactView\\(\\s*${frame}\\s*,`);
  const reversed = reversePattern.exec(body);
  const contact = contactPattern.exec(body);
  assert.ok(reversed, `${label}: missing detail::reverseDepth(${frame}, ...)`);
  assert.ok(contact, `${label}: missing detail::contactView(${frame}, ...)`);
  assert.ok(
    reversed.index < contact.index,
    `${label}: detail::reverseDepth(${frame}, ...) must come before detail::contactView(${frame}, ...)`,
  );
  // Every direct read of the frame's VP matrix in record() must also follow reverseDepth(frame, ...).
  // The open-sky block reverses its own local copy before calling cloudDepth().
  const before = body.slice(0, reversed.index);
  const directVp = new RegExp(`\\b${frame}\\.vp\\b`);
  assert.doesNotMatch(before, directVp, `${label}: ${frame}.vp is read before detail::reverseDepth(${frame}, ...)`);
  for (const helper of ['rayView', 'volumeScene', 'mirrorConstants']) {
    const call = new RegExp(`detail::${helper}\\(\\s*${frame}\\b`);
    assert.doesNotMatch(before, call, `${label}: detail::${helper}(${frame}, ...) comes before detail::reverseDepth(${frame}, ...)`);
  }
}

test('both transports reverse frame depth before contactView', () => {
  for (const file of ['webgpu/transport.cpp', 'd3d12/transport.cpp'])
    checkOrder(read(file), file);
});

test('the contract rejects contactView before reverseDepth on the frame', () => {
  const sample = `
bool record(const Packet& packet) {
    auto uniforms = detail::constants(packet);
    if (opened) {
        auto drawn = uniforms;
        if (reverse) detail::reverseDepth(drawn, packet.clipPlanes);
    }
    const auto plan = detail::contactView(uniforms, effects);
    if (reverse) detail::reverseDepth(uniforms, packet.clipPlanes);
}
Pipeline::Pipeline() {}
`;
  assert.throws(() => checkOrder(sample, 'wrong-order'), /must come before/);
  const direct = `
bool record(const Packet& packet) {
    auto frame = detail::constants(packet);
    auto m = frame.vp;
    if (reverse) detail::reverseDepth(frame, packet.clipPlanes);
    auto plan = detail::contactView(frame, effects);
}
Pipeline::Pipeline() {}
`;
  assert.throws(() => checkOrder(direct, 'early-vp'), /read before/);
});
