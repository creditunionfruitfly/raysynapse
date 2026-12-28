// Source regressions for native ownership boundaries. Windows/WARP exercises
// their runtime behaviour; these checks cannot establish GPU correctness.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const read = (file) => readFileSync(new URL(file, import.meta.url), 'utf8');
const transport = read('transport.cpp');
const targets = read('targets.hpp');
function body(source, signature) {
  const start = source.indexOf(signature);
  assert.ok(start >= 0, signature);
  let from = start + signature.length;
  if (signature.endsWith('(')) {
    let parens = 1;
    for (; from < source.length && parens > 0; ++from) {
      if (source[from] === '(') ++parens;
      else if (source[from] === ')') --parens;
    }
  }
  const open = source.indexOf('{', from);
  let depth = 1;
  for (let i = open + 1; i < source.length; ++i) {
    if (source[i] === '{') ++depth;
    if (source[i] === '}' && --depth === 0)
      return source.slice(open + 1, i).replace(/\/\/[^\n]*/g, '');
  }
  assert.fail(`Unclosed ${signature}`);
}

test('only an upscaling resolve restores the descriptor heap it replaced', () => {
  const tail = transport.slice(transport.indexOf('transition(list, feedback, DRAWING, READ);'));
  assert.match(tail, /if\s*\(fsr\s*\|\|\s*spatial\)\s*list\.SetDescriptorHeaps\(1, heaps\);/);
});

test('a window raster switch waits for window users, not unrelated target submissions', () => {
  const switchRaster = body(transport, 'bool switchRaster()');
  assert.match(switchRaster, /context\.finished\(viewFence\(0\)\)/);
  assert.doesNotMatch(switchRaster, /context\.(?:latest|drain|wait)\s*\(/);
  const fence = body(transport, 'UINT64 viewFence(');
  assert.match(fence, /if\s*\(slot\)/);
  assert.match(fence, /targets\.at\(slot - 1\)\.flights/);
  assert.match(fence, /else\s+for\s*\(const auto& flight : slots\)/);
});

test('Off and back again retries a refusal, also when Off was never drawn', () => {
  const requests = readFileSync(new URL('../transport.cpp', import.meta.url), 'utf8');
  assert.equal(requests.match(/\+\+view(?:\.|->)edits;/g)?.length, 2, 'The window and a target count their edits');
  for (const backend of ['transport.cpp', '../webgpu/transport.cpp']) {
    const prepare = body(readFileSync(new URL(backend, import.meta.url), 'utf8'), 'upscaling::Choice Pipeline::prepareUpscale(');
    assert.match(prepare, /std::exchange\(view\.edits, edits\) != edits &&\s*\(view\.refused != UpscaleReason::none \|\| view\.stockReason != UpscaleReason::none\)/, backend);
    assert.match(prepare, /const bool edited = again \|\|/, backend);
  }
  const raster = body(transport, 'bool Pipeline::switchRaster()');
  assert.match(raster, /rasterEdits != direct\.upscale->edits/);
  assert.match(raster, /rasterReason = UpscaleReason::none;\s*impl_->rasterFault\.clear\(\)/);
});

test('history charges are cached at creation and cleared with their images', () => {
  const stock = body(transport, 'UINT64 stockBytes(');
  assert.doesNotMatch(stock, /GetResourceAllocationInfo|GetDesc|\bfor\s*\(/);
  assert.match(stock, /stockColorBytes\(slot\)\s*\+\s*stockDetail\(slot\)\.allocationBytes/);
  for (const [source, signature, field] of [
    [transport, 'd3d12::TemporalPair historyPair(', 'allocationBytes'],
    [transport, 'bool windowImages(', 'stockColorBytes'],
    [targets, 'inline TargetView createTarget(', 'stockColorBytes'],
  ]) assert.match(body(source, signature), new RegExp(`${field} = .*GetResourceAllocationInfo`));
  const release = body(transport, 'bool releaseStock(');
  assert.match(release, /stockColorBytes\(slot\) = 0/);
  assert.match(release, /spare\.window\.stockColorBytes = 0/);
  const restore = body(transport, 'bool restoreStock(');
  assert.match(restore, /stockColorBytes\(slot\) = 2 \* one/);
  assert.match(restore, /spare\.window\.stockColorBytes = stockColorBytes\(0\)/);
});

test('spatial binding refusal retries on an edit while idle off frames skip preparation', () => {
  const prepare = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  const edit = body(prepare, 'if (edited)');
  assert.match(edit, /if\s*\(!view\.part->status\(\)\.spatialReady\)\s*view\.inputColor\.Reset\(\)/);
  assert.match(prepare, /single\s*\?\s*view\.inputColor\.Get\(\) != color\.Get\(\)(?:\s*\|\|\s*view\.inputReflection\.Get\(\) != reflection\.Get\(\))?\s*:\s*bool\(view\.inputColor\)/);
});

test('both backends accept reduced FSR render extents on offscreen targets and only submit drawn targets to the batch', () => {
  const webgpu = read('../webgpu/transport.cpp');
  const pipeline = read('../pipeline.hpp');
  assert.match(body(transport, 'd3d12::TargetView* selectTarget('),
    /detail::targetViewport\(packet\.temporal\.scale,\s*target\.shape\.width,\s*target\.shape\.height,\s*packet\.upscalePrepared,\s*packet\.upscale\)/);
  assert.match(body(webgpu, 'DisplayTarget* select('),
    /detail::targetViewport\(packet\.temporal\.scale,\s*target\.shape\.width,\s*target\.shape\.height,\s*packet\.upscalePrepared,\s*packet\.upscale\)/);
  const renderTo = body(pipeline, 'void renderTo(');
  assert.match(renderTo, /if\s*\(run\([^;]+\)\)\s*batch\.add\(target\);/);
});

test('restoring temporal fallback waits for the view fence instead of drawing spatial in a loop', () => {
  const prepare = body(transport, 'upscaling::Choice Pipeline::prepareUpscale(');
  assert.match(prepare, /needsStock\s*&&\s*!stock\s*&&\s*view\.stockReason\s*==\s*UpscaleReason::notPrepared/);
  const wait = body(prepare, 'if (needsStock && !stock && view.stockReason == UpscaleReason::notPrepared)');
  assert.match(wait, /choice\.draw = false;/);
  assert.match(wait, /state\.preparing = true;/);
  assert.match(wait, /return choice;/);
  const restore = body(transport, 'bool restoreStock(');
  assert.match(restore, /if\s*\(fields\)\s*\{[^}]*bufferDesc\(bytes/);
  assert.match(body(transport, 'std::optional<UINT64> localHeadroom('), /\|\|\s*!info\.Budget/);
  const refusals = read('../../../examples/kit-check/refusals.cpp');
  assert.match(refusals, /use\.name=="Lighting and history"\s*&&\s*use\.count!=4/);
  assert.ok(refusals.indexOf('without a refusal:') < refusals.indexOf('no upscaling allocation was observed'),
    'control frame errors report before downstream allocation checks');
});
