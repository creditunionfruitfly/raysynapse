// SPDX-License-Identifier: MIT
// Windows launcher for the test host. Build first with diagnostic.cmake; this command
// launches one native process, verifies its evidence and leaves nothing running.
import assert from 'node:assert/strict';
import { spawn, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { PNG } from 'pngjs';
import * as checks from './diagnostic-checks.mjs';
import {softwareSize,targetBox,uprightScene,cropPicture,softwarePart,softwarePartScenarios} from './diagnostic-native-checks.mjs';
import {effectKinds,effectSettings,effectNames,selectedEffects,effectResult,effectTriptych} from './diagnostic-native-effects.mjs';

const args=process.argv.slice(2), options={player:'out/upscaling-diagnostic-native/player/playtest.exe',out:'out/upscaling-2/native',part:null,effect:null};
let debug=false,software=false;
for(let i=0;i<args.length;++i) {
  if(args[i]==='--debug') {debug=true;continue;}
  if(args[i]==='--software') {software=true;continue;}
  const key=args[i].slice(2);
  assert.ok(args[i].startsWith('--') && key in options && args[i+1],
    'Usage: diagnostic-native.mjs [--player path/to/playtest.exe] [--out new/folder] [--debug] [--software] [--part all|off|native|quality|mode-change|target] [--effect name,name]');
  if(key==='effect')assert.equal(options.effect,null,'Use --effect once with comma-separated names');
  if(key==='part')assert.equal(options.part,null,'Use --part once with all, off, native, quality, mode-change or target');
  options[key]=args[++i];
}
const part=softwarePart(options.part);
const wantedEffects=options.effect===null?[]:effectNames(options.effect);
assert.ok(!(options.part!==null && wantedEffects.length),'Do not combine --effect with --part');
assert.ok(part==='all' || software,'--part requires --software');
assert.equal(process.platform,'win32','The native diagnostic runs only on Windows');
const player=resolve(options.player), folder=dirname(player), out=resolve(options.out);
assert.ok(existsSync(player),'Build the native diagnostic player first');
assert.ok(existsSync(join(folder,'upscaling-diagnostic.txt')),'--player is not a diagnostic build');
assert.ok(!existsSync(out),'Choose a fresh output folder');
const began=performance.now(), logs=[], timings=new Map(), writtenInsets=new Set(), writtenTriptychs=new Set();
const limitMs=wantedEffects.length?285000:software?(part==='all'?285000:240000):86000;
const effectPlan=effectSettings(software);
const width=software?softwareSize.width:1920,height=software?softwareSize.height:1080;
// The software adapter may never end a frame with four samples and an earlier picture (docs/roadmap.md, parked).
const samples=software?1:4;
const frameCount=wantedEffects.length?effectPlan.frames:software?softwareSize.frames:40;
let child, hard;
function deadline() {assert.ok(performance.now()-began<limitMs,`${limitMs/1000}-second diagnostic deadline`);}
function stop() {if(child?.exitCode===null) spawnSync('taskkill',['/PID',String(child.pid),'/T','/F'],{stdio:'ignore',timeout:2000,windowsHide:true});}
const json=name=>JSON.parse(readFileSync(join(out,name),'utf8'));
const save=(name,data)=>writeFileSync(join(out,name),JSON.stringify(data,null,2));
function formatElapsed(name) {
  const seconds=timings.get(name);
  return seconds===undefined?'':` (${seconds.toFixed(2)}s)`;
}
function writeTargetInset(frame) {
  if(writtenInsets.has(frame)) return;
  const source=join(out,`target-${frame}.png`);
  if(!existsSync(source)) return;
  const target=cropPicture(PNG.sync.read(readFileSync(source)),targetBox);
  writeFileSync(join(out,`target-inset-${frame}.png`),PNG.sync.write(target));
  writtenInsets.add(frame);
}
function writeEffectTriptychs(sceneName) {
  if(writtenTriptychs.has(sceneName)) return;
  for(const frame of effectPlan.captures) {
    const suffix=String(frame).padStart(2,'0'),images={};
    for(const kind of effectKinds) images[kind]=PNG.sync.read(readFileSync(join(out,`effect-${sceneName}-${kind}-${suffix}.png`)));
    writeFileSync(join(out,`effect-${sceneName}-${suffix}.png`),PNG.sync.write(effectTriptych(images,effectPlan)));
  }
  writtenTriptychs.add(sceneName);
}
function observeLine(line) {
  const timed=line.match(/^MODE (\S+) elapsed=([0-9.]+)s\b/);
  if(timed) timings.set(timed[1],Number(timed[2]));
  const effectTimed=line.match(/^EFFECT ([a-z0-9-]+) (\S+) elapsed=([0-9.]+)s\b/);
  if(effectTimed) {
    timings.set(`${effectTimed[1]}:${effectTimed[2]}`,Number(effectTimed[3]));
    if(wantedEffects.length && effectTimed[2]==='fsr') {
      try {writeEffectTriptychs(effectTimed[1]);} catch {/* verified again after exit */}
    }
  }
  const targetFrame=software && line.match(/^PICTURE target (\d+)\b/);
  if(targetFrame) {
    try {writeTargetInset(Number(targetFrame[1]));} catch {/* verified again after exit */}
  }
}
function memory(row,name) {
  assert.equal(row.memory?.tracked,true,`${name} tracks memory`);
  const fields=software && row.memory.used===null?['bytes','peak']:['bytes','peak','used'];
  for(const field of fields) assert.ok(Number.isSafeInteger(row.memory[field]) && row.memory[field]>=0 && row.memory[field]<=2**30,`${name} ${field} exceeds 1 GiB or is unknown`);
}
function picture(name,frame) {
  deadline();
  const image=PNG.sync.read(readFileSync(join(out,`${name}-${frame}.png`)));
  assert.equal(image.width,width); assert.equal(image.height,height);
  if(software) {
    uprightScene(image,`${name} frame ${frame}`);
    if(name==='target') {
      const target=cropPicture(image,targetBox);uprightScene(target,`target inset frame ${frame}`);
      if(!writtenInsets.has(frame)) {
        writeFileSync(join(out,`target-inset-${frame}.png`),PNG.sync.write(target));
        writtenInsets.add(frame);
      }
    }
  } else assert.ok(image.data.some((value,i)=>i%4!==3 && value>8),`${name} frame ${frame} is black`);
  return [frame,createHash('sha256').update(image.data).digest('hex')];
}
try {
  hard=setTimeout(()=>{stop();console.error(`CHECK FAIL: ${limitMs/1000}-second diagnostic deadline`);process.exit(1);},limitMs);
  await new Promise((done,reject)=>{
    const childArgs=[folder,out,...(debug?['--debug']:[]),...(software?['--software']:[]),
      ...(part!=='all'?['--part',part]:[]),...(wantedEffects.length?['--effect',wantedEffects.join(',')]:[])];
    child=spawn(player,childArgs,{cwd:folder,windowsHide:true,stdio:['ignore','pipe','pipe']});
    let pending='';
    child.stdout.on('data',bytes=>{
      const text=bytes.toString();logs.push(text);process.stdout.write(text);
      pending+=text;
      const parts=pending.split(/\r?\n/);pending=parts.pop();
      for(const line of parts) observeLine(line);
    });
    child.stderr.on('data',bytes=>{const text=bytes.toString();logs.push(text);process.stderr.write(text);});
    child.once('error',reject);child.once('close',(code,signal)=>{
      if(pending) observeLine(pending);
      code===0?done():reject(Error(`Native diagnostic exited ${code??signal}`));
    });
  });
  const adapter=json('adapter.json'), complete=json('complete.json');
  assert.equal(complete.complete,true); assert.equal(complete.debugMessages,0); assert.equal(adapter.debug,debug);
  assert.equal(adapter.softwareAdapter,software);assert.equal(adapter.width,width);assert.equal(adapter.height,height);assert.equal(adapter.frames,frameCount);
  if(wantedEffects.length) {
    const catalog=json('effects.json'),selected=selectedEffects(catalog,wantedEffects),results=[];
    for(const scene of selected) {
      deadline();
      const rows={};
      for(const kind of effectKinds) {
        const stem=`effect-${scene.name}-${kind}`;
        rows[kind]={...json(`${stem}.json`),frames:json(`${stem}-frames.json`)};
      }
      // Preserve the comparison before assertions, so a failed technique still
      // leaves its actual pictures for inspection, in the browser's column order.
      writeEffectTriptychs(scene.name);
      deadline();
      const result={name:scene.name,fallback:scene.fallback,...rows};results.push(result);
      save('diagnostic-effects.json',{adapter,results,timings:Object.fromEntries(timings),complete,timingGate:false,elapsedMs:performance.now()-began});
      effectResult(scene,rows,effectPlan);
      for(const kind of effectKinds)rows[kind].frames.forEach(row=>memory(row,`${scene.name} ${kind}`));
      const times=effectKinds.map(kind=>`${kind}=${(rows[kind].elapsedMs/1000).toFixed(2)}s`).join(' ');
      console.log(`CHECK PASS: effect ${scene.name}, ${frameCount} frames, samples/temporal/FSR (${times})`);
    }
    deadline();console.log(`CHECK PASS: native effects (${((performance.now()-began)/1000).toFixed(2)}s); picture review and hardware qualification remain pending`);
  } else {
    const records=[];
    const selectedSoftware=software?softwarePartScenarios(part):null;
    const modes=software ? selectedSoftware.modes :
      [['stock-one-sample',-2],['absent',-1],['off',0],['native',1],['quality',2],['off-after-quality',0],['balanced',3],['performance',4],['ultraPerformance',5]];
    for(const [name,mode] of modes) {
      deadline();
      const frames=json(`${name}-frames.json`),trace=json(`${name}-trace.json`),programs=json(`${name}-programs.json`);
      assert.equal(frames.length,frameCount,`${name} records ${frameCount} frames`);
      frames.forEach((row,i)=>{checks.active(row,mode,name,samples);checks.steady(row,i+1,name);memory(row,name);
        if(i>=7) {
          assert.equal(row.rootSignatures,0,`${name} steady root signature creation`);
          assert.equal(row.preparationPolls,0,`${name} still preparing during steady frames`);
        }
        if(mode>=0) {
          assert.equal(row.state.outputWidth,width,`${name} output width`);
          assert.equal(row.state.outputHeight,height,`${name} output height`);
        } else {
          assert.equal(row.state.active,'off',`${name} leaves upscaling absent`);
          assert.equal(row.state.outputWidth,0,`${name} absent output width`);
          assert.equal(row.state.outputHeight,0,`${name} absent output height`);
        }
        if(mode>0) {
          assert.equal(row.state.requestedMode,mode,`${name} keeps its request`);
          assert.equal(row.state.formatTier,1,`${name} uses narrow formats`);
        }
        if(mode===-2) assert.equal(row.rasterSamples,1,`${name} uses one sample`);
        if(mode===-1) assert.ok(!row.memory.uses.some(use=>/FSR |Upscale /i.test(use.name)),`${name} allocates optional upscaling resources`);
      });
      const pictures=(software || mode<=0?Array.from({length:frameCount},(_,i)=>i+1):[1,8,40]).map(i=>picture(name,i));
      const record={name,adapter,frames,pictures,programs,elapsedSeconds:timings.get(name)??null,sceneGpu:software?null:checks.sceneTiming(trace,name)};
      records.push(record);
      if(mode===0) save(`${name}-comparison.json`,checks.offEquivalent(record,records.find(row=>row.name==='absent'),frameCount,samples));
      console.log(`CHECK PASS: ${name}, ${frameCount} frames, state/memory/programs/pictures${software?'':'/scene timing'}${formatElapsed(name)}`);
    }
    if(software) {
      for(const name of selectedSoftware.changes) {
        const frames=json(`${name}-frames.json`);assert.equal(frames.length,12,`${name} records twelve frames`);
        const pictures=frames.map((row,i)=>{
          const mode=name==='mode-change' && i>=6?1:2;
          checks.active(row,mode,name,samples);checks.steady(row,i+1,name);memory(row,name);
          assert.equal(row.state.requestedMode,mode,`${name} keeps its edited request`);
          assert.equal(row.state.outputWidth,width);assert.equal(row.state.outputHeight,height);
          assert.equal(row.state.formatTier,1);
          if(i>=7) {assert.equal(row.rootSignatures,0,`${name} steady root signatures`);assert.equal(row.preparationPolls,0,`${name} steady preparation`);}
          if(name==='target')checks.targetSettled(row,2,targetBox.width,samples);
          return picture(name,i+1);
        });
        const programs=name==='target'?json('target-programs.json'):null;
        if(programs) {
          assert.equal(programs.created.pipelines,0,'new target reuses warmed camera/FSR programs');
          assert.equal(programs.created.rootSignatures,0,'new target reuses warmed root signatures');
        }
        records.push({name,adapter,frames,pictures,programs,elapsedSeconds:timings.get(name)??null,sceneGpu:null});
        console.log(`CHECK PASS: ${name}, 12 frames, states/steady memory/programs/upright pictures${formatElapsed(name)}`);
      }
      save('diagnostic-native.json',{adapter,part,records,timings:Object.fromEntries(timings),complete,timingGate:false,elapsedMs:performance.now()-began});
      deadline();console.log(`CHECK PASS: software native functional diagnostic (${part}, ${((performance.now()-began)/1000).toFixed(2)}s); hardware timings and AMD image qualification remain pending`);
    } else {
      const table=checks.sceneTable(records);save('scene-times.json',table); console.table(table); checks.sceneBudget(table);
      const switches=json('switches.json');assert.equal(switches.length,40);
      for(const [i,row] of switches.entries()) {
        memory(row,'switch');
        const switchImage=PNG.sync.read(readFileSync(join(out,`switch-${i+1}.png`)));deadline();
        assert.ok(switchImage.data.some((value,j)=>j%4!==3 && value>8),'switch keeps a nonblack picture');
        assert.ok(row.state.outputWidth>0 && row.state.outputHeight>0,'switch keeps a completed picture');
        assert.ok(row.state.active==='fsr31' || row.state.preparing || row.state.heldLastPicture,'switch is active or explicitly preparing');
        assert.equal(row.target.requestedMode,2,'target keeps its independent Quality request');
        if(i>=20 && i<25) assert.ok(row.target.reset || row.target.historyFrames<=5,'replaced target does not inherit old history');
      }
      checks.refused(json('size-refused.json'),'viewSizeUnsupported','tiny view');
      checks.refused(json('memory-refused.json'),'memoryRefused','injected memory refusal');
      assert.equal(json('memory-refused.json').refusalState?.reason,'memoryRefused','preparation polling preserves the observed refusal');
      assert.match(json('memory-refused.json').state.detail,/FSR|Upscale/i,'refusal names the missing resource');
      const ordinary=json('ordinary-quality.json'),recovery=json('recovery.json');
      recovery.forEach(row=>memory(row,'recovery'));save('recovery-comparison.json',checks.recoveryBudget(recovery,ordinary));
      save('diagnostic-native.json',{adapter,records,switches,table,complete,elapsedMs:performance.now()-began});
      deadline();console.log('CHECK PASS: native functional diagnostic; this is not AMD image qualification');
    }
  }
} finally {
  clearTimeout(hard);stop();
  if(existsSync(out)) writeFileSync(join(out,'diagnostic-native.log'),logs.join(''));
}
