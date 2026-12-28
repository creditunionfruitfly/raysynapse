// SPDX-License-Identifier: MIT
// Opt-in hardware recording. No browser download; all HTTP traffic is loopback.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readFileSync, renameSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { extname, isAbsolute, join, relative, resolve, sep } from 'node:path';
import { captureContract as contract, capturedFrame, stockReference, CaptureZip, sha256 } from './record-renderer-codec.mjs';
import { installRecorder } from './record-renderer-hooks.mjs';

const root=resolve(import.meta.dirname,'../../..'),args=process.argv.slice(2);
const options={player:'out/upscaling-diagnostic/player',out:'out/upscaling-1d1/renderer-recording',tier:'wide'};
for(let at=0;at<args.length;++at){const key=args[at].replace(/^--/,'');
  assert.ok(key in options && args[at+1],'Usage: record-renderer.mjs [--player folder] [--out folder] [--tier wide|narrow]');options[key]=args[++at];}
assert.ok(['wide','narrow'].includes(options.tier),'tier must be wide or narrow');
options.player=resolve(root,options.player);options.out=resolve(root,options.out);
const inside=relative(join(root,'out'),options.out);
assert.ok(!isAbsolute(inside) && inside!== '..' && !inside.startsWith(`..${sep}`),'output must be under out/');
for(const name of ['game.js','game.wasm','game.data','upscaling-diagnostic.txt'])assert.ok(existsSync(join(options.player,name)),`missing diagnostic artifact ${name}`);
mkdirSync(options.out,{recursive:true});
const archive=join(options.out,'renderer-replay.zip'),partial=join(options.out,'renderer-replay.partial.zip');
assert.ok(!existsSync(archive) && !existsSync(partial),'use a fresh output directory; previous archives are preserved');
const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT_PATH || 'playwright');
const started=performance.now(),logs=[],errors=[],frames=[],referenceFrames=[];
const zip=new CaptureZip(partial),proof={version:1,complete:false,sequence:contract.sequence,contract,tier:options.tier,
  reference:{kind:'stock native four-sample sharp linear history',sampling:'single',jitter:false,
    scaling:'resolve.slang sceneUnits already removes the attachment scale before sharp history; no second divide',
    limitation:'Independent stock picture, not an analytic ground truth. Existing comparator residuals describe this stock reference.'},
  motion:{turning:'frames1..20, angle0.55+(frame-1)*0.002 radians',still:'frames21..40 hold the frame20 camera',time:'(frame-1)/60 seconds'},
  sourceHashes:Object.fromEntries(['diagnostic.cpp','record-renderer.mjs','record-renderer-hooks.mjs','record-renderer-codec.mjs'].map(name=>[name,sha256(readFileSync(join(import.meta.dirname,name)))])),
  frames,referenceFrames,errors};
let server,browserServer,browser,origin,previous=null,uploadBusy=false,uploadFailure=null,workTimer;
const say=text=>{logs.push(text);console.log(text);};
function save(){proof.elapsedSeconds=(performance.now()-started)/1000;proof.archiveBytes=zip.position;
  writeFileSync(join(options.out,'capture.json'),JSON.stringify(proof,null,2)+'\n');writeFileSync(join(options.out,'capture.log'),logs.join('\n')+'\n');}
function killBrowser(){const child=browserServer?.process(),pid=child?.pid;if(!pid || child.exitCode!==null || child.signalCode!==null)return;
  if(process.platform==='win32')spawnSync('taskkill.exe',['/pid',String(pid),'/T','/F'],{stdio:'ignore',timeout:2000,windowsHide:true});
  else {try{process.kill(-pid,'SIGKILL');}catch{try{process.kill(pid,'SIGKILL');}catch{/* stopped */}}}}
function stop(message,code){say(message);killBrowser();server?.closeAllConnections();server?.close();zip.close();
  try{save();}catch(error){console.error(error.message);}process.exit(code);}
const hard=setTimeout(()=>stop('CHECK FAIL: 86-second recording deadline',1),86000);
const deadline=new Promise((_,reject)=>{workTimer=setTimeout(()=>reject(Error('80-second recording work deadline')),80000);});
for(const [signal,code] of [['SIGINT',130],['SIGTERM',143]])process.once(signal,()=>setImmediate(()=>stop(`CHECK FAIL: interrupted by ${signal}`,code)));
const pause=ms=>new Promise(done=>{const timer=setTimeout(done,ms);timer.unref();});
async function body(request,expected){const chunks=[];let size=0;
  for await(const chunk of request){size+=chunk.length;assert.ok(size<=expected,'capture request exceeds its byte limit');chunks.push(chunk);}
  assert.equal(size,expected,'capture request byte count');return Buffer.concat(chunks,size);}
async function upload(request,response,mode,index){
  assert.ok(!uploadBusy && !uploadFailure,'one successful capture upload at a time');uploadBusy=true;
  try {
    const stem=String(index).padStart(4,'0'),path=`${contract.sequence}/${stem}`;
    if(mode==='fsr'){
      assert.equal(index,frames.length+1,'consecutive FSR upload');assert.equal(referenceFrames.length,0,'FSR precedes reference');
      const captured=capturedFrame(await body(request,contract.packetBytes),index,previous);
      await zip.add(`${path}.rsup`,captured.input);await zip.add(`${path}.rgba16f`,captured.output);await zip.add(`${path}.constants.bin`,captured.constants);
      previous=captured.constants;frames.push(captured.metadata);
    }else{
      assert.equal(frames.length,40,'complete FSR sequence before reference');assert.equal(index,referenceFrames.length+1,'consecutive reference upload');
      await zip.add(`${path}.reference.rgb32f`,stockReference(await body(request,contract.outputBytes)));referenceFrames.push({index});
    }
    response.writeHead(200,{'content-type':'text/plain'}).end('captured');
  }finally{uploadBusy=false;}
}
async function openPage(mode){const page=await browser.newPage({viewport:{width:960,height:540},deviceScaleFactor:1}),requests=[];
  page.setDefaultTimeout(75000);page.on('pageerror',error=>errors.push(`${mode}: ${error.message}`));
  page.on('request',request=>requests.push(new URL(request.url()).pathname));
  await page.route('**/*',route=>new URL(route.request().url()).origin===origin?route.continue():route.abort());
  await page.goto(`${origin}/player/`);await page.evaluate(installRecorder,mode);
  const adapter=await page.evaluate(async({mode,tier})=>{
    const adapter=await navigator.gpu?.requestAdapter({powerPreference:'high-performance'});if(!adapter)throw Error('No WebGPU adapter');
    if(adapter.info?.isFallbackAdapter)throw Error('A software adapter cannot record hardware evidence');
    const offered=adapter.features.has('texture-formats-tier1');if(tier==='narrow' && !offered)throw Error('Narrow recording requires texture-formats-tier1');
    const device=await adapter.requestDevice({requiredFeatures:tier==='narrow'?['texture-formats-tier1']:[],
      requiredLimits:{maxBufferSize:Math.min(adapter.limits.maxBufferSize,2**30),maxStorageBufferBindingSize:Math.min(adapter.limits.maxStorageBufferBindingSize,2**30)}});
    window.device=device;window.gpuErrors=[];
    device.addEventListener('uncapturederror',event=>window.gpuErrors.push(event.error.message));
    device.lost.then(info=>{if(info.reason!=='destroyed')window.gpuErrors.push('Device lost: '+info.message);});
    const {default:create}=await import('./game.js'),data=await fetch('./game.data').then(reply=>{if(!reply.ok)throw Error('Missing game.data');return reply.arrayBuffer();});
    window.runtime=await create({canvas:document.querySelector('canvas'),preinitializedWebGPUDevice:device,getPreloadedPackage:()=>data,
      printErr:text=>{if(text)window.gpuErrors.push(text);}});
    const m=window.runtime;if(typeof m._diagnosticRecordBegin!=='function')throw Error('Rebuild diagnostic with recording exports');
    if(!m._diagnosticRecordBegin(mode==='reference'?1:0))throw Error(m.UTF8ToString(m._diagnosticError()));
    return {description:adapter.info?.description || `${adapter.info?.vendor} / ${adapter.info?.architecture}`,offered,enabled:device.features.has('texture-formats-tier1')};
  },{mode,tier:options.tier});say(`ADAPTER ${mode} ${JSON.stringify(adapter)} Chromium ${browser.version()}`);return {page,adapter,requests};}
async function record(mode){const {page,adapter,requests}=await openPage(mode);const rows=[];
  try {
    if(mode==='reference')await page.evaluate(async()=>{const m=window.runtime;let quiet=0,known=window.rendererRecorder.compilations();
      for(let warm=0;warm<300;++warm){if(!m._diagnosticRecordFrame(0))throw Error(m.UTF8ToString(m._diagnosticError()));
        await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,4));
        const now=window.rendererRecorder.compilations();quiet=!m._diagnosticCompiling() && now===known?quiet+1:0;known=now;
        if(quiet===30){if(!m._diagnosticMeasure())throw Error(m.UTF8ToString(m._diagnosticError()));return;}}
      throw Error('Stock reference did not finish30 quiet preparation frames');});
    for(let index=1;index<=40;++index){
      const row=await page.evaluate(async({index,mode})=>{const m=window.runtime,recorder=window.rendererRecorder;
        for(let poll=0;poll<(index===1 && mode==='fsr'?300:1);++poll){recorder.begin(index);
          if(!m._diagnosticRecordFrame(index-1))throw Error(m.UTF8ToString(m._diagnosticError()));
          const report=JSON.parse(m.UTF8ToString(m._diagnosticReport()));
          if(recorder.pending()){
            if(mode==='fsr' && (report.state.active!=='fsr31' || report.state.preparing))throw Error('Captured frame did not publish FSR');
            if(mode==='reference' && report.rasterSamples!==4)throw Error('Stock reference did not draw four samples');
            const captured=await recorder.collect();await new Promise(done=>setTimeout(done,0));
            if(window.gpuErrors.length)throw Error(window.gpuErrors.join('; '));
            return {...captured,state:report.state,rasterSamples:report.rasterSamples,memory:report.memory.bytes};
          }
          recorder.pause();await window.device.queue.onSubmittedWorkDone();await new Promise(done=>setTimeout(done,4));
          if(!report.state.preparing && report.state.reason!=='none' && report.state.reason!=='notPrepared')throw Error('FSR refused: '+JSON.stringify(report.state));
        }
        throw Error('No captured submitted frame within preparation bound');
      },{index,mode});rows.push(row);say(`CAPTURE ${mode} ${index} ${JSON.stringify(row)}`);
      if(uploadFailure)throw uploadFailure;
    }
    const summary=await page.evaluate(()=>window.rendererRecorder.summary());assert.equal(summary.captures,40,'exactly40 captured commands');
    if(mode==='reference')assert.ok(!requests.some(path=>path.includes('/upscaling/')),'stock reference never fetches the optional group');
    return {adapter,rows,requests,summary};
  } finally {await page.evaluate(()=>{window.rendererRecorder.close();window.runtime._diagnosticEnd();window.device.destroy();}).catch(()=>{});await page.close();}
}

try {
  await Promise.race([deadline,(async()=>{
    server=createServer((request,response)=>{void(async()=>{
      const path=decodeURIComponent(new URL(request.url,'http://127.0.0.1').pathname),capture=/^\/capture\/(fsr|reference)\/(00(?:0[1-9]|[12][0-9]|3[0-9]|40))$/.exec(path);
      if(request.method==='POST' && capture)return upload(request,response,capture[1],Number(capture[2]));
      if(request.method!=='GET' || !path.startsWith('/player/'))return response.writeHead(404).end();
      const name=path.slice('/player/'.length);if(!name)return response.writeHead(200,{'content-type':'text/html'}).end('<!doctype html><meta charset="utf-8"><title>Renderer input recording</title><canvas id="view" width="960" height="540"></canvas>');
      const file=resolve(options.player,name),rel=relative(options.player,file);if(isAbsolute(rel) || rel==='..' || rel.startsWith(`..${sep}`))return response.writeHead(403).end();
      const bytes=readFileSync(file),type={'.js':'text/javascript','.wasm':'application/wasm','.json':'application/json','.txt':'text/plain'}[extname(file)]||'application/octet-stream';
      response.writeHead(200,{'content-type':type,'content-length':bytes.length,'cache-control':'no-store'}).end(bytes);
    })().catch(error=>{uploadFailure=error;errors.push(error.message);if(!response.headersSent)response.writeHead(400,{'content-type':'text/plain'});response.end(error.message);});});
    await new Promise((done,reject)=>{server.once('error',reject);server.listen(0,'127.0.0.1',done);});origin=`http://127.0.0.1:${server.address().port}`;
    browserServer=await chromium.launchServer({headless:true,channel:'chromium',timeout:20000,args:['--enable-unsafe-webgpu','--enable-gpu','--ignore-gpu-blocklist','--force-high-performance-gpu','--disable-background-networking',...(process.platform==='darwin'?['--use-angle=metal']:process.platform==='win32'?['--use-angle=d3d11']:[])]});
    browser=await chromium.connect(browserServer.wsEndpoint(),{timeout:10000});
    proof.fsr=await record('fsr');proof.stock=await record('reference');assert.deepEqual(errors,[],'recording graphics/HTTP errors');
    assert.equal(frames.length,40);assert.equal(referenceFrames.length,40);assert.equal(zip.entries.length,160);
    proof.files=zip.entries.map(({name,bytes,compressedBytes,sha256})=>({name,bytes,compressedBytes,sha256}));
    proof.rawBytes=proof.files.reduce((sum,file)=>sum+file.bytes,0);assert.equal(proof.rawBytes,contract.rawMinimumBytes+40*192,'complete raw archive payload');
    proof.complete=true;proof.elapsedSeconds=(performance.now()-started)/1000;
    await zip.add('capture.json',Buffer.from(JSON.stringify(proof,null,2)+'\n'));proof.archiveBytes=zip.finish();renameSync(partial,archive);
    say(`CHECK PASS: captured40 actual FSR frames and independent stock references; archive=${proof.archiveBytes}B raw=${proof.rawBytes}B. AMD comparison remains outstanding.`);
  })()]);
}catch(error){proof.complete=false;say(`CHECK FAIL: ${error.message}`);process.exitCode=1;}
finally {
  clearTimeout(workTimer);server?.closeAllConnections();
  await Promise.race([Promise.allSettled([browser?.close(),browserServer?.close(),server&&new Promise(done=>server.close(done))]),pause(3500)]);
  if(browserServer?.process()?.exitCode===null && browserServer.process()?.signalCode===null){await Promise.race([browserServer.kill().catch(()=>{}),pause(1000)]);killBrowser();}
  server?.closeAllConnections();zip.close();clearTimeout(hard);save();
}
