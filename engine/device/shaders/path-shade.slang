// SPDX-License-Identifier: MIT
#define OPEN_AIR 1
#include "path-input.slang"
#include "fog.slang"
#include "path-surfaces.slang"
#include "path-bsdf.slang"
#include "path-lights.slang"

struct Sequence {
    uint pixel, sampleIndex, dimension;
    float one(uint i) { return pathNumber(photo.options.x,pixel,sampleIndex,dimension+i); }
    float2 pair(uint i) { return float2(one(i),one(i+1u)); }
};
float3 fromClip(float2 clip, float z) {
    float4 world = photo.inverse.apply(float4(clip,z,1.));
    return world.xyz / world.w;
}
void primary(float2 pixel, out float3 eye, out float3 d) {
    float2 clip = pixel / float2(photo.size.xy) * float2(2.,-2.) + float2(-1.,1.);
    float3 aim = fromClip(clip,.5);
    bool parallel = photo.options.y != 0u;
    d = parallel ? photo.forward.xyz : normalize(aim-frame.eyeTime.xyz);
    eye = parallel ? aim - d * dot(d,aim-frame.eyeTime.xyz) : frame.eyeTime.xyz;
}

[shader("compute")][numthreads(8,8,1)]
void csPhotograph(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= photo.size.xy)) return;
    uint index = pathIndex(id.xy);
    float4 raster = photograph[index].guide;
    PathPixel output = (PathPixel)0;
    // Establish coverage once at the raster sample. Comparing a jittered
    // point with that depth each frame would randomly expose the raster
    // surface behind a sloping object. Keep the centre guide through a
    // still, including when a later subpixel sample falls outside the tree.
    float2 motion = raster.xy * float2(photo.size.xy);
    bool fixedPixel = fixedPathPixel(photo.size.z,dot(motion,motion));
    [branch] if (fixedPixel) {
        PathPixel centre = history[index];
        photograph[index] = centre;
        if (centre.diffuse.w <= 0.) return;
    } else photograph[index] = output;
    Sequence numbers = { index, photo.size.z, 0u };
    float2 pixel = float2(id.xy) + .5;
    float2 jitter = fixedPixel ? numbers.pair(0u) - .5 : float2(0.);
    float3 eye, ray;
    primary(pixel + jitter, eye, ray);
    LightPair sum = (LightPair)0;
    float3 through = 1.;
    Medium medium = (Medium)0;
    bool glossy = false;
    float cone = 0., skyWeight = 1.;
#ifdef PATH_DISPLACEMENT
    RestPlane rest = (RestPlane)0;
    rest.slot = -1;
#endif
    [loop] for (uint bounce = 0u; bounce <= photo.size.w; ++bounce) {
        bool first = bounce == 0u;
        numbers.dimension = 2u + 16u*bounce;
        PathHit hit;
#ifdef PATH_DISPLACEMENT
        bool found = displacedHit(eye,ray,photo.forward.w,cone,rest,hit);
#else
        bool found = closest(eye,ray,photo.forward.w,hit);
#endif
        if (first && !found) return;
        if (medium.active) {
            float3 scattering;
            float3 beer = inMedium(medium,found ? hit.distance : photo.forward.w,scattering);
            gather(sum,through * scattering * (1. - beer),glossy);
            through *= beer;
        }
        if (!found) {
            gather(sum,through * skyIncoming(ray) * skyWeight,glossy);
            break;
        }
        if (bounce == photo.size.w) break;
        SurfaceHit s = surfaceAt(hit,eye,ray,cone);
        if (first && fixedPixel) {
            output.guide = history[index].guide;
            output.glossy.w = history[index].glossy.w;
        } else if (first) {
            float depth = dot(s.position-frame.eyeTime.xyz,photo.forward.xyz);
            float4 clip = frame.vp.apply(float4(s.position,1.));
            float z = clip.z / clip.w;
            if (z < 0. || z > 1. || !(depth > 0.)) return;
            bool background = raster.w == (photo.options.w != 0u ? 0. : 1.);
            if (!background && raster.z > 0. && depth > raster.z + max(.01,.002*raster.z)) return;
            output.guide = float4(pathOct(s.n),depth,z);
            output.glossy.w = s.roughness;
        }
        gather(sum,through*s.emission,first || glossy);
        if (s.unlit) break;
        float3 previous = ray;
        float3 v = -ray;
        float offset = shadowBias(s.position);
        float3 start = s.position + s.geometric*offset;
        Strategy mixture = chooseLobe(s,v);
        if (sunReaches(frame.radiance.w,objects[s.object]))
            directSurface(sum,s,v,mixture,medium,start,through,sunDisc(s,numbers.pair(0)),first,glossy,false);
        directSurface(sum,s,v,mixture,medium,start,through,lampAt(s,numbers.one(2)),first,glossy,false);
        if (s.transmission < 1.) {
            Source sky;
            sky.d = cosineLobe(s,numbers.pair(3));
            sky.intensity = skyIncoming(sky.d);
            sky.end = photo.forward.w;
            directSurface(sum,s,v,mixture,medium,start,through,sky,first,glossy,true);
        }
        if (numbers.one(5) < s.transmission) {
            float3 tint;
            ray = crossInterface(s,previous,numbers.pair(6),numbers.one(8),medium,tint);
            through *= tint;
            if (first) glossy = true;
            skyWeight = 1.;
        } else {
            float selection = numbers.one(6);
            bool polish = selection < mixture.coat + (1. - mixture.coat) * mixture.glossy;
            ray = sampleLobe(s,v,mixture,selection,numbers.pair(7));
            Response f = response(s,v,ray,mixture);
            if (f.pdf < 1.e-9) break;
            if (first) glossy = polish;
            through *= (f.diffuse + f.glossy) / f.pdf;
            if (!polish && s.scatter.w > 0.) diffuseNeighbour(s,float3(numbers.pair(9),numbers.one(11)),through);
            skyWeight = powerShare(f.pdf,saturate(dot(s.n,ray))/PATH_PI);
        }
        float chance = survivalPath(bounce,peak(through));
        if (numbers.one(15) >= chance) break;
        through /= chance;
        eye = s.position + s.geometric * (dot(s.geometric,ray) >= 0. ? offset : -offset);
        cone += s.roughness * s.roughness;
    }
    if (!all(isfinite(sum.diffuse)) || !all(isfinite(sum.glossy))) return;
    [branch] if (photo.lights.z > 0.) {
        AirPath air = airPath(pixel,output.guide.z);
        sum.diffuse = sum.diffuse * air.left + air.light / max(1.e-9,frame.reserved[1].x);
        sum.glossy *= air.left;
    }
    float count = 1.;
    float2 last = pixel + motion;
    [branch] if (photo.size.z > 0u && all(last >= 0.) && all(last < float2(photo.size.xy))) {
        PathPixel old = history[pathIndex(uint2(last))];
        float relative = abs(old.guide.z - output.guide.z) / max(.01,output.guide.z);
        float same = dot(pathNormal(old.guide.xy),pathNormal(output.guide.xy));
        if (old.diffuse.w > 0. && relative < .025 && same > .92 && abs(old.glossy.w-output.glossy.w) < .1) {
            count = min(float(photo.size.z),old.diffuse.w) + 1.;
            sum.diffuse = lerp(old.diffuse.rgb,sum.diffuse,1. / count);
            sum.glossy = lerp(old.glossy.rgb,sum.glossy,1. / count);
        }
    }
    output.diffuse = float4(max(0.,sum.diffuse),count);
    output.glossy.rgb = max(0.,sum.glossy);
    photograph[index] = output;
}
