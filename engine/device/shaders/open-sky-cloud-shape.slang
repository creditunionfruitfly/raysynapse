// The shapes of the clouds of Quality::openSky. Lengths are kilometres, times are seconds.
//
// A cloud is a group of puffs of rising air that share one flat base. Each puff rises, stands and dissolves, and so
// does the cloud. Sheets are a layer with cells or rolls. All of it follows from the state, a seed and the time: the
// CPU gets the same answer from the same whole numbers.
//
// Four maps hold the large shapes, so a march pays the same for any weather. The first three rest in the moving air:
//   cloudNear  up to three boxes around the camera, each with wider voxels. It holds the distance to the surface, .5
//              on it. A layer has four heights in xyzw and shares the last with the next layer, so one lookup is enough.
//   cloudFar   two squares around the camera, by columns. x: base. y: top, outside that of the nearest cloud.
//              z: distance to the outline. Inside, below zero, how level the top is. w: how far it has dissolved.
//   cloudHigh  the widest square. y: 0 a layer, 1 a heap, between them a layer that is still single clouds. z: kilometres
//              without any cloud. w: falling water, millimetres an hour. It does not know storms.
//   cloudBodies  a set of layers for each storm, only as many as there are: the distance to its body as a byte, see
//              stormPacked, and in the last layer its anvil, see cloudAnvilAt.
// The billows and wisps that a march adds come from cloudNoise. x: round bumps. y: strands. Two bytes for each texel:
// reads that miss the cache cost most of a march, and they cost by the byte.
//
// New weather comes as a second set of all maps. Every pass reads one of them.
//
// Passes: csCloudNoise and csCloudNoiseLevel once at the start, csCloudNear, csCloudFar and csCloudHigh for some
// tiles in every frame, and csCloudStorm where there are storms. Bindings 0 to 9 and 22 belong to this file.
#ifndef OPEN_SKY_CLOUD_SHAPE
#define OPEN_SKY_CLOUD_SHAPE
#include "open-sky.slang"

struct CloudFrame {
    float4 place;     // xy: add to x and z of the scene to come to the air frame. z: part of a second. w: near boxes, 0 off.
    int4 unit;        // xy: which square of 24 km of the air holds the origin of the air frame. z: whole seconds. w: seed.
    float4 drift;     // xy: how far the air has moved since the last frame, along x and z. z: how far billows have risen, wrapped at 24 km. w: levels
                      // that the noise of this tier lacks at the fine end.
    float4 eye;       // xy: the camera in the air frame. z: columns along the side of a near box. w: number of near boxes.
    float4 nearRise;  // x: lowest height of the near boxes, which do not count storms. y: their height. z: power of the spacing. w: heights, 1 + 3 n.
    Rows<3> near;     // xy: add to the air frame for this box. z: its width. w: the largest distance that it knows.
    float4 farPlace;  // xy: add for the finer far map. z: its width. w: texels along a side.
    float4 farWide;   // The same for the wider one.
    float4 highPlace; // The same for cloudHigh.
    float4 reach;     // xy: no cloud below or above. z: the same for all but storms. w: top of the anvils, 0 for none.
    float4 heaps;     // x: how many there are, not a share. y: base. z: thickness of the tallest. w: height of a cloud over its width.
    float4 habit;     // x: gathering in groups. y: in streets. z: power of the sizes, more small ones above 1. w: sideways lean of a tower.
    float4 sizes;     // Share of the clouds of the four sizes of cell: 0.6, 1.2, 2.4 and 4.8 km.
    float4 sheet;     // x: share of the sky. y: base. z: thickness. w: 0 cells, 1 rolls.
    float4 weave;     // x: relief of the underside. y: how torn the edges are. z: scraps below rain. w: level of the
                      // sheet that leaves the asked share of the sky above it.
    float4 wind;      // xy: unit direction of the wind at the clouds. zw: how much of the two directions of streets.
    float4 streets;   // Two unit directions of streets.
    float4 matter;    // x: extinction of dense cloud. y: height over which it gets dense. z: width of an edge. w: billows.
    float4 rain;      // x: millimetres an hour below the thick clouds. y: extinction of an anvil. z: heaps.x that covers as much as heaps
                      // can. w: how much of the clouds are heaps, for the map.
    float4 map;       // Share of the ground with clouds, from the caller. xy: add to the air frame. z: width. w: how much it counts.
    Rows<8> storms;   // Two for each of four: x and z in the air frame, radius, age 0 to 1; top, length of the anvil, rain, nothing.
    float4 maps;      // x: layer of cloudHigh. yz: lowest base and highest top in the light volume. w: heights that the volume of a storm holds, 1 + 3 n.
    float4 slots;     // Where the layers of each of the storms begin in cloudBodies: after so many others.
};
[[vk::binding(1,0)]] ConstantBuffer<CloudFrame> cloud : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(3,0)]] SamplerState wrap : register(s1); // Linear between texels and levels, repeats.
[[vk::binding(4,0)]] Texture3D<float2> cloudNoise : register(t0);
[[vk::binding(5,0)]] Texture2DArray<float4> cloudNear : register(t1);
[[vk::binding(6,0)]] Texture2DArray<float4> cloudFar : register(t2);
[[vk::binding(7,0)]] Texture2DArray<float4> cloudHigh : register(t3); // A layer for each set.
[[vk::binding(8,0)]] Texture2D<float4> cloudMap : register(t4);
[[vk::binding(22,0)]] Texture2DArray<float4> cloudBodies : register(t5);

static const float CLOUD_ANVIL=4.6;  // The most that an anvil and its pouches are thick, kilometres.
static const float CLOUD_UNIT=24.;   // All that repeats in the air frame repeats after half this many kilometres.
static const float CLOUD_BILLOW=.15; // The large billows move the surface by this much at most.
static const float CLOUD_DETAIL=.06; // The detail that a march adds, at most.
// Heads push the skin of a storm out of its volume by so much at most: those of 400 m and those of 150 m.
static const float STORM_HEADS=.24, STORM_SMALL=.08, STORM_PUSH=STORM_HEADS+STORM_SMALL, STORM_OUT=.4;
static const float STORM_BACK=2.4; // Mirrors cloudStormBack.
// The proportions of a storm, in one place. They follow from how much air a severe storm lifts, 290 000 tonnes a second,
// and how long it lives, see the record. Mirrored by StormForm of the CPU.
static const float STORM_STEM=.24;    // Radius of the core over the height of the storm, at least. A tower is about as wide as it is deep.
static const float ANVIL_ROOT=.92;    // Radius of the tower where its anvil begins, in radii of the storm. More if the core is stout, see cloudStormRoot.
static const float ANVIL_SOURCE=1.25; // Kilometres that the ice of a storm of 1 km gets ahead of the tower against a wind of 1 m/s.
static const float ANVIL_HOURS=3.1;   // Kilometres of anvil for each m/s of that wind,
static const float ANVIL_STILL=3.2;   // and radii of the storm that it reaches without any.
static const float ANVIL_LIP=.9, ANVIL_CLIMB=.5; // Kilometres: at its rim, and how much more for each one inside, up to the next.
static const float ANVIL_DEEP=2.8, ANVIL_THINS=1.8, ANVIL_FUNNEL=1.2; // Kilometres: beside the tower, less behind it, more over the core.
static const float ANVIL_VEIL=.25;    // Kilometres: at the far end, where it is a veil of fibres.
static const float CLOUD_FRINGE=.1;  // Nothing is added farther than this from the surface that the maps hold.

// Whole numbers in, whole numbers out: the same on every graphics card and on the CPU.
uint3 cloudDice(int2 cell,uint salt) {
    uint3 v=uint3(asuint(cell.x),asuint(cell.y),salt*747796405u+asuint(cloud.unit.w));
    v=v*1664525u+1013904223u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    v^=v>>16u;
    v.x+=v.y*v.z; v.y+=v.z*v.x; v.z+=v.x*v.y;
    return v;
}
float3 cloudRand(uint3 v) { return float3(v>>8u)/16777216.; }

// ---- What a march reads -------------------------------------------------------------------------------------------
// Places are kilometres: x and z of the scene, y the height above the sea, with the curve of the earth taken out.
// Lowest base and highest top of all clouds now, kilometres above the sea.
float2 cloudLevels() { return cloud.reach.xy; }
// How far the air has moved since the last frame, kilometres. The clouds of all heights travel together.
float3 cloudDrift(float height) { return float3(cloud.drift.x,0,cloud.drift.y); }
// Add this to a place to come to the frame that travels with the air. It jumps by whole CLOUD_UNITs, and cloud.unit.xy
// counts them: a map in that frame keeps its texels when a whole number of them fits into CLOUD_UNIT.
float3 cloudAnchor() { return float3(cloud.place.x,0,cloud.place.y); }

// Distance to the surface in one of the near boxes, kilometres, at most the largest that it knows.
// The boxes around the camera have a set of layers each.
float cloudHeld(float2 at,float y,int set,float most) {
    float up=pow(saturate((y-cloud.nearRise.x)/cloud.nearRise.y),1./cloud.nearRise.z)*(cloud.nearRise.w-1.);
    float layers=(cloud.nearRise.w-1.)/3., layer=min(floor(up/3.),layers-1.), f=up-3.*layer;
    float4 s=cloudNear.SampleLevel(wrap,float3(at,layer+layers*float(set)),0);
    float d=f<1. ? lerp(s.x,s.y,f) : f<2. ? lerp(s.y,s.z,f-1.) : lerp(s.z,s.w,f-2.);
    return (.5-d)*2.*most;
}
float4 cloudFarAt(float2 air);
float cloudColumn(float y,float4 f);
float cloudNearAt(float3 air,int box) {
    float4 m=cloud.near[box];
    float gap=cloudHeld((air.xz+m.xy)/m.z,air.y,box,m.w);
    // Scraps and shelves below a storm hang lower than the boxes. The columns of the far map know their ends.
    [branch] if(cloud.reach.w>0. && air.y<cloud.nearRise.x) gap=min(cloudColumn(air.y,cloudFarAt(air.xz)),max(abs(gap),.1));
    return gap;
}
// The square that holds a storm: its middle in the air frame and its width.
float3 cloudStormPlace(int i) {
    float4 a=cloud.storms[2*i];
    float2 lean=cloud.wind.xy*cloud.habit.w*max(0.,cloud.storms[2*i+1].x-cloud.heaps.y);
    return float3(a.xy+.5*lean,5.2*a.z+length(lean));
}
// Storms that a look can meet, a bit each. A march leaves out what its ray never comes near.
static uint cloudStorms=15u;
static uint cloudIces=15u; // The same for their anvils.
// Kilometres to the body of a storm, never too many. Towers and scraps stay within a cone around the axis, which leans with
// the wind: 2.1 of its radii wide at the base and 1.1 at the top for every size, age and wind, and a little more here.
float cloudStormAway(int i,float3 air) {
    float4 a=cloud.storms[2*i]; float high=cloud.storms[2*i+1].x-cloud.heaps.y, up=max(0.,air.y-cloud.heaps.y), top=cloudStormTop(a.z,high);
    float slim=abs(2.4*a.z-top)/high, lean=slim+cloud.habit.w, wide=max(2.4*a.z-slim*up,top)+.15;
    return (length(air.xz-a.xy-cloud.wind.xy*cloud.habit.w*up)-wide)/sqrt(1.+lean*lean); // Its side is not upright.
}
// Radius of the bubbles of the core, for a storm of that radius and height.
float cloudStormCore(float r,float high) { return max(.46*r,min(STORM_STEM*high,.9*r)); }
// Radius of the tower where its anvil begins. A stout core has a wide head, and the anvil starts from the width of that.
float cloudStormRoot(float r,float high) { return ANVIL_ROOT*r+2.*(cloudStormCore(r,high)-.46*r); }
// How far its towers reach from the axis at the top.
float cloudStormTop(float r,float high) { return 1.2*r+1.4*(cloudStormCore(r,high)-.46*r); }
// The volume of a storm leans with it and gets narrower toward its top. Its middle and its width at a height.
float3 cloudStormBox(int i,float y) {
    float4 a=cloud.storms[2*i]; float up=y-cloud.heaps.y, tall=max(.1,cloud.storms[2*i+1].x-cloud.heaps.y);
    return float3(a.xy+cloud.wind.xy*cloud.habit.w*up,lerp(4.8*a.z,max(3.4*a.z,2.12*cloudStormTop(a.z,tall)),saturate(up/tall)));
}
// A distance as a byte: steps of 2 m at the surface and wider ones away from it, up to 2 km.
static const float CLOUD_HELD=.3, CLOUD_KNOWN=2.;
float stormPacked(float d) { return .5-.5*clamp(d*(1.+CLOUD_HELD/CLOUD_KNOWN)/(abs(d)+CLOUD_HELD),-1.,1.); }
float stormUnpacked(float v) { float s=(1.-2.*v)/(1.+CLOUD_HELD/CLOUD_KNOWN); return CLOUD_HELD*s/(1.-abs(s)); }
// The heights that the volume of a storm holds, evenly: from below its shelf and its scraps to above its anvil.
float2 cloudStormRise(int i) { return float2(cloud.heaps.y-.8,cloud.storms[2*i+1].x+.5); }
// How much of the body of a storm is there: less of it at both ends of its life. Mirrors cloudStormThere of the CPU.
float cloudStormThere(float age) { return smoothstep(0.,.06,age)*(1.-smoothstep(.76,1.,age)); }
// Distance to the storms without the heads on their skin, below zero inside. `away`: to the cones around them, which hold
// their scraps too.
float cloudStormGap(float3 air,out float away) {
    float gap=1e3; away=1e3; uint left=cloud.reach.w>0. ? cloudStorms : 0u;
    [loop] for(int n=0;n<4;++n) {
        if(left==0u) break;
        int i=int(firstbitlow(left)); left&=left-1u;
        float4 a=cloud.storms[2*i];
        if(a.z<=0.) continue;
        float held=cloudStormAway(i,air), there=cloudStormThere(a.w);
        away=min(away,held);
        if(there<=0.) continue;
        [branch] if(held<=.6) {
            float3 box=cloudStormBox(i,air.y); float2 at=(air.xz-box.xy)/box.z;
            float2 rise=cloudStormRise(i); float up=saturate((air.y-rise.x)/(rise.y-rise.x))*(cloud.maps.w-1.);
            float layers=(cloud.maps.w-1.)/3., layer=min(floor(up/3.),layers-1.), f=up-3.*layer;
            float4 s=cloudBodies.SampleLevel(wrap,float3(clamp(at,-.49,.49)+.5,layer+(layers+1.)*cloud.slots[i]),0);
            held=max(held,stormUnpacked(f<1. ? lerp(s.x,s.y,f) : f<2. ? lerp(s.y,s.z,f-1.) : lerp(s.z,s.w,f-2.))+STORM_BACK*saturate(a.w>.5 ? 3.*(1.-there)-2.*saturate((air.y-cloud.heaps.y)/(cloud.reach.w-cloud.heaps.y)) : 1.-there)); // It dissolves from its base upward.
        }
        gap=min(gap,held);
    }
    return gap;
}
float cloudStormGap(float3 air) { float away; return cloudStormGap(air,away); }
// The square that holds the anvil of a storm and turns with the wind: its middle in the air frame, and half of its width.
float3 cloudAnvilPlace(int i) {
    float4 a=cloud.storms[2*i], b=cloud.storms[2*i+1];
    return float3(a.xy+cloud.wind.xy*(cloud.habit.w*(b.x-cloud.heaps.y)+.57*b.y-a.z),max(.57*b.y+a.z,.42*b.y+1.5*a.z)+2.);
}
// Thickness of the anvils over a place, below zero a distance that is never more than that to them. A layer holds the first kilometre of it in x, up to
// three more in y and the distance in z.
float cloudAnvilAt(float2 air) {
    float most=-1e3;
    [loop] for(int i=0;i<4;++i) {
        if((cloudIces>>uint(i)&1u)==0u) continue;
        if(cloud.storms[2*i].z<=0. || cloud.storms[2*i].w<=.25) continue;
        float3 m=cloudAnvilPlace(i); float2 d=(air-m.xy)/m.z; d=float2(dot(d,cloud.wind.xy),dot(d,float2(-cloud.wind.y,cloud.wind.x)));
        float beside=(max(abs(d.x),abs(d.y))-.99)*m.z;
        if(beside>3.) { most=max(most,-beside); continue; }
        float layers=(cloud.maps.w-1.)/3.; float3 s=cloudBodies.SampleLevel(wrap,float3(.5+.5*clamp(d,-.99,.99),layers+(layers+1.)*cloud.slots[i]),0).xyz;
        float thick=s.x+3.*s.y-3.*s.z;
        most=max(most,beside>0. ? -length(float2(min(thick,0.),beside)) : thick);
    }
    return most;
}
// Water that falls from the storms, millimetres an hour.
float cloudStormRain(float2 air) {
    float wet=0.;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i], b=cloud.storms[2*i+1];
        if(a.z<=0. || b.z<=0.) continue;
        float d=length(air-a.xy-cloud.wind.xy*.35*a.z)/a.z;
        wet=max(wet,b.z*smoothstep(.2,.4,a.w)*(1.-smoothstep(.74,.86,a.w))*(1.-smoothstep(.25,1.2,d)));
    }
    return wet;
}
float cloudBeyond(float3 air) { return cloudColumn(air.y,cloudFarAt(air.xz)); }
int cloudBox(float2 air,out float next) {
    float away=max(abs(air.x-cloud.eye.x),abs(air.y-cloud.eye.y));
    next=0.;
    if(cloud.place.w<=0.) return 3;
    [loop] for(int i=0;i<3;++i) {
        if(i>=int(cloud.eye.w)) break;
        float half=.5*cloud.near[i].z; // The last sixteenth may still hold what was there before.
        if(away<half*.86) { next=max(smoothstep(.72,.86,away/half),1.-cloud.place.w); return i; }
    }
    return 3;
}
float4 cloudFarAt(float2 air) {
    float2 d=abs(air-cloud.eye.xy);
    bool wide=max(d.x,d.y)>cloud.farPlace.z*.46;
    float4 m=wide?cloud.farWide:cloud.farPlace;
    return cloudFar.SampleLevel(wrap,float3((air+m.xy)/m.z,wide?1.:0.),0);
}
float4 cloudHighAt(float2 air) { return cloudHigh.SampleLevel(wrap,float3((air+cloud.highPlace.xy)/cloud.highPlace.z,cloud.maps.x),0); }

// Billows travel up with the air, so a top rolls out instead of passing through a noise that stands still.
float cloudRisen(float y) { return y-cloud.drift.z; }
// Creases between billows are shallow. Where three of them meet they would be pores.
float cloudCrease(float v,float flat=3.) { return v<0. ? v/(1.-flat*v) : v; }
// The large billows, 400, 200 and 100 m across. They grow with the height above the base.
// The level of the noise with texels of about `width`, for finest texels of `texel` kilometres. A whole level, not a mix of
// two: these reads miss the cache of the card, and they were most of the cost of a march.
float cloudLevel(float width,float texel) { return floor(max(0.,log2(width/texel))+.5); }
float2 cloudNoiseAt(float3 at,float level) { return cloudNoise.SampleLevel(wrap,at,max(0.,level-cloud.drift.w)); }
float2 cloudBillows(float3 air,float width) { return cloudNoiseAt(float3(air.xz,cloudRisen(air.y))/1.6,cloudLevel(width,.0125)); }
// Tall clouds are rougher toward their tops. The maps are too coarse for that, so the place where they are read moves by
// up to half this many kilometres.
float cloudPushes(float y) { return .1*cloud.matter.w*smoothstep(.3,3.5,y-cloud.heaps.y); }
// Where to: waves of 800 and 400 m that repeat after CLOUD_UNIT. Steeper ones would fold the surface into pits.
float3 cloudWaves(float3 air) {
    float3 p=6.2831853/CLOUD_UNIT*float3(air.x,cloudRisen(air.y),air.z);
    float3 a=sin(float3(27.*p.x+11.*p.y-9.*p.z,25.*p.y+13.*p.z+7.*p.x,29.*p.z-10.*p.x+8.*p.y));
    return .35*a*float3(1.,.6,1.)+.1*sin(float3(55.*p.y-19.*p.x,53.*p.z+21.*p.y,57.*p.x-17.*p.z)+a.yzx);
}
// A base is flat: the air condenses at one height. Billows begin above it.
// `inner`: 0 at the rim of a cloud, which is as rough at its base as above, and 1 under its body. `least`: what is
// left of the billows there.
float cloudUneven(float up,float inner,float least) { return lerp(1.,least,inner*(1.-smoothstep(.02,.14,up))); }

// Distance to the clouds from a column of the far map.
float cloudColumn(float y,float4 f) {
    if(f.z>0.) return length(float2(f.z,max(0.,max(y-f.y,f.x-y))));
    return max((y-f.y)*clamp(sqrt(-6.*f.z),.2,1.),f.x-y);
}
// Distance to the anvil of a storm. Pouches hang from its underside.
float cloudAnvil(float3 air,float thick) {
    if(cloud.reach.w<=0.) return 1e3;
    if(thick<=0.) return length(float2(thick,max(0.,air.y-cloud.reach.w)));
    float bottom=cloud.reach.w-thick;
    if(abs(air.y-bottom)<.6) { // Pouches below, in lines along the wind.
        float2 along=float2(dot(air.xz,cloud.wind.xy)/8.4,dot(air.xz,float2(-cloud.wind.y,cloud.wind.x))/3.6);
        bottom-=.6*saturate(thick-.3)*cloudNoiseAt(float3(along,air.y/3.2),1.).r;
    }
    return max(air.y-cloud.reach.w,bottom-air.y);
}
// Distance to the surface with the largest lobes only, below zero inside.
float cloudGap(float3 air) {
    float next; int box=cloudBox(air.xz,next);
    if(box>2) return min(cloudBeyond(air),cloudStormGap(air));
    float gap=cloudNearAt(air,box);
    if(next>0.) {
        float other=box+1<int(cloud.eye.w) ? cloudNearAt(air,box+1) : cloudBeyond(air);
        gap=lerp(gap,min(other,cloud.near[box].w),next);
    }
    return min(gap,cloudStormGap(air));
}

// The body of a storm, by its place alone. x: 1 there, 0 away from it. y: 1 on the side where the wind goes. There it
// dissolves, while new towers grow on the other one. At the end of its life all of it does.
float2 cloudStormy(float3 air) {
    float2 o=0;
    if(cloud.reach.w<=0.) return o;
    [loop] for(int i=0;i<4;++i) {
        float4 a=cloud.storms[2*i];
        if((cloudStorms>>uint(i)&1u)==0u || a.z<=0.) continue;
        float2 d=(air.xz-a.xy-cloud.wind.xy*cloud.habit.w*max(0.,air.y-cloud.heaps.y))/a.z;
        float here=1.-smoothstep(2.,2.6,length(d));
        if(here>o.x) o=float2(here,max(smoothstep(.2,1.2,dot(d,cloud.wind.xy)),smoothstep(.72,.95,a.w)*(1.+.65*smoothstep(.84,1.,a.w))));
    }
    return o;
}
// Farther than this from the storm that its volume holds, nothing is added to it. `much`: how strong its heads are. They
// shrink with the distance, so less than the sum of both reaches.
float cloudStormEdge(float much) { return (CLOUD_FRINGE+STORM_PUSH*much)/(1.+STORM_PUSH*much/STORM_OUT); }
// How far a head stands out at a place of the noise, 0 to 1: a steep side between a round top and a level border. The
// border is as high where three heads meet, or no sun would reach down there and the skin would have dark pits.
float stormHead(float v) { v=(v-.55)/.2; return .5+.5*v/(1.+(v<0. ? 3. : 1.)*abs(v)); }
// Patches of some kilometres where a storm is calm, 0, or boils, 1.
float cloudBoils(float3 air) {
    float3 p=6.2831853/CLOUD_UNIT*float3(air.x,cloudRisen(air.y),air.z);
    return smoothstep(-.5,.6,sin(8.*p.x+5.*p.y-6.*p.z+1.5*sin(7.*p.z-4.*p.x+6.*p.y)));
}
// Where a ray can meet clouds, worked out once for all of its looks. Lengths are kilometres along it.
struct CloudWay {
    float2 low; // Between the lowest base and the top of the tallest heap or sheet.
    float2 ice; // Where anvils hang.
};
// What one look at the maps says about a place `s` kilometres along such a ray.
struct CloudNearby {
    float gap;   // To the surface with its largest lobes, below zero inside. As cloudGap, with the push of tall clouds.
    float reach; // Kilometres around the place that surely hold no cloud. Counts all detail. 0 where the gap says more.
    float push;  // cloudPushes there.
};
// `free`: ask for the reach too. It comes from wider maps, so only where the finest one says that nothing is near.
CloudNearby cloudNearby(float3 air,float s,CloudWay way,float ice,bool free) {
    CloudNearby o; float next; int box=cloudBox(air.xz,next);
    bool low=s>=way.low.x && s<way.low.y; float3 still=air;
    o.push=cloudPushes(air.y); o.reach=0.;
    if(o.push>.01) air+=o.push*cloudWaves(air);
    float way_=1e3, aside=1e3; // Kilometres to what is not a storm, and to all that belongs to one but its anvil.
    [branch] if(box<3) {
        o.gap=cloudNearAt(air,box);
        [branch] if(next>0.) {
            float other=box+1<int(cloud.eye.w) ? cloudNearAt(air,box+1) : cloudBeyond(air);
            o.gap=lerp(o.gap,min(other,cloud.near[box].w),next);
        }
        free=free && o.gap>=.9*cloud.near[0].w;
        // The top of a sheet falls steeply at its edge.
        [branch] if(free && low) {
            int wide=int(cloud.eye.w)-1; float gap=wide>box ? cloudNearAt(still,wide) : o.gap-o.push;
            way_=gap*(cloud.sheet.x>0. ? .75 : .9)-.5*cloud.near[wide].z/cloud.eye.z;
        }
    } else {
        float4 f=cloudFarAt(air.xz);
        o.gap=cloudColumn(air.y,f);
        // Above a base only the way to the next outline is sure: a tower may stand beside it. A heap beside a sheet has
        // the lower base.
        float base=cloud.heaps.x>0. ? min(f.x,cloud.heaps.y-.04) : f.x;
        if(low) way_=length(float2(max(0.,f.z-cloud.farWide.z/cloud.farWide.w),max(0.,.9*(base-air.y))));
    }
    [branch] if(cloudStorms!=0u) { // What is taken off below does not hold for a storm.
        float away, storm=cloudStormGap(still,away), edge=cloudStormEdge(cloud.matter.w);
        o.gap=min(o.gap,storm); way_=min(way_,.95*storm-edge+CLOUD_FRINGE+o.push); aside=.95*away-edge;
    }
    [branch] if(free) {
        float4 high=cloudHighAt(air.xz);
        o.reach=way_-CLOUD_FRINGE-o.push-(cloud.sheet.x>0. ? .03 : 0.);
        if(s<way.low.x) o.reach=min(o.reach,way.low.x-s);
        o.reach=max(o.reach,min(high.z,aside)); // The map does not know storms.
        if(s<way.ice.x) o.reach=min(o.reach,way.ice.x-s); else if(s<way.ice.y) o.reach=min(o.reach,-ice-.8);
        if(o.gap<.3 && box>2 || box<3 && o.reach<.8*o.gap) o.reach=0.; // Close to a cloud the gap is better.
    }
    return o;
}

float cloudDense(float up,float soft) {
    return cloud.matter.x*lerp(1.,.3,smoothstep(.45,1.,soft))*(.35+.65*pow(min(up/cloud.matter.y,10.),2./3.));
}
struct CloudSeen {
    float loss; // Extinction per kilometre.
    float gap;  // Kilometres to the surface with its detail, below zero inside.
    float fold; // 0 in a crease between billows, 1 on top of one.
};
// Billows and wisps on a surface at the distance `gap`, see CloudNearby. `width`: size of a pixel or a step there. Detail
// finer than that is left out without changing the size of the cloud.
CloudSeen cloudDetailed(float3 air,float gap,float push,float width) {
    CloudSeen o; o.loss=0.; o.gap=gap; o.fold=.5;
    float2 stormy=0; [branch] if(cloudStorms!=0u) stormy=cloudStormy(air); // A storm is a hundred times as large as a heap, so its skin has another scale.
    float vast=saturate(2.*stormy.x-1.), slight=saturate(1.-2.*stormy.x), form=0., crest=1.;
    float much=vast*cloud.matter.w;
    if(gap>cloudStormEdge(much)) { o.gap-=STORM_PUSH*much*saturate(1.-gap/STORM_OUT); return o; }
    float4 column=cloudFarAt(air.xz); float kind=cloudHighAt(air.xz).y;
    float up=max(0.,air.y-column.x), rise=cloudRisen(air.y), soft=column.w, inner=smoothstep(0.,.05,-column.z), uneven=cloudUneven(up,inner,lerp(.35,.1,kind))*cloud.matter.w; // A layer has lumps below.
    // How close the eye is, for looks into a cloud and not for the way to it, and how far the body that the maps hold.
    float close=slight*(1.-smoothstep(.006,.012,width))*(1.-smoothstep(.5,1.2,length(air-float3(cloud.eye.x,sky.eye.w,cloud.eye.y)))), bare=max(0.,gap-.005);
    // Billows on billows: the small ones stand on the large ones and hardly in the creases between them. Less of all
    // away from the body, or bits would float beside it.
    float2 rough=cloudBillows(air,width);
    float large=cloudCrease(rough.r-.5), curl=rough.g;
    [branch] if(vast>0.) { // Heads push the skin of a storm outward. Between them it stays where it is.
        float3 q=float3(.6*air.x-.8*air.z,.8*air.x+.6*air.z,rise);
        float small=cloudNoiseAt(q/.6,cloudLevel(width,.0047)).r;
        float calm=cloudBoils(air)*(1.-.8*smoothstep(cloud.reach.w-5.5,cloud.reach.w-1.,air.y)*(1.-smoothstep(cloud.reach.w-.1,cloud.reach.w+.3,air.y)));
        // Round on top, and between them a line that is no deeper where three of them meet, or the skin would have pores.
        // The small ones stand on half of the large ones only. The others are smooth.
        float head=stormHead(rough.r), knob=stormHead(small)*cloudBoils(3.7*air.zxy);
        form=.4*(head-.6); crest=1.-vast;
        gap-=vast*cloud.matter.w*smoothstep(0.,.25,up)*lerp(.35,1.,calm)*saturate(1.-gap/STORM_OUT)*(STORM_HEADS*head+STORM_SMALL*knob*head);
    }
    o.gap=gap;
    if(gap>CLOUD_FRINGE) return o;
    gap-=(2.*CLOUD_BILLOW*cloudUneven(up,inner,lerp(.8,.4,kind))*cloud.matter.w+1.2*push)*crest*saturate(1.-gap/CLOUD_FRINGE)*large;
    o.gap=gap; o.fold=saturate(.5+2.*form+.8*large*crest);
    [branch] if(gap<CLOUD_DETAIL && vast<=0.) {
        // Turned against the maps and against each other, and still repeating after CLOUD_UNIT.
        float3 q=float3(.6*air.x-.8*air.z,.8*air.x+.6*air.z,rise);
        float2 n=cloudNoiseAt(q/(4.8/13.),cloudLevel(width,.0029));
        float lump=cloudCrease(n.r-.5), crowd=saturate(1.+2.2*large);
        curl=n.g;
        [branch] if(width<.012) {
            float3 s=float3(5.*air.x+12.*air.z,5.*air.z-12.*air.x,13.*rise)/13.;
            float2 m=cloudNoiseAt(s/(24./13./20.),cloudLevel(width,.00072));
            float k=1.-smoothstep(.006,.012,width);
            lump+=.9*k*cloudCrease(m.r-.5)*saturate(1.+2.*lump); curl+=.4*k*(m.g-.5)+close*(1.2*(m.g-.5)+.15);
        }
        o.gap-=2.*CLOUD_DETAIL*uneven*(cloud.reach.w>0. ? slight : 1.)*saturate(1.-gap/.05)*crowd*lump;
        o.fold=saturate(o.fold+crowd*lump);
    }
    // Where a cloud grows, at its top, the edge is a surface. Its sides thin out in strands over some tens of metres.
    // Where it dissolves, and a little at its base, wisps reach far in, and each of them has an edge of its own.
    soft=lerp(soft,.6*stormy.y,vast);
    float torn=saturate(1.3*soft+.35*(1.-smoothstep(0.,.08,up))*inner);
    float grows=lerp(smoothstep(.45,.8,up/max(.1,column.y-column.x))*(1.-smoothstep(.1,.5,soft)),1.-stormy.y,vast), thins=.08*(1.-grows)*smoothstep(0.,.06,air.y-column.x);
    float shed=soft*kind; // Layers shed no shreds.
    float strands=.14*(1.+2.*vast), reaches=strands*(lerp(.25,.5,shed)-curl*lerp(.95,1.35,shed)); // How far outside wisps begin.
    // From a few hundred metres wisps that fade over 40 m are a smooth veil, and a bit of cloud that a billow lifts off the
    // body stands on a cone of it. So close up they are finer, have sharper edges and hold to the body.
    float thin=saturate((reaches-3.5*close*bare-gap)/(strands*lerp(.3,.12,close)));
    o.gap-=thins*(.3-curl); // Mostly inward, so a cloud keeps its size.
    float dense=saturate(-o.gap/(cloud.matter.z+width+thins));
    o.gap=lerp(o.gap,min(o.gap,gap-reaches),torn); // The march goes by it, so it is the way to the first thin cloud.
    o.loss=cloudDense(up,soft)*lerp(dense,thin,torn);
    return o;
}
// The ice of an anvil, over what is known of a place already.
void cloudIce(float3 air,float width,float thick,inout CloudSeen o) {
    float anvil=cloudAnvil(air,thick);
    o.gap=min(o.gap,anvil); // A ray outside must know of it, or it jumps across the thin end.
    [branch] if(anvil<0.) { // Thin, smooth, drawn out along the wind.
        float2 along=float2(dot(air.xz,cloud.wind.xy)/9.+.35*(air.y-cloud.reach.w),dot(air.xz,float2(-cloud.wind.y,cloud.wind.x))/1.6);
        float fibre=cloudNoiseAt(float3(along,air.y/2.4),cloudLevel(width,.0125)).g;
        o.loss=max(o.loss,cloud.rain.y*smoothstep(0.,.9,thick)*saturate(-anvil/.35)*lerp(1.,saturate(2.*fibre-.2),.85*saturate(1.6-thick)));
    }
}

// Extinction without detail, for the maps of light and shadow. The mean is that of cloudAt with a width of 100 m.
// `clear`: kilometres around the place without any, for callers who can leave out looks.
// A beam finds gaps between billows that the mean closes, so in the map of shade a heap ends farther inside. Then as much
// of the light of the sun reaches the land as along rays through all detail. A layer keeps its whole thickness.
#ifdef SHADOW
float cloudEdge() { return lerp(.069,.014,cloud.rain.w); }
#else
float cloudEdge() { return .069; }
#endif
float cloudCoarse(float3 p,out float clear) {
    clear=0.;
    if(p.y<cloud.reach.x || p.y>cloud.reach.y) return 0.;
    float3 air=p+cloudAnchor();
    float2 stormy=cloudStormy(air); float vast=saturate(2.*stormy.x-1.);
    float gap=cloudGap(air)-.08*vast, edge=cloudEdge(), ice=0.; // The billows of a storm make it larger.
    if(cloud.reach.w>0. && air.y>cloud.reach.w-CLOUD_ANVIL) { float thick=cloudAnvilAt(air.xz); ice=lerp(.75,1.,smoothstep(.7,1.6,thick))*cloud.rain.y*smoothstep(0.,.9,thick)*saturate(-cloudAnvil(air,thick)/.35); }
    if(gap>edge) { if(cloud.reach.w<=0. || air.y<cloud.reach.w-CLOUD_ANVIL-1.) clear=min(gap-edge,.95); return ice; }
    float4 column=cloudFarAt(air.xz);
    return max(ice,cloudDense(max(0.,air.y-column.x),lerp(column.w,.6*stormy.y,vast))*saturate((edge-gap)/.2));
}
float cloudCoarse(float3 p) { float clear; return cloudCoarse(p,clear); }
// Falling water at a place of the scene, millimetres an hour, and the height of the base above it.
float cloudRain(float2 place) {
    float2 air=place+cloud.place.xy; float wet=cloudHighAt(air).w;
    [branch] if(cloud.reach.w>0.) wet=max(wet,cloudStormRain(air));
    return wet;
}
float cloudBase(float2 place) { return cloudFarAt(place+cloud.place.xy).x; }
#endif
