// SPDX-License-Identifier: MIT
// index.html?lamps=cost: what the shadows of lamps cost on this computer. The scene and its cases are in lamps.hpp.
// Every frame waits for the graphics card, and each case is compared with the same lamps without shadows.
// Browsers round their clock to a tenth of a millisecond, so the middle half of the times is averaged.
const middle = (list) => {
  const half = list.toSorted((a, b) => a - b).slice(list.length >> 2, list.length - (list.length >> 2));
  return half.reduce((sum, time) => sum + time, 0) / half.length;
};

// quick is a look at whether everything works. Its times mean nothing.
export async function lampTimes(mod, device, show = () => {}, quick = false) {
  const queue = device.queue, submit = queue.submit.bind(queue), read = (pointer) => mod.UTF8ToString(pointer);
  const plan = JSON.parse(read(mod._lampsPlan())), frames = quick ? 10 : 40, skip = quick ? 2 : 10, rounds = quick ? 2 : 5;
  const querySet = device.createQuerySet({ type: 'timestamp', count: 2 * frames });
  const size = 16 * frames;
  const resolved = device.createBuffer({ size, usage: GPUBufferUsage.QUERY_RESOLVE | GPUBufferUsage.COPY_SRC });
  const back = device.createBuffer({ size, usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
  // The end of an empty pass before the frame and the start of one after it, as in ../starter/review/tiers.mjs, whose times
  // on a Mac were good.
  const mark = (i) => {
    const encoder = device.createCommandEncoder();
    encoder.beginComputePass({ timestampWrites: { querySet, [i % 2 ? 'beginningOfPassWriteIndex' : 'endOfPassWriteIndex']: i } }).end();
    return encoder.finish();
  };
  const play = async (which) => {
    for (let i = 0; i < frames; ++i) {
      // Both marks lie in the submissions of the frame, and the last submission leaves the last mark. With one of its
      // own before the frame, the card would wait for the browser to record it, and the wait would count.
      let first = true;
      queue.submit = (commands) => {
        submit([...(first ? [mark(2 * i)] : []), ...commands, mark(2 * i + 1)]);
        first = false;
      };
      const drawn = mod._lampsDraw(which, Number(i === 0));
      queue.submit = submit;
      if (!drawn || window.errors.length) throw Error(window.errors.join('\n') || 'The yard did not draw');
      await queue.onSubmittedWorkDone();
    }
    const encoder = device.createCommandEncoder();
    encoder.resolveQuerySet(querySet, 0, 2 * frames, resolved, 0);
    encoder.copyBufferToBuffer(resolved, 0, back, 0, size);
    submit([encoder.finish()]);
    await back.mapAsync(GPUMapMode.READ);
    const stamps = new BigUint64Array(back.getMappedRange());
    const pairs = Array.from({ length: frames }, (_, i) => [stamps[2 * i], stamps[2 * i + 1]]);
    back.unmap();
    const bad = pairs.filter(([start, end]) => !start || end <= start).length;
    if (bad) throw Error(`The graphics card gave no usable time for ${bad} of ${frames} frames, so nothing can be measured here.`);
    return pairs.slice(skip).map(([start, end]) => Number(end - start) / 1e6);
  };
  const result = [];
  for (const [s, stage] of plan.stages.entries()) {
    show(`${stage.name} …`);
    if (!mod._lampsOpen(s)) throw Error(window.errors.join('\n') || 'The yard did not open');
    const times = plan.cases.map(() => []);
    for (let round = 0; round < rounds; ++round) // The first round compiles and does not count.
      for (const c of stage.cases) {
        const list = await play(c);
        if (round) times[c].push(...list);
      }
    const rows = stage.cases.map((c) => ({ name: plan.cases[c].name, frame: middle(times[c]), shadows: middle(times[c]) - middle(times[plan.cases[c].plain]) }));
    result.push({ stage: stage.name, rows });
    show(lampText(result));
  }
  return result;
}

export const lampText = (result) => result.map(({ stage, rows }) => `${stage}\n   frame  shadows, ms\n` +
  rows.map((r) => `${r.frame.toFixed(2).padStart(8)}${r.shadows.toFixed(2).padStart(9)}  ${r.name}`).join('\n')).join('\n\n');
