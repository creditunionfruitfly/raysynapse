// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import test from 'node:test';
import {PNG} from 'pngjs';
import {effectKinds,effectSettings,effectNames,selectedEffects,effectResult,effectTriptych} from './diagnostic-native-effects.mjs';

const catalog=['air','blend','finish'].flatMap(group=>{
  const source=readFileSync(new URL(`effects-${group}.hpp`,import.meta.url),'utf8').split(`inline std::vector<EffectScene> ${group}Effects()`)[1];
  assert.ok(source,`${group} owns an effect list`);
  return [...source.matchAll(/\.name\s*=\s*"([^"]+)"|^\s*\{"([^"]+)"/gm)].map(match=>({name:match[1]??match[2],fallback:null}));
});
test('all shared effect scenes can be selected individually and as a comma-separated group',()=>{
  assert.equal(catalog.length,53);
  for(const scene of catalog)assert.deepEqual(selectedEffects(catalog,effectNames(scene.name)),[scene]);
  assert.deepEqual(selectedEffects(catalog,effectNames(catalog.map(scene=>scene.name).join(','))),catalog);
  assert.throws(()=>selectedEffects(catalog,['missing-effect']),/no effect scene/);
  for(const text of ['',',sharpen','sharpen,','sharpen,,rain','sharpen,sharpen','../sharpen','sharpen rain','--debug'])
    assert.throws(()=>effectNames(text));
});
test('software and hardware capture the intended logical frames at their own sizes',()=>{
  assert.deepEqual(effectSettings(true),{width:480,height:270,frames:24,captures:[8,24],quiet:4,samples:1});
  assert.deepEqual(effectSettings(false),{width:1920,height:1080,frames:40,captures:[8,24,40],quiet:12,samples:4});
});
function result(scene,settings=effectSettings(true)) {
  return Object.fromEntries(effectKinds.map(kind=>{
    const absent=kind==='samples';
    const state={active:absent?'off':kind==='fsr'&&!scene.fallback?'fsr31':kind==='temporal'?'temporal':'stock',
      reason:kind==='fsr'?(scene.fallback??'none'):'none',detail:'',requestedMode:absent?0:2,
      preparing:false,heldLastPicture:false,outputWidth:absent?0:settings.width,outputHeight:absent?0:settings.height};
    const frames=Array.from({length:settings.frames},(_,i)=>({frame:i+1,views:1,state:{...state},cloudsComing:false,
      rasterSamples:absent?settings.samples:1,allocations:0,compilations:0,rootSignatures:0}));
    return [kind,{state,warm:settings.quiet,held:0,frames}];
  }));
}
test('FSR effects and declared fallbacks satisfy the same final acceptance as the browser',()=>{
  for(const scene of [{name:'sharpen',fallback:null},{name:'atmosphere',fallback:'requiresNativeSize'}])
    effectResult(scene,result(scene),effectSettings(true));
  const scene={name:'sharpen',fallback:null},wrong=result(scene);wrong.fsr.state.active=wrong.fsr.frames.at(-1).state.active='stock';
  assert.throws(()=>effectResult(scene,wrong,effectSettings(true)),/FSR does not draw/);
  const leaked=result(scene);leaked.samples.frames[0].state.outputWidth=480;
  assert.throws(()=>effectResult(scene,leaked,effectSettings(true)),/absent output width/);
  effectResult(scene,result(scene,effectSettings(false)),effectSettings(false));
  for(const [software,drawn,words] of [[true,4,/one sample/],[false,1,/four samples/]]) {
    const settings=effectSettings(software),wrongSamples=result(scene,settings);wrongSamples.samples.frames[0].rasterSamples=drawn;
    assert.throws(()=>effectResult(scene,wrongSamples,settings),words);
  }
  const zeroFsr=result(scene);zeroFsr.fsr.frames[0].state.outputWidth=0;
  assert.throws(()=>effectResult(scene,zeroFsr,effectSettings(true)),/output width/);
  const fallback={name:'atmosphere',fallback:'requiresNativeSize'};
  for(const patch of [{active:'fsr31'},{reason:'memoryRefused'}]) {
    const rows=result(fallback);Object.assign(rows.fsr.state,patch);Object.assign(rows.fsr.frames.at(-1).state,patch);
    assert.throws(()=>effectResult(fallback,rows,effectSettings(true)),/fallback that it does not need|names its reason/);
  }
});
test('a held middle frame cannot be hidden by a good final picture',()=>{
  const scene={name:'sharpen',fallback:null},rows=result(scene);
  rows.fsr.frames[10].state.heldLastPicture=true;rows.fsr.held=1;
  assert.throws(()=>effectResult(scene,rows,effectSettings(true)),/a frame was not drawn/);
  rows.fsr.held=0;
  assert.throws(()=>effectResult(scene,rows,effectSettings(true)),/counts all held frames/);
});
test('missing submissions, unfinished clouds, and steady work fail in every technique',()=>{
  const scene={name:'sharpen',fallback:null};
  for(const kind of effectKinds)for(const patch of [{views:0},{cloudsComing:true},{allocations:1},{compilations:1},{rootSignatures:1}]) {
    const rows=result(scene);Object.assign(rows[kind].frames[23],patch);
    assert.throws(()=>effectResult(scene,rows,effectSettings(true)));
  }
  const short=result(scene);short.samples.frames.pop();assert.throws(()=>effectResult(scene,short,effectSettings(true)),/every measured frame/);
  const pending=result(scene);pending.fsr.frames[4].state.preparing=true;
  assert.throws(()=>effectResult(scene,pending,effectSettings(true)),/before measurement/);
});
test('PNG triptychs preserve every row and channel in samples, temporal, FSR order',()=>{
  const settings={width:3,height:2},images={};
  for(const [column,kind] of effectKinds.entries()) {
    const data=Buffer.from(Array.from({length:24},(_,i)=>(i+column*53)%256));
    images[kind]={...settings,data};
  }
  const sheet=PNG.sync.read(PNG.sync.write(effectTriptych(images,settings)));
  assert.equal(sheet.width,9);assert.equal(sheet.height,2);
  for(let y=0;y<2;++y)for(const [column,kind] of effectKinds.entries())
    assert.deepEqual(sheet.data.subarray((y*9+column*3)*4,(y*9+column*3+3)*4),images[kind].data.subarray(y*12,(y+1)*12));
  assert.throws(()=>effectTriptych({...images,fsr:undefined},settings),/picture exists/);
  assert.throws(()=>effectTriptych({...images,temporal:{...images.temporal,width:4}},settings),/picture width/);
  assert.throws(()=>effectTriptych({...images,samples:{...images.samples,data:Buffer.alloc(1)}},settings),/RGBA pixel/);
});
