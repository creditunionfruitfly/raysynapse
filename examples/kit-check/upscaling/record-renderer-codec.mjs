// SPDX-License-Identifier: MIT
// CPU-only recorded-v1 validation and a bounded standard ZIP writer.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { closeSync, openSync, writeSync } from 'node:fs';
import { deflateRaw } from 'node:zlib';

export const captureContract=Object.freeze({frames:40,render:[640,360],output:[960,540],scene:[960,540],
  constants:192,inputBytes:9100892,outputBytes:4147200,referenceBytes:6220800,
  packetBytes:13248196,rawMinimumBytes:778755680,archiveLimit:250000000,sequence:'renderer-turn-still'});
export const sha256=bytes=>createHash('sha256').update(bytes).digest('hex');
const same=(actual,expected,name)=>assert.deepEqual(actual,expected,`recording ${name}`);
const floats=(b,at,n)=>Array.from({length:n},(_,i)=>b.readFloatLE(at+4*i));
const ints=(b,at,n)=>Array.from({length:n},(_,i)=>b.readInt32LE(at+4*i));
const finite=(value,name,positive=false)=>assert.ok(Number.isFinite(value) && (!positive || value>0),`recording ${name}`);
const halfTable=Float32Array.from({length:65536},(_,bits)=>{
  const sign=bits&0x8000?-1:1,e=bits>>>10&31,f=bits&1023;
  return sign*(e===31?f?NaN:Infinity:e?(1+f/1024)*2**(e-15):f*2**-24);
});

export function capturedFrame(packet,index,previous=null) {
  assert.equal(packet.length,captureContract.packetBytes,'recording packet length');
  assert.ok(Number.isInteger(index) && index>=1 && index<=40,'recording frame number');
  const c=packet.subarray(0,192),r=captureContract.render,d=captureContract.output;
  for(const [at,wanted,name] of [[0,r,'render'],[8,r,'previous render'],[16,d,'output'],[24,d,'previous output'],
    [32,r,'maximum render'],[40,d,'maximum output'],[160,d,'scene']])same(ints(c,at,2),wanted,name);
  for(let at=48;at<148;at+=4)finite(c.readFloatLE(at),`constant at${at}`);
  same(floats(c,80,2),[1,1],'UV motion scale');same(floats(c,96,2),[0,0],'jitter cancellation');
  same(floats(c,88,2),r.map((v,i)=>Math.fround(v/d[i])),'downscale factor');
  same(c.readFloatLE(108),18,'jitter phase count');
  same(floats(c,128,4),[1,1,1,Math.fround(1/3)],'default vendor tunables');
  same(c.readFloatLE(144),Math.fround(-1/3),'default disocclusion accumulation');
  same(c.readFloatLE(124),index-1,'consecutive provider age');
  assert.ok(c.readUInt32LE(148)<=1,'recording depth convention');
  same(c.readUInt32LE(152),index===1?1:0,'reset only at first use');
  const jitter=floats(c,64,2),prior=floats(c,72,2),depth=floats(c,48,4);
  for(const value of [...jitter,...prior])assert.ok(Math.abs(value)<=1,'recording jitter range');
  same(prior,previous?floats(previous,64,2):[0,0],'previous jitter chain');
  assert.ok((index===1) === (previous===null),'recording previous constants');
  if(previous)same(c.readUInt32LE(148),previous.readUInt32LE(148),'unchanged depth convention');
  for(const [at,name] of [[104,'horizontal FOV'],[116,'exposure ratio'],[120,'world units']])finite(c.readFloatLE(at),name,true);
  if(index===1)same(c.readFloatLE(116),1,'first exposure ratio');
  const dt=c.readFloatLE(112);assert.ok(dt>=0 && dt<=1,'recording frame delta');
  const close=(a,b)=>Math.abs(a-b)<=2e-6*Math.max(1,Math.abs(b));
  assert.ok(depth[1]!==0 && close(depth[2],c.readFloatLE(104)) && close(depth[3]*r[0]/r[1],depth[2]),'recording projection factors');
  const z0=depth[1]/-depth[0],z1=depth[1]/(1-depth[0]);
  assert.ok(Number.isFinite(z0) && Number.isFinite(z1) && Math.min(z0,z1)>0 && z0!==z1,'recording finite perspective');
  same(c.readUInt32LE(148)?z1:z0,Math.min(z0,z1),'projection depth convention');
  const exposure=packet.readFloatLE(192);finite(exposure,'exposure texture',true);
  const input=Buffer.allocUnsafe(captureContract.inputBytes);Buffer.from([82,83,85,80,73,78,0,1]).copy(input);
  input.writeUInt32LE(c.readUInt32LE(148)|(c.readUInt32LE(152)<<1),8);
  [...r,...d,...d].forEach((value,i)=>input.writeUInt32LE(value,12+i*4));
  c.copy(input,36,48,80);input.writeFloatLE(exposure,68);
  for(const [to,from] of [[72,112],[76,116],[80,104],[84,120]])input.writeFloatLE(c.readFloatLE(from),to);
  input.writeUInt32LE(index-1,88);
  packet.copy(input,92,196,196+captureContract.inputBytes-92);
  const colorEnd=92+r[0]*r[1]*8,depthEnd=colorEnd+d[0]*d[1]*4,motionEnd=depthEnd+d[0]*d[1]*8;
  for(const [start,end] of [[92,colorEnd],[depthEnd,motionEnd]])
    for(let at=start;at<end;at+=2)assert.ok((input.readUInt16LE(at)&0x7c00)!==0x7c00,'recording finite half input');
  for(let at=colorEnd;at<depthEnd;at+=4){const value=input.readFloatLE(at);assert.ok(Number.isFinite(value) && value>=0 && value<=1,'recording device depth');}
  const output=packet.subarray(196+captureContract.inputBytes-92);
  for(let at=0;at<output.length;at+=2)assert.ok((output.readUInt16LE(at)&0x7c00)!==0x7c00,'recording finite result');
  return {input,output,constants:Buffer.from(c),metadata:{index,frameIndex:index-1,jitter,previousJitter:prior,
    deltaTime:dt,deltaPreExposure:c.readFloatLE(116),exposure,reset:index===1,invertedDepth:!!c.readUInt32LE(148)}};
}

export function stockReference(half) {
  assert.equal(half.length,captureContract.outputBytes,'stock reference RGBA16F length');
  const result=Buffer.allocUnsafe(captureContract.referenceBytes);
  // resolve.slang:sceneUnits/readScene already undo attachment scaling before
  // writing sharp history. Do not divide a second time or apply display exposure.
  for(let p=0;p<960*540;++p)for(let channel=0;channel<3;++channel){
    const value=halfTable[half.readUInt16LE(p*8+channel*2)];finite(value,'stock reference RGB');result.writeFloatLE(value,p*12+channel*4);
  }
  return result;
}

const crcTable=Uint32Array.from({length:256},(_,value)=>{for(let i=0;i<8;++i)value=value&1?0xedb88320^(value>>>1):value>>>1;return value>>>0;});
export function crc32(bytes){let crc=0xffffffff;for(const value of bytes)crc=crcTable[(crc^value)&255]^(crc>>>8);return (crc^0xffffffff)>>>0;}
export class CaptureZip {
  constructor(path,limit=captureContract.archiveLimit){this.fd=openSync(path,'wx');this.limit=limit;this.position=0;this.entries=[];this.names=new Set();this.busy=false;}
  write(bytes){assert.ok(this.position+bytes.length<this.limit,'recording ZIP exceeds its strict byte limit');let at=0;
    while(at<bytes.length)at+=writeSync(this.fd,bytes,at,bytes.length-at);this.position+=bytes.length;}
  async add(name,bytes){
    assert.ok(!this.busy && this.fd!==null,'one open ZIP entry at a time');
    assert.ok(name==='capture.json' || /^renderer-turn-still\/(00(?:0[1-9]|[12][0-9]|3[0-9]|40))[.](rsup|rgba16f|reference[.]rgb32f|constants[.]bin)$/.test(name),'recording ZIP entry name');
    assert.ok(!this.names.has(name),'duplicate recording ZIP entry');assert.ok(Buffer.isBuffer(bytes) && bytes.length<=captureContract.packetBytes,'recording ZIP entry size');
    this.busy=true;
    try {
      const data=await new Promise((resolve,reject)=>deflateRaw(bytes,{level:6},(error,result)=>error?reject(error):resolve(result)));
      const file=Buffer.from(name),crc=crc32(bytes),offset=this.position,header=Buffer.alloc(30);
      header.writeUInt32LE(0x04034b50);header.writeUInt16LE(20,4);header.writeUInt16LE(0x800,6);header.writeUInt16LE(8,8);
      header.writeUInt16LE(0x21,12);header.writeUInt32LE(crc,14);header.writeUInt32LE(data.length,18);header.writeUInt32LE(bytes.length,22);header.writeUInt16LE(file.length,26);
      this.write(header);this.write(file);this.write(data);this.names.add(name);
      this.entries.push({name,bytes:bytes.length,compressedBytes:data.length,sha256:sha256(bytes),crc,offset});
    } finally {this.busy=false;}
  }
  finish(){
    assert.ok(!this.busy && this.fd!==null,'ZIP is ready to finish');const start=this.position;
    for(const entry of this.entries){const file=Buffer.from(entry.name),header=Buffer.alloc(46);
      header.writeUInt32LE(0x02014b50);header.writeUInt16LE(20,4);header.writeUInt16LE(20,6);header.writeUInt16LE(0x800,8);header.writeUInt16LE(8,10);
      header.writeUInt16LE(0x21,14);header.writeUInt32LE(entry.crc,16);header.writeUInt32LE(entry.compressedBytes,20);header.writeUInt32LE(entry.bytes,24);
      header.writeUInt16LE(file.length,28);header.writeUInt32LE(entry.offset,42);this.write(header);this.write(file);}
    const size=this.position-start,end=Buffer.alloc(22);end.writeUInt32LE(0x06054b50);end.writeUInt16LE(this.entries.length,8);end.writeUInt16LE(this.entries.length,10);
    end.writeUInt32LE(size,12);end.writeUInt32LE(start,16);this.write(end);this.close();return this.position;
  }
  close(){if(this.fd!==null){closeSync(this.fd);this.fd=null;}}
}
