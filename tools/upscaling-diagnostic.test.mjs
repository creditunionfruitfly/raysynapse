// SPDX-License-Identifier: MIT
// CPU-only negative controls for the assertions of the browser check.
import assert from 'node:assert/strict';
import test from 'node:test';
import {active,steady,refused,absent,offEquivalent,initialOn,settledRecovery,recoveryBudget,sceneTiming,sceneTable,sceneBudget} from '../examples/kit-check/upscaling/diagnostic-checks.mjs';

const frame=()=>({state:{active:'fsr31',reason:'none',sceneSamples:1,requestedSamples:4,preparing:false,outputWidth:1920,outputHeight:1080},compilations:0,allocations:0});
test('active mode refuses a silent fallback, wrong samples or incomplete preparation',()=>{
  active(frame(),2,'Quality');
  const automatic=frame();automatic.state.reason='backendUnavailable';active(automatic,2,'Quality');
  for(const patch of [{active:'temporal'},{sceneSamples:4},{requestedSamples:1},{preparing:true}]) {
    const row=frame();Object.assign(row.state,patch);assert.throws(()=>active(row,2,'Quality'));
  }
});
const trace=(durations)=>({traceEvents:durations.map(dur=>({ph:'X',tid:0,name:'Opaque and transparent',dur}))});
test('scene timing uses forty individual GPU durations and the even-sample median',()=>{
  const input=trace(Array.from({length:40},(_,i)=>(i+1)*100));
  input.traceEvents.push({ph:'X',tid:1,name:'Opaque and transparent',dur:1000000},{ph:'X',tid:0,name:'FSR accumulate',dur:1000000});
  const result=sceneTiming(input,'native');
  assert.equal(result.samples,40);assert.equal(result.medianMs,2.05);
  assert.deepEqual(result.milliseconds.slice(0,3),[.1,.2,.3]);
  for(const wrong of [{},trace(Array(39).fill(1000)),trace(Array(41).fill(1000)),trace(Array(40).fill(0)),
    trace([...Array(39).fill(1000),NaN]),trace([...Array(39).fill(1000),-1])])assert.throws(()=>sceneTiming(wrong,'native'));
});
test('scene gates use one-sample stock and keep the tighter targets report-only',()=>{
  const record=(name,medianMs)=>({name,sceneGpu:{medianMs},programs:{created:{shaderModules:3,pipelines:4}}});
  const passing=[record('stock-one-sample',2),record('native',2.5),record('quality',1.5),record('balanced',1)];
  const table=sceneTable(passing);sceneBudget(table);
  assert.equal(table.find(row=>row.mode==='native').gatePassed,true);
  assert.equal(table.find(row=>row.mode==='native').targetMet,false);
  assert.equal(table.find(row=>row.mode==='quality').targetMet,false);
  assert.equal(table.find(row=>row.mode==='balanced').gate,null);
  assert.equal(table.find(row=>row.mode==='native').pipelines,4);
  for(const [name,value] of [['native',2.502],['quality',1.502]]){
    const failing=passing.map(row=>row.name===name?record(name,value):row);
    assert.throws(()=>sceneBudget(sceneTable(failing)),new RegExp(`${name} GPU scene cost`));
  }
  assert.throws(()=>sceneTable(passing.slice(1)),/one-sample stock/);
  assert.throws(()=>sceneBudget(table.filter(row=>row.mode!=='quality')),/quality GPU scene ratio/);
});
test('steady frames reject compilation and allocation',()=>{
  steady(frame(),8,'Quality');
  assert.throws(()=>steady({...frame(),allocations:1},8,'Quality'));
  assert.throws(()=>steady({...frame(),compilations:1},8,'Quality'));
});
test('forced refusals require the exact reason and a completed fallback picture',()=>{
  const row=frame();row.state.active='single';row.state.reason='memoryRefused';refused(row,'memoryRefused','OOM');
  assert.throws(()=>refused(frame(),'memoryRefused','OOM'));
  assert.throws(()=>refused({state:{...row.state,outputWidth:0}},'memoryRefused','OOM'));
  assert.throws(()=>refused({state:{...row.state,active:'off'}},'memoryRefused','OOM'));
});
test('absent comparison rejects changed pictures, source text, fetches, memory and draws',()=>{
  const base={pictures:Array.from({length:40},(_,i)=>[i+1,'hash']),requests:['/game.js','/game.data','/game.wasm'],
    proof:{shaders:['shader'],frames:Array.from({length:40},()=>({bytes:1024,draws:3}))}};
  absent(structuredClone(base),base);
  for(const change of [x=>x.pictures[0][1]='changed',x=>x.proof.shaders[0]='changed',x=>x.requests.push('/upscaling/shaders.json'),
    x=>x.proof.frames[0].bytes++,x=>x.proof.frames[0].draws++]) {
    const current=structuredClone(base);change(current);assert.throws(()=>absent(current,base));
  }
});
test('off matches forty absent pictures and restored samples within one MiB of total GPU memory',()=>{
  const baseline={name:'absent',pictures:Array.from({length:40},(_,i)=>[i+1,`hash${i}`]),
    frames:Array.from({length:40},()=>({rasterSamples:4,memory:{tracked:true,bytes:100*1024*1024}}))};
  const off={name:'off-after-quality',pictures:structuredClone(baseline.pictures),frames:baseline.frames.map(row=>({...row,
    memory:{tracked:true,bytes:row.memory.bytes+1024*1024},
    state:{sceneSamples:4,requestedSamples:4,requestedMode:0,preparing:false}}))};
  assert.deepEqual(offEquivalent(off,baseline),{frames:40,maximumBytes:101*1024*1024,absentMaximumBytes:100*1024*1024,
    maximumExtraBytes:1024*1024,limitExtraBytes:1024*1024});
  for(const change of [x=>x.pictures.pop(),x=>x.pictures[39][1]='changed',x=>x.pictures[0][0]=2,x=>x.frames.pop(),
    x=>x.frames[39].memory.bytes++,x=>x.frames[0].memory.bytes=NaN,x=>x.frames[0].memory.tracked=false,
    x=>x.frames[0].rasterSamples=1,x=>x.frames[0].state.sceneSamples=1,x=>x.frames[0].state.requestedSamples=1,
    x=>x.frames[0].state.requestedMode=2,x=>x.frames[0].state.preparing=true]) {
    const current=structuredClone(off);change(current);assert.throws(()=>offEquivalent(current,baseline));
  }
  const wrongBaseline=structuredClone(baseline);wrongBaseline.frames[0].rasterSamples=1;
  assert.throws(()=>offEquivalent(off,wrongBaseline),/absent comparison uses four samples/);
});
test('memory recovery needs two consecutive ordinary Quality counts within eight extra frames',()=>{
  const ordinary=frame();Object.assign(ordinary.state,{gpuBytes:100,width:1280,height:720,formatTier:1});
  const observed=bytes=>{const row=structuredClone(ordinary);row.state.gpuBytes=bytes;return row;};
  assert.equal(settledRecovery([observed(160)],ordinary),false);
  assert.equal(settledRecovery([observed(160),observed(100)],ordinary),false);
  assert.equal(settledRecovery([observed(100),observed(160),observed(100)],ordinary),false);
  assert.deepEqual(recoveryBudget([observed(160),observed(100),observed(100)],ordinary),{extraFrames:3,ordinaryBytes:100,settledBytes:100});
  assert.throws(()=>recoveryBudget(Array.from({length:8},()=>observed(160)),ordinary),/two consecutive frames/);
  assert.throws(()=>recoveryBudget(Array.from({length:9},()=>observed(100)),ordinary),/eight extra frames/);
  assert.throws(()=>settledRecovery([],ordinary));
  assert.throws(()=>settledRecovery([observed(100)],{}));
  for(const patch of [{gpuBytes:NaN},{gpuBytes:0},{active:'stock'},{preparing:true},{formatTier:2},{width:960}]) {
    const row=observed(100);Object.assign(row.state,patch);assert.throws(()=>settledRecovery([row],ordinary));
  }
});
test('initial-on defers both four-sample draws and their resolve/depth readers',()=>{
  const program={label:'camera',samples:1,readsMultisampled:false};
  initialOn([program]);
  assert.throws(()=>initialOn([]));
  assert.throws(()=>initialOn([{...program,samples:4}]));
  assert.throws(()=>initialOn([{...program,label:'resolve',readsMultisampled:true}]));
});
