// SPDX-License-Identifier: MIT
#include "path-input.slang"
StructuredBuffer<PathPixel> photograph : register(t0);

[shader("vertex")]
float4 vsPhotograph(uint vertex : SV_VertexID) : SV_Position {
    return float4(vertex == 1 ? 3. : -1., vertex == 2 ? 3. : -1., 0., 1.);
}

struct Photograph {
    float4 light : SV_Target0;
    float depth : SV_Depth;
};

// Avoid carrying light across silhouettes. Diffuse colour can borrow a
// wider footprint than a glossy reflection. Both approach the unfiltered
// sample mean with time, even on a surface of constant depth and normal.
[shader("pixel")]
Photograph psPhotograph(float4 position : SV_Position) {
    int2 p = int2(position.xy);
    PathPixel center = photograph[pathIndex(uint2(p))];
    if (center.diffuse.w <= 0.) discard;
    float3 matte = center.diffuse.rgb, shine = center.glossy.rgb;
    [branch] if (photo.options.z != 0u && center.diffuse.w < 512.) {
        float3 n = pathNormal(center.guide.xy);
        float2 sums = 1.;
        float rough = center.glossy.w;
        [loop] for (int y = -2; y <= 2; ++y) [loop] for (int x = -2; x <= 2; ++x) {
            int2 q = p + int2(x,y);
            if ((x == 0 && y == 0) || any(q < 0) || any(q >= int2(photo.size.xy))) continue;
            PathPixel other = photograph[pathIndex(uint2(q))];
            if (other.diffuse.w <= 0.) continue;
            float relative = abs(center.guide.z - other.guide.z) / max(.01, center.guide.z);
            float same = max(0., dot(n, pathNormal(other.guide.xy)));
            float radius2 = float(x * x + y * y);
            float weight = exp2(-.5 * radius2 - 100. * relative) * pow(same, 32.);
            float specular = weight * exp2(-radius2 / max(.08, 2. * rough) - 12. * abs(rough - other.glossy.w));
            matte += weight * other.diffuse.rgb;
            shine += specular * other.glossy.rgb;
            sums += float2(weight, specular);
        }
        float strength = saturate(4. * rsqrt(center.diffuse.w) - .18);
        matte = lerp(center.diffuse.rgb, matte / sums.x, strength);
        shine = lerp(center.glossy.rgb, shine / sums.y, strength);
    }
    Photograph result;
    result.light = float4(clamp((matte + shine) * frame.reserved[1].x * frame.reserved[1].w, 0., 65000.), 1.);
    result.depth = center.guide.w;
    return result;
}
