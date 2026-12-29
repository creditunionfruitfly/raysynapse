// SPDX-License-Identifier: MIT
// The scalar kernel runs unchanged in the CPU reference and in Slang.
// A path dimension is independent of the order in which pixels execute.
#ifdef __cplusplus
#pragma once
#include <cmath>
#include <cstdint>
namespace engine::gpu::path {
using std::exp;
using std::sqrt;
using uint = std::uint32_t;
#endif
uint mixPath(uint bits) {
    // Same two integer avalanches used by the renderer's inline queries.
    bits = (bits ^ (bits >> 16)) * 0x7feb352du;
    bits = (bits ^ (bits >> 15)) * 0x846ca68bu;
    return bits ^ (bits >> 16);
}
float pathNumber(uint seed, uint pixel, uint sampleIndex, uint dimension) {
    uint key = mixPath(pixel + 0x9e3779b9u * seed);
    uint at = mixPath(key ^ mixPath(sampleIndex + 0x517cc1b7u));
    return (float(mixPath(at + 0x9e3779b9u * dimension) >> 9) + .5f) / 8388608.f;
}
float fifthPath(float x) {
    float square = x * x;
    return square * square * x;
}
float dielectricPath(float ior) {
    float relative = (ior - 1.f) / (ior + 1.f);
    return relative * relative;
}
float fresnelPath(float cosine, float normalReflectance) {
    return normalReflectance + (1.f - normalReflectance) * fifthPath(1.f - cosine);
}
float cosineThrough(float cosI, float ratio) {
    float square = 1.f - ratio * ratio * (1.f - cosI * cosI);
    return square <= 0.f ? 0.f : sqrt(square);
}
float interfacePath(float cosI, float ratio, float cosT) {
    if (cosT <= 0.f) return 1.f;
    float s = (ratio * cosI - cosT) / (ratio * cosI + cosT);
    float p = (cosI - ratio * cosT) / (cosI + ratio * cosT);
    return .5f * (s*s + p*p);
}
float beerPath(float absorption, float distance) {
    return absorption <= 0.f ? 1.f : exp(-absorption * distance);
}
bool fixedPathPixel(uint count, float motionSquared) {
    return count != 0u && motionSquared < 1.f / 65536.f;
}
float survivalPath(uint bounce, float weight) {
    if (weight <= 0.f) return 0.f;
    if (bounce < 2u) return 1.f;
    return weight > .95f ? .95f : (weight < .05f ? .05f : weight);
}
float averagePath(float before, float incoming, uint count) {
    return before + (incoming - before) / float(count + 1u);
}
#ifdef __cplusplus
} // namespace engine::gpu::path
#endif
