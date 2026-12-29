// SPDX-License-Identifier: MIT
// Reflection from a rough dielectric or metal, an independent clear coat,
// and woven or brushed surfaces. All evaluations include the receiver cosine.
struct Response {
    float3 diffuse, glossy;
    float pdf;
};
struct Strategy {
    float coat, glossy;
};
float3 fromFrame(SurfaceHit s, float3 v) { return s.t*v.x + s.b*v.y + s.n*v.z; }
float3 toFrame(SurfaceHit s, float3 v) { return float3(dot(s.t,v),dot(s.b,v),dot(s.n,v)); }
float3 cosineLobe(SurfaceHit s, float2 u) {
    float theta = 2. * PATH_PI * u.x;
    return fromFrame(s, float3(sqrt(u.y) * float2(cos(theta), sin(theta)), sqrt(1. - u.y)));
}
float3 microfacet(SurfaceHit s, float2 slope, float2 u) {
    float theta = 2. * PATH_PI * u.x;
    float radius = sqrt(u.y / (1. - u.y));
    float2 disk = slope * radius * float2(cos(theta),sin(theta));
    return fromFrame(s,normalize(float3(disk,1.)));
}
float ndfPath(float3 h, float2 slope) {
    float2 xy = h.xy / slope;
    float square = dot(xy,xy) + h.z * h.z;
    return rcp(PATH_PI * slope.x * slope.y * square * square);
}
float smithPath(float3 v, float2 slope) {
    float2 xy = v.xy * slope;
    return 2. * v.z / max(.000001,v.z + sqrt(v.z*v.z + dot(xy,xy)));
}
float3 specularAt(SurfaceHit s, float cosine) {
    if (s.metal == 0. && !any(s.specular > 0.)) return 0.;
    float3 reflectance = lerp(s.specular, s.colour, s.metal);
    return lerp(reflectance, 1., fifthPath(1. - saturate(cosine)));
}
Strategy chooseLobe(SurfaceHit s, float3 v) {
    Strategy mixture;
    float nV = saturate(dot(s.n,v));
    mixture.coat = s.coat * clamp(fresnelPath(nV,.04), .1, .8);
    float specular = peak(specularAt(s,nV));
    mixture.glossy = specular > 0. ? lerp(clamp(specular, .1, .9), 1., s.metal) : 0.;
    return mixture;
}
SurfaceHit coatFrame(SurfaceHit s) {
    s.n = s.coatN;
    s.t = safeUnit(s.t - dot(s.t,s.n)*s.n,perpendicular(s.n));
    s.b = cross(s.n,s.t);
    return s;
}
float3 sampleLobe(SurfaceHit s, float3 v, Strategy mixture, float choice, float2 point) {
    if (choice < mixture.coat)
        return reflect(-v, microfacet(coatFrame(s), float2(s.coatAlpha), point));
    if ((choice-mixture.coat) / (1.-mixture.coat) < mixture.glossy)
        return reflect(-v, microfacet(s, s.slope, point));
    return cosineLobe(s,point);
}
Response response(SurfaceHit s, float3 eye, float3 incident, Strategy mixture) {
    Response f = (Response)0;
    float3 v = toFrame(s,eye), l = toFrame(s,incident);
    if (v.z <= 0. || l.z <= 0. || dot(incident,s.geometric) <= 0.) return f;
    float3 h = normalize(v+l);
    float vH = max(.000001, dot(v,h));
    float3 fresnel = specularAt(s,vH);
    float d = ndfPath(h,s.slope);
    float visibility = smithPath(v,s.slope) * smithPath(l,s.slope);
    float jacobian = h.z / (4. * vH);
    float cosinePdf = l.z / PATH_PI;
    f.pdf = lerp(cosinePdf, d * jacobian, mixture.glossy);
    f.diffuse = s.colour * (1.-s.metal) * (1.-fresnel) * cosinePdf;
    f.glossy = fresnel * d * visibility / (4. * v.z);
    [branch] if (s.coat > 0.) {
        float2 alpha = float2(s.coatAlpha);
        SurfaceHit layer = coatFrame(s);
        float3 topV = toFrame(layer,eye), topL = toFrame(layer,incident);
        float3 topH = normalize(topV+topL);
        float energy = s.coat * fresnelPath(vH,.04);
        float distribution = topH.z > 0. ? ndfPath(topH,alpha) : 0.;
        float reflection = topV.z > 0. && topL.z > 0.
            ? distribution * smithPath(topV,alpha) * smithPath(topL,alpha) / (4. * topV.z) : 0.;
        f.diffuse *= 1. - energy;
        f.glossy = f.glossy * (1.-energy) + energy * reflection;
        f.pdf = lerp(f.pdf, distribution * topH.z / (4. * vH), mixture.coat);
    }
    if (any(s.sheen > 0.)) {
        float3 rim = s.sheen * pow(saturate(1. - vH), lerp(7.,2.,s.sheenRoughness));
        f.diffuse *= 1. - rim;
        f.glossy += rim * cosinePdf;
    }
    return f;
}

// A medium boundary is sampled once. One Fresnel choice accounts for
// reflection and transmission. Neither branch multiplies by it again.
float fresnelInterface(float cosI, float ratio, out float cosT) {
    cosT = cosineThrough(cosI,ratio);
    return interfacePath(cosI,ratio,cosT);
}
// The sun and local lamps are sampled explicitly. Their highlights must
// also reach transparent surfaces, even with no diffuse reflection.
float3 boundaryLight(SurfaceHit s, float3 eye, float3 incident) {
    float3 v = toFrame(s,eye), l = toFrame(s,incident);
    if (v.z <= 0. || l.z <= 0. || dot(incident,s.geometric) <= 0.) return 0.;
    float3 h = normalize(v+l);
    float cosT;
    float reflection = fresnelInterface(saturate(dot(v,h)),s.entering ? 1. / s.ior : s.ior,cosT);
    float mask = smithPath(v,s.slope) * smithPath(l,s.slope);
    return s.reflection * reflection * ndfPath(h,s.slope) * mask / (4. * v.z);
}
struct Medium {
    bool active, custom;
    uint object;
    float3 at, incident, normal;
};
float3 inMedium(Medium m, float distance, out float3 scatter) {
    PathMaterial material = materials[m.object];
    float3 absorption = 0.;
    scatter = 0.;
    if (m.custom) {
        float3 tint;
        float width;
        pathMedium(uint(max(0.,material.glass.w)),objects[m.object].normal.w,m.at+photo.absolute.xyz,
                   m.incident,m.normal,distance,photo.absolute.w,absorption,scatter,tint,width);
    } else {
        absorption = -log(max(1.e-6,material.tint.rgb)) / max(.00001, material.glass.z);
    }
    return float3(beerPath(absorption.r,distance),beerPath(absorption.g,distance),beerPath(absorption.b,distance));
}
float3 crossInterface(SurfaceHit s, float3 d, float2 u, float pick, inout Medium medium, out float3 tint) {
    float eta = s.entering ? 1. / s.ior : s.ior;
    float3 h = microfacet(s,s.slope,u);
    if (dot(h,d) >= 0.) h = s.n;
    float cosI = saturate(dot(-d,h)), cosT;
    float reflection = fresnelInterface(cosI,eta,cosT);
    if (pick < reflection) {
        tint = s.reflection;
        float3 ray = reflect(d,h);
        return dot(ray,s.geometric) > 0. ? ray : reflect(d,s.geometric);
    }
    bool thin = !s.liquid && materials[s.object].glass.y <= 0.;
    tint = s.liquid || !s.entering ? float3(1.) : s.colour;
    if (thin) return d;
    medium.active = s.entering;
    medium.custom = s.liquid;
    medium.at = s.position;
    medium.normal = s.geometric;
    medium.incident = d;
    medium.object = s.object;
    // Radiance transport has a squared-index factor. It cancels when
    // passing from the enclosure back to the surrounding material.
    if (!s.liquid) tint *= eta * eta;
    return safeUnit(eta * d + (eta * cosI - cosT) * h, d);
}

// A short walk to another point on the same surface. A mixture of three
// exponential distances lets each colour spread by its own radius.
void diffuseNeighbour(inout SurfaceHit s, float3 u, inout float3 weight) {
    if (u.x >= s.scatter.w) return;
    float3 d = max(.000001, s.scatter.xyz);
    uint channel = min(2u,uint(3. * u.x / s.scatter.w));
    float r = -log(u.y) * d[channel];
    float3 pdf = exp(-r / d) / d;
    float theta = 2. * PATH_PI * u.z;
    float3 point = s.position + r * (cos(theta)*s.t + sin(theta)*s.b);
    float step = max(r,.001);
    PathHit h;
    if (!closest(point + s.geometric * step, -s.geometric, 2. * step, h) || h.id != s.object) return;
    s.position = point + s.geometric * (step - h.distance);
    weight *= pdf / max(1.e-8,dot(pdf,float3(1./3.)));
}
