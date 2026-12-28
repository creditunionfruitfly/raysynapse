// SPDX-License-Identifier: MIT
// Effect-run contracts and lossless side-by-side pictures, with no Windows dependency.
import assert from 'node:assert/strict';
import {steady} from './diagnostic-checks.mjs';

export const effectKinds=['samples','temporal','fsr'];
export function effectSettings(software) {
  return software ? {width:480,height:270,frames:24,captures:[8,24],quiet:4,samples:1} :
    {width:1920,height:1080,frames:40,captures:[8,24,40],quiet:12,samples:4};
}
export function effectNames(text) {
  assert.ok(typeof text==='string' && /^[a-z0-9]+(?:-[a-z0-9]+)*(?:,[a-z0-9]+(?:-[a-z0-9]+)*)*$/.test(text),
    '--effect needs comma-separated effect names');
  const names=text.split(',');
  assert.equal(new Set(names).size,names.length,'--effect repeats a scene');
  return names;
}
export function selectedEffects(catalog,names) {
  assert.ok(Array.isArray(catalog) && catalog.length>0,'the native player reports its effect catalog');
  assert.equal(new Set(catalog.map(scene=>scene.name)).size,catalog.length,'effect catalog has unique names');
  return names.map(name=>{
    const scene=catalog.find(candidate=>candidate.name===name);
    assert.ok(scene,`no effect scene ${name}: ${catalog.map(candidate=>candidate.name).join(',')}`);
    assert.ok(scene.fallback===null || typeof scene.fallback==='string','effect declares its fallback or null');
    return scene;
  });
}
export function effectResult(scene,rows,settings) {
  for(const kind of effectKinds) {
    const row=rows[kind],name=`${scene.name} ${kind}`;
    assert.ok(row,`${name} has a result`);
    assert.equal(row.frames?.length,settings.frames,`${name} records every measured frame`);
    assert.ok(Number.isInteger(row.warm) && row.warm>=settings.quiet,`${name} completed preparation`);
    for(const [i,frame] of row.frames.entries()) {
      assert.equal(frame.frame,i+1,`${name} frames are consecutive`);
      assert.equal(frame.views,1,`${name} frame ${i+1} submitted its picture`);
      assert.equal(frame.state.preparing,false,`${name} completed preparation before measurement`);
      assert.equal(frame.cloudsComing,false,`${name} waits for its cloud programs`);
      if(kind==='samples') {
        assert.equal(frame.state.active,'off',`${name} leaves upscaling absent`);
        assert.equal(frame.state.outputWidth,0,`${name} absent output width`);
        assert.equal(frame.state.outputHeight,0,`${name} absent output height`);
        assert.equal(frame.rasterSamples,settings.samples,`${name} uses ${settings.samples===4?'four samples':'one sample'}`);
      } else {
        assert.equal(frame.state.outputWidth,settings.width,`${name} output width`);
        assert.equal(frame.state.outputHeight,settings.height,`${name} output height`);
      }
      steady(frame,i+1,name);
      if(i>=7)assert.equal(frame.rootSignatures,0,`${name} steady root signature creation`);
    }
    assert.deepEqual(row.state,row.frames.at(-1).state,`${name} final state matches its last observed frame`);
    assert.equal(row.held,row.frames.filter(frame=>frame.state.heldLastPicture).length,`${name} counts all held frames`);
  }
  // These are the browser effect runner's acceptance assertions. Keeping a
  // declared fallback after it becomes unnecessary is a failure too.
  const drawn=rows.fsr.state;
  assert.equal(rows.fsr.held,0,`${scene.name}: a frame was not drawn after everything was ready`);
  if(scene.fallback) {
    assert.notEqual(drawn.active,'fsr31',`${scene.name} names a fallback that it does not need`);
    assert.equal(drawn.reason,scene.fallback,`${scene.name} names its reason`);
  } else assert.equal(drawn.active,'fsr31',`${scene.name}: FSR does not draw it: ${drawn.reason} ${drawn.detail}`);
}
export function effectTriptych(images,settings) {
  const data=Buffer.alloc(settings.width*3*settings.height*4),stride=settings.width*4;
  for(const [column,kind] of effectKinds.entries()) {
    const image=images[kind];
    assert.ok(image,`${kind} picture exists`);
    assert.equal(image.width,settings.width,`${kind} picture width`);
    assert.equal(image.height,settings.height,`${kind} picture height`);
    assert.equal(image.data.length,stride*settings.height,`${kind} has every RGBA pixel`);
    for(let y=0;y<settings.height;++y)
      data.set(image.data.subarray(y*stride,(y+1)*stride),y*stride*3+column*stride);
  }
  return {width:settings.width*3,height:settings.height,data};
}
