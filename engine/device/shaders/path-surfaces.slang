// SPDX-License-Identifier: MIT
// The shared TLAS and the same vertex, index, material and texture records
// that the raster and cutout shadow passes have already made resident.
struct Corner { float3 p, n; float2 uv; float4 t, c; };
struct Cut { uint first, map; float least; uint packed; };
struct PathMaterial {
    float4 coat;        // coat normal scale, roughness, dielectric specular, index of refraction
    float4 glass;       // transmission, thickness or displacement limit, attenuation distance, host shader
    float4 tint;        // attenuation colour, sheen roughness
    float4 scatter;     // RGB mean distances, scattering fraction
    float4 sheen;       // sheen colour, strand width
    float4 specular;    // dielectric specular colour, texture presence bits
};
RaytracingAccelerationStructure trees : register(t0);
StructuredBuffer<Corner> vertices : register(t1);
StructuredBuffer<uint> indices : register(t2);
StructuredBuffer<Cut> ranges : register(t3);
StructuredBuffer<Instance> objects : register(t4);
StructuredBuffer<PathMaterial> materials : register(t5);
StructuredBuffer<uint> lightSet : register(t6);
StructuredBuffer<PathPixel> history : register(t7);
Texture2D<float4> environment : register(t8);
Texture2D<float4> hostPicture0 : register(t0, space4);
Texture2D<float4> hostPicture1 : register(t1, space4);
Texture2D<float4> maps[] : register(t10);
SamplerState wrap : register(s0);
RWStructuredBuffer<PathPixel> photograph : register(u0);

#ifdef PATH_MEDIUM
#include "path-medium.slang"
#else
bool pathMedium(uint shader, float4 parameters, float3 position, float3 incident, float3 normal,
                float distance, float seconds, out float3 absorption, out float3 scatter,
                out float3 reflection, out float roughness) {
    absorption = scatter = 0.;
    reflection = 1.;
    roughness = 0.;
    return false;
}
#endif

static const float PATH_PI = 3.141592653589793;
float3 safeUnit(float3 v, float3 fallback) {
    float length2 = dot(v,v);
    return length2 < 1.e-16 ? fallback : v * rsqrt(length2);
}
float3 perpendicular(float3 n) {
    return normalize(cross(abs(n.y) < .95 ? float3(0, 1, 0) : float3(0, 0, 1), n));
}
float peak(float3 v) { return max(v.r, max(v.g, v.b)); }
float4 cornerColour(float4 colour, uint packed) {
    uint p = uint(colour.w);
    return packed != 0u ? float4(float3(p & 255u, (p >> 8) & 255u, p >> 16) / 255., 1.) : colour;
}
Corner atTriangle(Cut mesh, uint triangle, float2 uv) {
    uint first = mesh.first + 3u * triangle;
    Corner a = vertices[indices[first]], b = vertices[indices[first+1u]], c = vertices[indices[first+2u]];
    float r = 1. - uv.x - uv.y;
    Corner v;
    v.p = a.p * r + b.p * uv.x + c.p * uv.y;
    v.n = a.n * r + b.n * uv.x + c.n * uv.y;
    v.uv = a.uv * r + b.uv * uv.x + c.uv * uv.y;
    v.t = a.t * r + b.t * uv.x + c.t * uv.y;
    v.c = cornerColour(a.c,mesh.packed) * r + cornerColour(b.c,mesh.packed) * uv.x + cornerColour(c.c,mesh.packed) * uv.y;
    return v;
}
bool covers(uint rangeID, uint triangle, float2 uv) {
    Cut mesh = ranges[rangeID];
    Corner v = atTriangle(mesh, triangle, uv);
    return v.c.a * maps[NonUniformResourceIndex(mesh.map)].SampleLevel(wrap,v.uv,0.).a >= mesh.least;
}

struct PathHit {
    uint id, rangeID, triangle;
    float2 barycentric;
    float distance;
#ifdef PATH_DISPLACEMENT
    float3 normal;
#endif
};
bool closestAfter(float3 place, float3 direction, float start, float end, out PathHit hit) {
    RayDesc ray = { place, start, direction, end };
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    q.TraceRayInline(trees, 0, 2, ray);
    while (q.Proceed()) {
        if (covers(q.CandidateInstanceIndex(),q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    hit = (PathHit)0;
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return false;
    hit.id = q.CommittedInstanceID();
    hit.rangeID = q.CommittedInstanceIndex();
    hit.triangle = q.CommittedPrimitiveIndex();
    hit.barycentric = q.CommittedTriangleBarycentrics();
    hit.distance = q.CommittedRayT();
    return true;
}
bool closest(float3 place, float3 direction, float end, out PathHit hit) {
    return closestAfter(place,direction,.0001,end,hit);
}

#ifdef PATH_DISPLACEMENT
// A local displacement of a smooth boundary, bounded in world metres by
// the declared mesh padding. The ray tree keeps the rest surface shared.
// Remember its tangent plane for one ray so that a reflected or refracted
// path does not hit the same plane again on its way out of a depression.
struct RestPlane {
    float3 point;
    float3 normal;
    int slot;
};
bool displacedHit(float3 eye, float3 d, float end, float cone, inout RestPlane rest, out PathHit hit) {
    RestPlane last = rest;
    rest = (RestPlane)0;
    rest.slot = -1;
    if (!closest(eye,d,end,hit)) return false;
    PathMaterial material = materials[hit.id];
    if (material.glass.w < 0.) return true;
    float3 at = eye + d * hit.distance;
    if (int(material.glass.w) == last.slot && abs(dot(at-last.point,last.normal)) < .005) {
        float start = hit.distance + .0005;
        if (start >= end || !closestAfter(eye,d,start,end,hit)) return false;
        material = materials[hit.id];
        if (material.glass.w < 0.) return true;
        at = eye + d * hit.distance;
    }
    Instance object = objects[hit.id];
    Cut mesh = ranges[hit.rangeID];
    Corner v = atTriangle(mesh,hit.triangle,hit.barycentric);
    float3 plane = safeUnit(object.normal.apply(float4(v.n,0.)).xyz, -d);
    float incidence = dot(plane,d);
    // Limit the search near a silhouette. A displacement cannot introduce
    // new geometry outside the original projected extents of a mesh.
    float inverse = (incidence < 0. ? -1. : 1.) / max(.04,abs(incidence));
    float limit = material.glass.y;
    uint slot = uint(material.glass.w);
    float3 origin = eye + photo.absolute.xyz;
    float3 base = at;
    [loop] for (uint i = 0u; i < 2u && limit > 0.; ++i) {
        float3 shift = pathOffset(slot,object.normal.w,base+photo.absolute.xyz,origin,photo.absolute.w);
        if (dot(shift,shift) < 1.e-10) break;
        float step = clamp(dot(shift,plane),-limit,limit) * inverse;
        float3 tangent = d * step - shift;
        base = at + tangent - dot(tangent,plane) * plane;
    }
    float pixel = photo.lights.y < 0. ? -photo.lights.y : photo.lights.y * hit.distance;
    float footprint = pixel + cone * hit.distance;
    float3 normal;
    float3 offset = pathDisplacement(slot,object.normal.w,base+photo.absolute.xyz,origin,photo.absolute.w,footprint,normal);
    float moved = hit.distance + clamp(dot(offset,plane),-limit,limit) * inverse;
    if (moved > .0001 && moved < end) {
        // An object in front of a displaced surface still owns the pixel.
        if (moved > hit.distance + .0005) {
            PathHit closer;
            if (closestAfter(eye,d,hit.distance+.0005,moved,closer)) {
                hit = closer;
                return true;
            }
        }
        hit.distance = moved;
    }
    if (abs(dot(normal,d)) > .0001) hit.normal = safeUnit(normal,plane);
    rest.point = at;
    rest.normal = plane;
    rest.slot = int(slot);
    return true;
}
#endif

bool clearSegment(float3 place, float3 direction, float end, uint mask) {
    if (end <= .0001) return true;
    RayDesc ray = { place, .0001, direction, end };
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(trees, 0, mask, ray);
    while (q.Proceed()) {
        if (covers(q.CandidateInstanceIndex(),q.CandidatePrimitiveIndex(),q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    return q.CommittedStatus() != COMMITTED_TRIANGLE_HIT;
}

struct SurfaceHit {
    float3 position, n, t, b, geometric, colour, emission, specular;
    float roughness, metal, transmission, ior, coat, coatAlpha, strand;
    float2 slope;
    float4 scatter;
    bool unlit, entering, liquid;
    uint object;
    float3 coatN;
    float sheenRoughness;
    float3 reflection, sheen;
};
float4 lobeMap(uint offset, uint view, float2 uv, float lod) {
    return maps[NonUniformResourceIndex(offset+3u+view)].SampleLevel(wrap,uv,lod);
}
SurfaceHit surfaceAt(PathHit h, float3 eye, float3 d, float cone) {
    Cut mesh = ranges[h.rangeID];
    Instance obj = objects[h.id];
    PathMaterial stock = materials[h.id];
    Corner v = atTriangle(mesh,h.triangle,h.barycentric);
    SurfaceHit s = (SurfaceHit)0;
    s.object = h.id;
    s.position = eye + h.distance * d;
    float3 normal = safeUnit(obj.normal.apply(float4(v.n,0.)).xyz, -d);
    s.entering = dot(d, normal) < 0.;
#ifdef PATH_DISPLACEMENT
    if (dot(h.normal,h.normal) > .5 && (dot(d,h.normal) < 0.) == s.entering) normal = h.normal;
#endif
    s.geometric = s.entering ? normal : -normal;
    float3 axis = obj.world.apply(float4(v.t.xyz,0.)).xyz;
    float3 tangent = safeUnit(axis - dot(axis,normal) * normal, perpendicular(normal));
    float3 bitangent = cross(normal,tangent) * (v.t.w < 0. ? -1. : 1.);
    float lod = log2(1. + cone * h.distance);
    uint offset = mesh.map;
    float4 paint = maps[NonUniformResourceIndex(offset)].SampleLevel(wrap,v.uv,lod);
    float4 orm = maps[NonUniformResourceIndex(offset+2u)].SampleLevel(wrap,v.uv,lod);
    s.n = s.geometric;
    if (obj.surface.z > 0.) {
        float3 bump = maps[NonUniformResourceIndex(offset+1u)].SampleLevel(wrap,v.uv,lod).xyz * 2. - 1.;
        float3 mapped = safeUnit(normal * bump.z + (tangent * bump.x + bitangent * bump.y) * obj.surface.z,normal);
        s.n = s.entering ? mapped : -mapped;
        if (dot(s.n,d) >= -.0001) s.n = s.geometric;
    }
    float2 brush = obj.detail.xy;
    float coat = saturate(obj.detail.z);
    s.coatN = s.geometric;
    uint mask = uint(stock.specular.w);
    [branch] if (mask != 0u) {
        if ((mask & 1u) != 0u) {
            float through = lobeMap(offset,0u,v.uv,lod).r;
            stock.glass.x *= through;
            stock.scatter.w *= through;
        }
        if ((mask & 2u) != 0u) stock.sheen.rgb *= lobeMap(offset,1u,v.uv,lod).rgb;
        if ((mask & 4u) != 0u) stock.tint.w *= lobeMap(offset,2u,v.uv,lod).a;
        if ((mask & 8u) != 0u) {
            float3 direction = lobeMap(offset,3u,v.uv,lod).rgb;
            float2 turn = direction.xy * 2. - 1.;
            turn = dot(turn,turn) > 1.e-8 ? normalize(turn) : float2(1.,0.);
            brush = stock.sheen.w > 0.
                ? float2(brush.y*turn.x + brush.x*turn.y,brush.y*turn.y - brush.x*turn.x)
                : float2(brush.x*turn.x - brush.y*turn.y,brush.x*turn.y + brush.y*turn.x) * direction.z;
        }
        if ((mask & 16u) != 0u) stock.coat.z *= lobeMap(offset,4u,v.uv,lod).a;
        if ((mask & 32u) != 0u) stock.specular.rgb *= lobeMap(offset,5u,v.uv,lod).rgb;
        if ((mask & 64u) != 0u) coat *= lobeMap(offset,6u,v.uv,lod).r;
        if ((mask & 128u) != 0u) stock.coat.y *= lobeMap(offset,7u,v.uv,lod).g;
        if ((mask & 256u) != 0u) {
            float3 bump = lobeMap(offset,8u,v.uv,lod).rgb * 2. - 1.;
            float3 mapped = safeUnit(normal * bump.z + (tangent * bump.x + bitangent * bump.y) * stock.coat.x,normal);
            s.coatN = s.entering ? mapped : -mapped;
            if (dot(s.coatN,d) >= -.0001) s.coatN = s.geometric;
        }
    }
    float3 comb = dot(brush,brush) > 1.e-8 ? brush.x * tangent + brush.y * bitangent : tangent;
    s.t = safeUnit(comb - dot(comb,s.n) * s.n, perpendicular(s.n));
    s.b = cross(s.n,s.t);
    s.unlit = obj.detail.w > 0.;
    s.colour = saturate(paint.rgb * obj.base.rgb * v.c.rgb);
    s.emission = max(0., obj.emissive.rgb * orm.a) + (s.unlit ? s.colour : 0.);
    s.metal = saturate(obj.surface.y * orm.b);
    s.roughness = saturate(obj.surface.x * orm.g);
    s.coat = coat;
    float width = stock.coat.y < 0. ? s.roughness : stock.coat.y;
    s.coatAlpha = max(.0025,width * width);
    s.ior = stock.coat.w;
    s.specular = saturate(stock.specular.xyz * stock.coat.z * dielectricPath(s.ior));
    s.transmission = stock.glass.x * (1. - s.metal);
    s.scatter = stock.scatter;
    s.strand = stock.sheen.w;
    s.sheenRoughness = saturate(stock.tint.w);
    s.sheen = stock.sheen.rgb;
    s.reflection = 1.;
    if (stock.glass.w >= 0.) {
        float3 absorption, scatter;
        float roughness;
        s.liquid = pathMedium(uint(max(0.,stock.glass.w)),obj.normal.w,s.position+photo.absolute.xyz,
                              d,s.geometric,0.,photo.absolute.w,absorption,scatter,s.reflection,roughness);
        if (s.liquid) {
            s.roughness = saturate(roughness);
            s.transmission = 1.;
            s.ior = stock.coat.w;
        }
    }
    float alpha = max(.0025, s.roughness * s.roughness);
    float grain = s.strand > 0. ? .9 : saturate(length(brush));
    if (s.strand > 0.) {
        // Mapped strand direction sets the first highlight. Tint the
        // grazing reflection by the pigment as on the raster fibre.
        s.sheen += (1. - s.sheen) * sqrt(s.colour) * saturate(s.strand);
        s.sheenRoughness = s.roughness;
    }
    // The strand follows V. A broad slope across it gives a narrow long highlight.
    s.slope = float2(lerp(alpha, 1., grain * grain), alpha);
    return s;
}
