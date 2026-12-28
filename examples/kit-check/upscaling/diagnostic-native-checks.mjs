// SPDX-License-Identifier: MIT
// CPU checks for the software-card fixture. These use authored scene landmarks,
// never a renderer-produced picture as the authority for which way is up.
import assert from 'node:assert/strict';

export const softwareSize={width:480,height:270,frames:12};
export const targetBox={x:312,y:12,width:160,height:160};
export const softwareParts=['off','native','quality','mode-change','target'];

export function softwarePart(name) {
  if(name===null || name===undefined || name==='all') return 'all';
  assert.ok(softwareParts.includes(name),`Unknown --part ${name}; expected all or ${softwareParts.join(', ')}`);
  return name;
}

export function softwarePartScenarios(name) {
  switch(softwarePart(name)) {
    case 'all': return {modes:[['absent',-1],['native',1],['quality',2],['off-after-quality',0]],changes:['mode-change','target']};
    case 'off': return {modes:[['absent',-1],['off-after-quality',0]],changes:[]};
    case 'native': return {modes:[['native',1]],changes:[]};
    case 'quality': return {modes:[['quality',2]],changes:[]};
    case 'mode-change': return {modes:[],changes:['mode-change']};
    case 'target': return {modes:[],changes:['target']};
  }
}

export function pictureContent(image,name) {
  const {width,height,data}=image;
  assert.ok(Number.isInteger(width) && width>0 && Number.isInteger(height) && height>0,`${name} has a picture size`);
  assert.equal(data.length,width*height*4,`${name} has RGBA pixels`);
  const low=[255,255,255],high=[0,0,0];
  for(let i=0;i<data.length;i+=4)for(let c=0;c<3;++c) {
    low[c]=Math.min(low[c],data[i+c]);high[c]=Math.max(high[c],data[i+c]);
  }
  assert.ok(Math.max(...high)>8,`${name} is black`);
  assert.ok(high.some((value,c)=>value-low[c]>=16),`${name} is one colour or flat`);
}

export function uprightScene(image,name,aspect=image.width/image.height) {
  pictureContent(image,name);
  // The host places unlit red/blue panels at camera-space x=-.55, y=+/- .65,
  // relative to tan(verticalFov/2). Bounds include the twelve-frame camera turn
  // and a generous margin around the interiors at either output resolution.
  const x0=Math.floor(image.width*(.5-.9/(2*aspect))),x1=Math.ceil(image.width*(.5-.2/(2*aspect)));
  const marker=(channel,y0,y1,label)=>{
    let matches=0,total=0;
    for(let y=Math.floor(y0*image.height);y<Math.ceil(y1*image.height);++y)
      for(let x=x0;x<x1;++x) {
        const i=(y*image.width+x)*4,other=Math.max(image.data[i+(channel+1)%3],image.data[i+(channel+2)%3]);
        if(image.data[i+channel]>=60 && image.data[i+channel]-other>=40)++matches;
        ++total;
      }
    const coverage=matches/total;
    assert.ok(coverage>=.08,`${name} lacks the ${label} scene marker in its authored position (${coverage.toFixed(3)})`);
    return coverage;
  };
  return {redAbove:marker(0,.075,.275,'upper red'),blueBelow:marker(2,.725,.925,'lower blue')};
}

export function cropPicture(image,box) {
  assert.ok(box.x>=0 && box.y>=0 && box.x+box.width<=image.width && box.y+box.height<=image.height,'crop is inside the picture');
  const data=Buffer.alloc(box.width*box.height*4);
  for(let y=0;y<box.height;++y) {
    const first=((box.y+y)*image.width+box.x)*4;
    data.set(image.data.subarray(first,first+box.width*4),y*box.width*4);
  }
  return {width:box.width,height:box.height,data};
}
