// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import test from 'node:test';
import {cropPicture,pictureContent,uprightScene,targetBox,softwareParts,softwarePart,softwarePartScenarios} from './diagnostic-native-checks.mjs';
import {offEquivalent} from './diagnostic-checks.mjs';

function scene(width=480,height=270,shift=0) {
  const data=Buffer.alloc(width*height*4),aspect=width/height;
  for(let y=0;y<height;++y)for(let x=0;x<width;++x) {
    const i=(y*width+x)*4;
    data.set([40+x%90,45+y%70,50+(x+y)%80,255],i);
    const horizontal=(2*x/width-1)*aspect;
    if(Math.abs(horizontal-(-.55+shift))<.14) {
      if(Math.abs((1-2*y/height)-.65)<.14)data.set([220,15,12,255],i);
      if(Math.abs((1-2*y/height)+.65)<.14)data.set([12,15,220,255],i);
    }
  }
  return {width,height,data};
}
function flat(rgb,width=480,height=270) {
  const data=Buffer.alloc(width*height*4);
  for(let i=0;i<data.length;i+=4)data.set([...rgb,255],i);
  return {width,height,data};
}
function flip(image) {
  const data=Buffer.alloc(image.data.length),stride=image.width*4;
  for(let y=0;y<image.height;++y)data.set(image.data.subarray(y*stride,(y+1)*stride),(image.height-1-y)*stride);
  return {...image,data};
}
function inset(window,target) {
  for(let y=0;y<target.height;++y)window.data.set(target.data.subarray(y*target.width*4,(y+1)*target.width*4),((targetBox.y+y)*window.width+targetBox.x)*4);
  return window;
}

test('authored red-above-blue scene orientation survives the allowed camera motion and both view sizes',()=>{
  for(const [width,height] of [[480,270],[160,160]])for(const shift of [-.14,0,.14])
    uprightScene(scene(width,height,shift),'upright');
});
test('black and every flat RGB colour fail independently of an orientation reference',()=>{
  for(const colour of [[0,0,0],[8,8,8],[255,255,255],[255,0,0],[0,0,255],[40,90,120]])
    assert.throws(()=>pictureContent(flat(colour),'flat'),/black|one colour or flat/);
});
test('an upside-down window fails even when a baseline would be flipped the same way',()=>{
  const image=flip(scene());pictureContent(image,'flipped');
  assert.throws(()=>uprightScene(image,'flipped'),/upper red|lower blue/);
  assert.throws(()=>uprightScene(flip(scene()),'also-flipped baseline'),/upper red|lower blue/);
});
test('an upright HUD cannot hide a flipped or blank target scene',()=>{
  for(const target of [flip(scene(160,160)),flat([0,0,0],160,160),flat([80,80,80],160,160)]) {
    const window=inset(scene(),target);
    uprightScene(window,'window'); // Its own markers remain upright.
    assert.throws(()=>uprightScene(cropPicture(window,targetBox),'target'),/black|flat|upper red|lower blue/);
  }
  uprightScene(cropPicture(inset(scene(),scene(160,160)),targetBox),'target');
});
test('missing landmarks fail even in a detailed, nonblack picture',()=>{
  const image=scene();
  for(let i=0;i<image.data.length;i+=4)image.data[i]=image.data[i+1]=image.data[i+2]=30+(i/4)%170;
  pictureContent(image,'detail without marker');
  assert.throws(()=>uprightScene(image,'detail without marker'),/upper red/);
});
function record(name,samples=4) {
  return {name,pictures:Array.from({length:12},(_,i)=>[i+1,`pixel-hash-${i}`]),frames:Array.from({length:12},()=>({
    rasterSamples:samples,state:{sceneSamples:samples,requestedSamples:samples,requestedMode:0,preparing:false},memory:{tracked:true,bytes:1024}}))};
}
test('the twelve-frame off comparison includes the last picture and memory observation',()=>{
  const base=record('absent'),off=record('off-after-quality');assert.equal(offEquivalent(off,base,12).frames,12);
  off.pictures[11][1]='changed';assert.throws(()=>offEquivalent(off,base,12),/differs/);
  off.pictures[11][1]=base.pictures[11][1];off.frames[11].memory.bytes+=1024*1024+1;
  assert.throws(()=>offEquivalent(off,base,12),/extra GPU bytes/);
  assert.throws(()=>offEquivalent(record('too-short'),base),/40 pictures/);
  assert.equal(offEquivalent(record('off-after-quality',1),record('absent',1),12,1).frames,12);
  assert.throws(()=>offEquivalent(record('off-after-quality',4),record('absent',1),12,1),/restores the raster samples/);
  assert.throws(()=>offEquivalent(record('off-after-quality',1),record('absent',1),12),/four samples/);
});
test('software integration parts partition all six scenarios and reject unknown names',()=>{
  const all=softwarePartScenarios('all');
  const seenModes=[],seenChanges=[];
  for(const part of softwareParts) {
    assert.equal(softwarePart(part),part);
    const slice=softwarePartScenarios(part);
    seenModes.push(...slice.modes);
    seenChanges.push(...slice.changes);
  }
  assert.deepEqual(seenModes.map(([n])=>n).sort(),all.modes.map(([n])=>n).sort());
  assert.deepEqual([...seenChanges].sort(),[...all.changes].sort());
  assert.equal(softwarePart(null),'all');
  assert.throws(()=>softwarePart('unknown'),/Unknown --part/);
});
