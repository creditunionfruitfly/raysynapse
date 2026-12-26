// What shines in a flash of lightning besides its channel on matte surfaces, as part of the light of the sky: rain and haze
// around the camera, the underside of the cloud, and for mirrors the channel. It is added behind the slow mix of that
// light, so it is there at once and leaves nothing behind.
#include "open-sky-flash.slang"
// Mirrors gpu::detail::FlashSky in engine/device/open-sky-bolt.hpp. All 0 without a flash.
struct FlashSky {
    float4 color;  // As the atlas has it. w: how much the air takes in a metre.
    float4 lit[3]; // Ends of two stretches in the cloud, in metres from the camera. w: share of the light in the cloud, what
                   // rain and haze send on of all they get, and their reach in metres.
    float4 base;   // The end of the third one, where the channel leaves the cloud. w: share of the channel.
    float4 foot;   // Where it strikes.
    float4 matte;  // What matte surfaces get of it all, as a mean and one slope for each axis.
};
float flashUnder(float3 d,float3 a,float3 b,float low,float to) {
    float deep=max(300.,.5*(a.y+b.y)-low); float2 off=d.xz*to-.5*(a.xz+b.xz); float square=deep*deep+dot(off,off);
    return deep/(square*sqrt(square));
}
// What the sky shows toward d without the channel itself. flashDome in open-sky-bolt.hpp does the same.
float flashDome(FlashSky f,float3 d) {
    float up=saturate(4.*d.y+.5), cloud=f.lit[0].w/3., far=f.lit[2].w, low=f.base.y, away;
    if(up<=0.) return 0.;
    float light=f.base.w*flashAlong(0.,d,0.,far,f.base.xyz,f.foot.xyz,1e4,away); light*=exp(-f.color.w*away);
    light+=cloud*flashAlong(0.,d,0.,far,f.lit[0].xyz,f.lit[1].xyz,1e6,away)*exp(-f.color.w*away);
    light+=cloud*flashAlong(0.,d,0.,far,f.lit[1].xyz,f.lit[2].xyz,1e6,away)*exp(-f.color.w*away);
    light+=cloud*flashAlong(0.,d,0.,far,f.lit[2].xyz,f.base.xyz,1e6,away)*exp(-f.color.w*away);
    light*=f.lit[1].w;
    if(low>0.) {
        float to=low/max(.02,d.y);
        light+=cloud/(2.*SKY_PI)*exp(-f.color.w*to)*(flashUnder(d,f.lit[0].xyz,f.lit[1].xyz,low,to)+flashUnder(d,f.lit[1].xyz,f.lit[2].xyz,low,to)
                                                    +flashUnder(d,f.lit[2].xyz,f.base.xyz,low,to));
    }
    return light*up;
}
// The channel in a mirror whose highlight has the width `a`, the square of its roughness: a line shines alike from each
// radian of it that the eye sees, and the highlight is summed over the angle along it.
float flashShine(FlashSky f,float3 d,float a) {
    float3 v=f.base.xyz-f.foot.xyz; float size=max(1.,length(v)); v/=size;
    float along=dot(f.foot.xyz,v); float3 out=f.foot.xyz-along*v; float beside=length(out)+10.;
    out/=max(1.,length(out)); float3 side=cross(out,v);
    float turn=atan2(dot(d,v),dot(d,out)), off=asin(clamp(dot(d,side),-1.,1.)), wide=4.*a*a, b2=wide+off*off, b=sqrt(b2);
    float2 end=atan(float2(along,along+size)/beside)-turn;
    float2 sum=end/(2.*b2*(b2+end*end))+atan(end/b)/(2.*b2*b);
    return f.base.w*exp(-f.color.w*beside)/(size*beside)*wide*(sum.y-sum.x)/SKY_PI;
}
// For one direction of the atlas. `rough`: 0 to 1 for the ten widths of a highlight, 2 for what falls on a matte surface.
float3 flashSky(FlashSky f,float3 d,float rough) {
    float matte=max(0.,f.matte.x+dot(f.matte.yzw,d));
    if(rough>1.) return f.color.rgb*matte;
    // A straight line in still water does not match the crooked one above it, so its shine is at least as soft as this.
    float a=rough*rough;
    return f.color.rgb*(lerp(flashDome(f,d),matte,a)+flashShine(f,d,max(.06,a)));
}
