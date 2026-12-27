#pragma once

#include <emscripten.h>

// Some browsers answer with the whole text of a program that the driver refused, several hundred kilobytes. The
// bridge between WebGPU and WebAssembly copies such an answer to the stack, which is smaller, and the rest would go
// over the memory of the game. So the device gives short answers: the beginning, which holds the reason, and the end,
// which holds the place. Letters count in UTF-16, so 1800 of them take at most 5.4 KB there.
// It covers what the engine asks for and the bridge puts on the stack: programs that are compiled in the background
// and error scopes. Lost devices and uncaptured errors come through watch.hpp, on the heap. A host that asks for its
// device through the bridge, and not as Module.preinitializedWebGPUDevice, gets those on the stack as well.
EM_JS(void, engine_gpu_brief, (), {
  const device = Module['preinitializedWebGPUDevice'];
  if (!device || device['engineBrief']) return;
  device['engineBrief'] = true;
  const brief = (text) => text.length > 2000 ? text.slice(0, 1200) + ' ... ' + text.slice(-600) : text;
  for (const name of ['createRenderPipelineAsync', 'createComputePipelineAsync']) {
    const ask = device[name];
    device[name] = (what) => ask.call(device, what).catch((error) => {
      const text = error['message'] || "";
      throw text.length > 2000 ? new globalThis['GPUPipelineError'](brief(text), { 'reason': error['reason'] || 'internal' }) : error;
    });
  }
  const pop = device['popErrorScope'];
  device['popErrorScope'] = () => pop.call(device).then((error) =>
      error && error['message'].length > 2000 ? new error.constructor(brief(error['message'])) : error);
});
