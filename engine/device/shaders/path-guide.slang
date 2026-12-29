// SPDX-License-Identifier: MIT
#include "path-input.slang"
Texture2D<float> depthImage : register(t0);
Texture2D<float4> motionImage : register(t1);
RWStructuredBuffer<PathPixel> work : register(u0);

// Surface textures use a separate descriptor heap. Save the raster guide
// in place first, then replace it with normal and depth at the first hit.
[shader("compute")][numthreads(8,8,1)]
void csGuide(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= photo.size.xy)) return;
    int3 texel = int3(id.xy, 0);
    PathPixel sample = (PathPixel)0;
    float4 motion = motionImage.Load(texel);
    sample.guide = float4(motion.xy, motion.w, depthImage.Load(texel));
    work[pathIndex(id.xy)] = sample;
}
