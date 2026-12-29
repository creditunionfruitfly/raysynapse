// SPDX-License-Identifier: MIT
// A photograph is a still window. Raster supplies coverage, depth and
// motion, the common shadow hierarchy supplies every secondary surface.
#include "types.slang"
#include "constants.slang"
#include "path-kernel.slang"

struct PathFrame {
    Transform inverse;
    uint4 size;       // Width, height, previous sample count, maximum hits.
    uint4 options;    // Seed, parallel camera, denoise, reversed depth.
    float4 absolute;  // Scene origin in the host coordinates and medium clock.
    float4 forward;   // Camera direction, far distance.
    float4 lights;    // Sun angular radius, pixel height at unit depth (negative for parallel), has air, reserved.
};
ConstantBuffer<PathFrame> photo : register(b1);
struct PathPixel {
    float4 diffuse; // Linear radiance. Alpha counts accumulated samples at the pixel.
    float4 glossy;  // Linear radiance. Alpha is perceptual roughness.
    float4 guide;   // Octahedral normal, axial depth and depth buffer value.
};
uint pathIndex(uint2 p) { return p.x + photo.size.x * p.y; }
float2 pathOct(float3 d) {
    d /= max(1.e-9, dot(abs(d), float3(1.)));
    float2 p = d.xz;
    if (d.y < 0.) p = (1. - abs(p.yx)) * float2(p.x < 0. ? -1. : 1., p.y < 0. ? -1. : 1.);
    return p * .5 + .5;
}
float3 pathNormal(float2 p) {
    p = 2. * p - 1.;
    float3 n = float3(p.x, 1. - abs(p.x) - abs(p.y), p.y);
    float t = max(0., -n.y);
    n.x += n.x < 0. ? t : -t;
    n.z += n.z < 0. ? t : -t;
    return normalize(n);
}
