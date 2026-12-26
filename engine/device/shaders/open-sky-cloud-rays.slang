// The rays of clouds that last from frame to frame, and the picture that they give. See REBUILD in open-sky-cloud-march.slang.
#ifndef OPEN_SKY_CLOUD_RAYS
#define OPEN_SKY_CLOUD_RAYS
// Each place keeps one ray as it was traced and where that ray went through, instead of a mix of its neighbours. A mix in
// every frame would make clouds softer and softer while the picture moves. So they are mixed once, to be seen.
struct CloudKept {
    float4 seen; // Exposed light, and what is left of the light behind.
    float2 spot; // Where the ray went through, from the middle of its place and in places.
    float age;   // How many rays are in it. 0: nothing is known here.
    float land;  // 1 for a ray that ended at land, and knows nothing of what is behind it.
};
// 64 bits: nine for each colour and five for their common power of two, then 11, 1, 7, 7 and 6. `even`: from 0 to 1, spreads
// what rounding takes away over neighbours. A ray that is only handed on stays as it is.
uint2 cloudPack(CloudKept k,float even) {
    float3 c=clamp(k.seen.rgb,0.,6e4); float power=max(-15.,floor(log2(max(max(c.r,c.g),max(c.b,1.6e-5))))+1.);
    even=.01+.98*even;
    uint3 m=uint3(min(511.,floor(c*exp2(9.-power)+even)));
    uint3 r=uint3(clamp(floor(float3(saturate(k.seen.a)*2047.,(k.spot/3.+.5)*126.)+float3(even,.5,.5)),0.,float3(2047.,126.,126.)));
    return uint2(m.r|m.g<<9u|m.b<<18u|uint(power+15.)<<27u,r.x|uint(k.land)<<11u|r.y<<12u|r.z<<19u|uint(sqrt(saturate(k.age/32.))*63.+.5)<<26u);
}
CloudKept cloudUnpack(uint2 v) {
    CloudKept k;
    k.seen=float4(float3(v.x&511u,v.x>>9u&511u,v.x>>18u&511u)*exp2(float(v.x>>27u)-24.),(v.y&2047u)/2047.); k.land=float(v.y>>11u&1u);
    k.spot=(float2(v.y>>12u&127u,v.y>>19u&127u)/126.-.5)*3.;
    float a=(v.y>>26u)/63.; k.age=a*a*32.;
    return k;
}
// Kilometres from which on a ray ends at land where it rains. What is nearer moves too much against the clouds, and hides them
// for its rays too soon. So little rain hangs before it that its share is good enough.
static const float RAY_LAND=.25;
// The clouds at a place of the view. `land`: 1 where it shows land, which takes rays that ended there, and 0 for the sky,
// which takes the others, or the outline of a hill in the rain would have a pale border. `ends`: what share of them did.
// `size`: that of the picture of rays. `wide`: pixels of the view that one place spans.
// Rays count by their distance in pixels, or places of several pixels would show as steps, by that in places. Where a place
// is taller than wide, the two nearest rows share a pixel, or an edge would come out in pairs of pixels.
float4 cloudMix(Texture2D<uint2> rays,float2 uv,float2 size,float2 wide,float land,out float ends) {
    float2 to=uv*size; int2 base=int2(floor(to)), end=int2(size)-1;
    ends=0.; float4 sum=0; float weights=0., narrow=max(1.,min(wide.x,wide.y)); wide/=narrow;
    [unroll] for(int j=0;j<9;++j) {
        int2 n=clamp(base+int2(j%3,j/3)-1,0,end); CloudKept k=cloudUnpack(rays.Load(int3(n,0)));
        float2 off=float2(n)+.5+k.spot-to, d=off*wide; float near=wide.y>1.5 ? exp(-4.*d.x*d.x)*saturate(1.-abs(off.y)) : exp(-4.*dot(d,d)), w=(near+1e-6)*min(1.,k.age)*(k.land==land ? 1. : 1e-3);
        sum+=w*k.seen; ends+=w*k.land; weights+=w;
    }
    if(weights<=0.) return float4(0,0,0,1);
    ends/=weights; return sum/weights;
}
#endif
