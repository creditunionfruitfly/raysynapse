// SPDX-License-Identifier: MIT
#include "path-material.hpp"
#include "path-policy.hpp"
#include "shaders/path-kernel.slang"
#include <glm/geometric.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace engine::gpu;
using namespace engine::gpu::detail;

void expect(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}

void controls() {
    const PathTracing on{.enabled = true};
    const PathSupport supported{.dxr11 = true, .reserved = true, .photometric = true};
    const auto ready = supported.state(on);
    expect(ready.prepared && ready.available && !ready.drawn && !ready.samples && ready.reason.empty(), "1x native photo");
    const auto off = supported.state({});
    expect(off.prepared && off.available && !off.drawn && !off.reason.empty(), "turned off");
    const auto refused = [&](PathSupport surface, PathTracing ask = {.enabled = true}) {
        const auto state = surface.state(ask);
        expect(!state.available && !state.drawn && !state.samples && state.technique == "Raster" && !state.reason.empty(),
               "an unsupported path must explain how raster was chosen");
    };
    refused({.browser = true});
    expect(!PathSupport{.browser = true}.state(on).prepared, "browser offers a raster fallback only");
    expect(PathSupport{.browser = true}.state(on).reason.starts_with("WebGPU"), "reason identifies the browser");
    for (unsigned i = 0; i < 9; ++i) {
        auto surface = supported;
        if (i == 0) surface.dxr11 = false;
        if (i == 1) surface.reserved = false;
        if (i == 2) surface.photometric = false;
        if (i == 3) surface.oldTrace = true;
        if (i == 4) surface.upscaling = true;
        if (i == 5) surface.target = true;
        if (i == 6) surface.inspecting = true;
        if (i == 7) surface.samples = 4;
        if (i == 8) surface.jitter = true;
        refused(surface);
        expect(surface.state(on).prepared == (i >= 4), "frame conflicts leave the still programs prepared");
    }
    refused(supported, {.enabled = true, .bounces = 0});
    refused(supported, {.enabled = true, .bounces = 9});
    refused(supported, {.enabled = true, .origin = {0.f, std::numeric_limits<float>::infinity(), 0.f}});
}

void history() {
    expect(!path::fixedPathPixel(0, 0) && path::fixedPathPixel(1, 0) && !path::fixedPathPixel(1, .01f),
           "only still samples reuse centre visibility before taking a subpixel path");
    const PathView still{.style = {.enabled = true}, .size = {1920, 1080}};
    PathHistory film;
    for (unsigned k = 0; k < 128; ++k) {
        const auto old = film.before(still, false);
        expect(old == k && film.write == k % 2, "the camera rests");
        expect(film.before(still, false) == k, "aborting before submission keeps history");
        film.submitted(still, old);
    }
    expect(!film.before(still, true), "cut");
    for (unsigned i = 0; i < 9; ++i) {
        auto changed = still;
        if (i == 0) ++changed.size.x;
        if (i == 1) changed.camera[3][0] += .001f;
        if (i == 2) ++changed.style.epoch;
        if (i == 3) ++changed.style.seed;
        if (i == 4) --changed.style.bounces;
        if (i == 5) changed.style.enabled = false;
        if (i == 6) changed.style.denoise = false;
        if (i == 7) changed.style.origin.z += 512;
        if (i == 8) changed.style.mediumShader = 1;
        expect(!film.before(changed, false), "changed photograph");
    }
    film.reset();
    expect(!film.before(still, false) && !film.write, "return from raster");
}

void inclusion() {
    using namespace engine::render;
    expect(pathMaps({}) == 0 && pathMaps({.transmissionMap = 3}) == 1 && pathMaps({.scatterMap = 2}) == 1,
           "transmission shares the scatter view");
    expect(pathMaps({.sheenColourMap = 7, .specularColourMap = 3, .coatNormalMap = 0}) == (2u | 32u | 256u),
           "the extended material views have the raster order");
    const PathTracing ask{.enabled = true, .mediumShader = 3};
    Material material;
    Instance item{};
    item.base.a = 1;
    const auto opaque = engine::render::detail::packLayers(1, true);
    const auto translucent = engine::render::detail::packLayers(1, true, false, false, true, true);
    item.emissive.w = opaque;
    expect(pathMask(true, nullptr, material, item) == 1 && pathMask(false, nullptr, material, item) == 0,
           "no new mask bits without path tracing");
    expect(pathMask(true, &ask, material, item) == 7 && pathMask(false, &ask, material, item) == 6,
           "the same tree serves the three kinds of rays");
    material.shader = 3;
    expect(pathMask(true, &ask, material, item) == 1, "host cutouts keep their raster pass and normal shadows");
    item.emissive.w = translucent;
    expect(pathMask(false, &ask, material, item) == 2, "a host medium transmits light");
    material.shader = -1;
    expect(pathMask(false, &ask, material, item) == 0, "unrelated overlays draw in raster");
    material.lobes.transmission = 1;
    expect(pathMask(false, &ask, material, item) == 2, "stock glass transmits light");
    item.base.a = 0;
    expect(!inPhotograph(ask, material, item), "invisible geometry");
}

void medium() {
    using namespace engine::gpu::path;
    const float ratio = 1.f / 1.5f;
    expect(cosineThrough(1, ratio) == 1 && std::abs(interfacePath(1, ratio, 1) - .04f) < .00001f,
           "dielectric reflection at normal incidence");
    expect(interfacePath(.5f, 1.5f, cosineThrough(.5f, 1.5f)) == 1, "total internal reflection");
    const float f = interfacePath(.5f, ratio, cosineThrough(.5f, ratio));
    expect(f > .04f && f < 1.f, "grazing incidence");
    const float extinction = std::log(2.f);
    expect(std::abs(beerPath(extinction, 1.5f) * beerPath(extinction, .5f) - .25f) < .000001f,
           "the two legs of a light path have independent lengths");
    expect(beerPath(extinction, 0) == 1 && beerPath(0, 1) == 1 && std::abs(beerPath(extinction, 2) - .25f) < .000001f,
           "two optical half distances transmit a quarter");
}

// Every direction in a closed Lambertian room sees another wall at the
// same radiance. Integrating cosine-weighted directions cancels the BSDF
// and PDF, leaving the albedo times the radiance from the following bounce.
// This independent scalar test shares only the random stream, roulette and
// accumulation rules with the DXR shader. It needs no graphics device.
float room(unsigned seed) {
    using namespace engine::gpu::path;
    constexpr float reflectance = .4f, emission = .6f;
    float result = 0;
    for (unsigned sampleIndex = 0; sampleIndex < 65536; ++sampleIndex) {
        float throughput = 1, value = 0;
        for (unsigned bounce = 0; bounce < 8; ++bounce) {
            value += throughput * emission;
            throughput *= reflectance;
            const float survival = survivalPath(bounce, throughput);
            const float draw = pathNumber(seed, 1537, sampleIndex, bounce * 16u + 15u);
            expect(draw > 0 && draw < 1, "open interval");
            if (draw >= survival) break;
            throughput /= survival;
        }
        result = averagePath(result, value, sampleIndex);
    }
    return result;
}

void furnace() {
    using namespace engine::gpu::path;
    const float first = room(877);
    expect(first == room(877) && first != room(878), "seed controls every path");
    expect(std::abs(1.f - first) < .004f, "closed room E / (1 - reflectance)");
    // Look straight at a unit white sphere inside an enclosure with
    // constant unit radiance. Integrate over a *uniform* sphere here,
    // independently of the cosine sampling used by the GPU. The visible
    // hemisphere, cosine and Lambert factor cancel the density 1/(4 pi).
    float worst = 0;
    for (unsigned j = 0; j < 10; ++j) {
        for (unsigned i = 0; i < 10; ++i) {
            const float x = (float(i) - 4.5f) * .25f, y = (float(j) - 4.5f) * .25f;
            const float r = x * x + y * y;
            if (r >= 1) continue;
            const glm::vec3 normal{x, y, std::sqrt(1.f - r)};
            float brightness = 0;
            for (unsigned k = 0; k < 65536; ++k) {
                const float z = 2 * pathNumber(89, j * 10u + i, k, 0) - 1;
                const float angle = 6.2831853f * pathNumber(89, j * 10u + i, k, 1);
                const float side = std::sqrt(1.f - z * z);
                const glm::vec3 light{side * std::cos(angle), side * std::sin(angle), z};
                brightness = averagePath(brightness, 4 * std::max(0.f, glm::dot(normal, light)), k);
            }
            worst = std::max(worst, std::abs(brightness - 1));
        }
    }
    expect(worst < .025f, "the white sphere matches the white enclosure");
    std::cout << "White sphere maximum absolute error " << worst << '\n';
    expect(fresnelPath(0, .04f) == 1 && fresnelPath(1, .04f) == .04f, "dielectric limits");
    expect(std::abs(dielectricPath(1.5f) - .04f) < .00001f && dielectricPath(1.f) == 0, "normal incidence");
    std::cout << "Analytic room 1, reference " << first << '\n';
}
} // namespace

int main() {
    controls();
    history();
    inclusion();
    medium();
    furnace();
}
