// SPDX-License-Identifier: MIT
float3 skyIncoming(float3 d) {
    if (frame.reserved[0].w <= 0.) return frame.ambientExposure.xyz;
    uint width, height;
    environment.GetDimensions(width,height);
    if (width < 4u || height < 3u) return 0.;
    // Tile zero of the shared open sky and environment atlas. The solar
    // disc uses its own solid angle and shadow ray below.
    float texel = 4. / float(width);
    float2 uv = texel + pathOct(d) * (1. - 2. * texel);
    uv *= float2(.25, height > width ? 1./6. : 1./3.);
    return environment.SampleLevel(wrap,uv,0.).rgb * frame.reserved[0].w;
}
float shadowBias(float3 p) {
    return max(.0005, peak(abs(p)) * .000001);
}
struct Source {
    float3 d, intensity;
    float end;
};
Source sunDisc(SurfaceHit s, float2 u) {
    Source source = (Source)0;
    float3 axis = safeUnit(frame.direction.xyz,float3(0,1,0));
    float3 tangent = perpendicular(axis);
    float angle = 2. * PATH_PI * u.x;
    float radius = photo.lights.x * sqrt(u.y);
    source.d = normalize(axis + radius * (tangent * cos(angle) + cross(axis,tangent) * sin(angle)));
    source.end = photo.forward.w;
    source.intensity = frame.radiance.xyz;
    [branch] if (photo.lights.z > 0.) source.intensity *= airSunShare(s.position);
    return source;
}
float4 readLamp(uint offset) {
    return asfloat(uint4(lightSet[offset],lightSet[offset+1u],lightSet[offset+2u],lightSet[offset+3u]));
}
// One uniformly chosen lamp per vertex. Its probability is the reciprocal
// of the scene count, so no screen tile can remove an off-camera light.
Source lampAt(SurfaceHit s, float u) {
    Source source = (Source)0;
    bool local = frame.reserved[0].x > 0.;
    uint count = local ? lightSet[0] : 1u;
    if (count == 0u) return source;
    uint offset = 8u + 16u * min(count-1u,uint(float(count)*u));
    float4 place = frame.pointPosition, power = frame.pointIntensity;
    if (local) {
        if (frame.radiance.w > 0. && (lightLayers(objects[s.object]) & ~(lightSet[offset+15u] >> 16u)) == 0u) return source;
        place = readLamp(offset);
        power = readLamp(offset+4u);
    }
    float3 delta = place.xyz - s.position;
    float dd = dot(delta,delta);
    if (dd < .000001 || (place.w > 0. && dd >= place.w)) return source;
    source.d = delta * rsqrt(dd);
    source.end = sqrt(dd) - shadowBias(place.xyz);
    float weight = float(count) / max(power.w, dd);
    if (place.w > 0.) {
        float t = dd / place.w;
        float fade = saturate(1. - t*t);
        weight *= fade*fade;
    }
    if (local) {
        float4 cone = readLamp(offset + 8u);
        if (cone.w > -1.) {
            float3 ramp = readLamp(offset + 12u).xyz;
            float3 chord = source.d + cone.xyz;
            float spot = saturate(ramp.z > 0. ? (ramp.y-dot(chord,chord))*ramp.z : (dot(-source.d,cone.xyz)-cone.w)*ramp.x);
            weight *= spot * spot;
        }
    }
    source.intensity = power.rgb * weight;
    return source;
}
struct LightPair { float3 diffuse, glossy; };
void gather(inout LightPair result, float3 energy, bool glossy) {
    if (glossy) result.glossy += energy;
    else result.diffuse += energy;
}
float powerShare(float first, float second) {
    return first*first / max(1.e-15, first*first + second*second);
}
void directSurface(inout LightPair result, SurfaceHit s, float3 v, Strategy mixture, Medium medium, float3 start,
                   float3 throughput, Source source, bool first, bool gloss, bool sky) {
    if (!any(source.intensity > 0.) || dot(s.n,source.d) <= 0.) return;
    Response f = response(s,v,source.d,mixture);
    if (f.pdf <= 0.) return;
    if (!clearSegment(start, source.d, source.end, sky ? 2u : 4u)) return;
    float3 energy = throughput * source.intensity;
    // The camera segment has already travelled through the medium.
    // A sun or lamp has a different distance to the first boundary.
    [branch] if (!sky && medium.active && source.end > .0001) {
        PathHit boundary;
        float segment = closest(start,source.d,source.end,boundary) ? boundary.distance : source.end;
        float3 scattered;
        energy *= inMedium(medium,segment,scattered);
    }
    f.diffuse *= 1. - s.transmission;
    f.glossy *= 1. - s.transmission;
    if (!sky && s.transmission > 0.) f.glossy += s.transmission * boundaryLight(s,v,source.d);
    if (sky) {
        float pdf = dot(s.n,source.d)/PATH_PI;
        energy *= powerShare(pdf,f.pdf) / max(.0000001,pdf);
    }
    if (first) {
        result.diffuse += f.diffuse * energy;
        result.glossy += f.glossy * energy;
    } else gather(result,(f.diffuse + f.glossy) * energy, gloss);
}
