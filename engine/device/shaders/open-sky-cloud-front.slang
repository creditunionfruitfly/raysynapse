// The opaque picture already shows the light of the clouds. Later draws
// need only the amount of their own signal that survives in front of it.
#define FOG_PASS 1
#include "types.slang"
#include "fog.slang"
#include "open-sky.slang"
#include "open-sky-cloud-over.slang"
#include "open-sky-cloud-rays.slang"
[[vk::binding(1,0)]] ConstantBuffer<CloudOver> over : register(b1);
[[vk::binding(2,0)]] SamplerState smooth : register(s0);
[[vk::binding(11,0)]] Texture2D<uint2> clouds : register(t6);
[[vk::binding(12,0)]] Texture2D<float4> places : register(t7);
[[vk::binding(13,0)]] Texture2D<uint2> cloudsNext : register(t8);
[[vk::binding(14,0)]] Texture2D<float4> placesNext : register(t9);
[[vk::binding(30,0)]] RWStructuredBuffer<uint2> frontOut : register(u0);

// First cloud, distance from there to its mean, total opacity, rain at the eye.
// Prefer rays that went through the whole cloud. A ray stopped on the land
// behind a particle still has all that lies between it and the eye.
float4 frontBand(Texture2D<uint2> image,Texture2D<float4> spots,float2 uv,float rain,out float brightness) {
    float ends;
    float4 c=cloudMix(image,uv,over.rays.xy,over.rays.zw,0.,ends);
    float2 p=spots.SampleLevel(smooth,uv+over.spot.xy,0).xy;
    brightness=c.g+c.a*skyBehind();
    return float4(p.y,max(.01,p.x-p.y),saturate(1.-c.a),rain);
}

[numthreads(8,8,1)]
void csCloudFront(uint3 id:SV_DispatchThreadID) {
    uint2 size=uint2(over.depth.xy);
    if(any(id.xy>=size)) return;
    if(all(id.xy==0u)) {
        float2 scale=float2(size)*sky.screen.zw;
        frontOut[0]=size;
        frontOut[1]=asuint(scale);
        frontOut[2]=asuint(-.5-sky.jitter.xy*scale);
    }
    float2 uv=(float2(id.xy)+.5)/float2(size);
    float a,b;
    float4 band=frontBand(clouds,places,uv,over.spot.z,a);
    [branch] if(over.spot.w>0.) {
        float4 next=frontBand(cloudsNext,placesNext,uv,over.moved.z,b);
        float share=evenShare(a,b,over.spot.w);
        // An empty ray in either picture must not drag a cloud to infinity.
        float opacity=lerp(band.z,next.z,share);
        band.xy=lerp(band.xy,next.xy,saturate(share*next.z/max(opacity,1e-6)));
        band.zw=float2(opacity,lerp(band.w,next.w,share));
    }
    frontOut[3u+id.y*size.x+id.x]=fogPack(band);
}
