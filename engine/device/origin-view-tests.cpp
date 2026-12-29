// A CPU-only recording of both views of the sky and the air, plus a plane,
// projection probes and lamp. There is no device or window here.
#include "../render/origin.hpp"
#include "pipeline.hpp"
#include "sky-work.hpp"

#include <iostream>

namespace {
using namespace engine;
using glm::vec3;
void expect(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void picture() {
    const vec3 by{-4096, 8, 2048};
    gpu::Effects effects;
    effects.center = {3, 4, 5};
    effects.probes.lower = {-2, 1, -3, .5f};
    effects.probes.upper = {2, 4, 3, .2f};
    effects.probes.center = {0, 2, 0, 1};
    effects.cutaways[0].radius = 1;
    effects.fog.volumeCount = 1;
    effects.fog.volumes[0].center = {6, 0, -1};
    effects.fog.layerExtinction = .02f;
    effects.weather.carried = true;
    effects.weather.fog = .04f;
    auto& sky = effects.openSky;
    sky.tier = render::SkyTier::medium;
    sky.clouds.cover = .4f;
    sky.clouds.storms[0] = {.x = 80, .z = 30, .radius = 4000};
    sky.highClouds.trails[0] = {{100, -20}, {3000, 40}};
    gpu::Lighting light;
    light.pointIntensity = {1, 2, 3};
    light.pointPosition = {4, -1, 30};
    gpu::ReflectionPlane plane;
    const vec3 image = gpu::detail::mirrorTransform(plane) * glm::vec4(light.pointPosition, 1);
    render::Perspective camera{{4096, 112, -2048}, {0, 0, -1}, .8f, 1.f, .1f, 1000.f};
    constexpr glm::uvec2 size{640, 360};
    gpu::detail::FogMemory fog{true, size, gpu::detail::fogBasis(camera), effects.fog, 1};
    gpu::detail::SkyWork work;
    work.track = gpu::detail::SkyTrack(2);
    work.clouds = gpu::detail::CloudWork(2);
    const auto record = [&](unsigned view) {
        work.plan(view, sky, camera, {.size = size, .ready = true});
    };
    record(0);
    record(1);
    shiftOrigin(by, work, camera, effects, light, plane, fog);
    for (unsigned view = 0; view < 2; ++view) {
        record(view);
        const auto& frame = work.now.frame;
        expect(frame.previousEye == glm::vec4(camera.eye, 1), "Each view remembers its relocated eye");
        expect(frame.eye.w == .112f, "An origin change does not change the altitude above sea level");
    }
    expect(gpu::detail::fogCut(fog, false, size, gpu::detail::fogBasis(camera), effects.fog, 1) == gpu::detail::fogKept,
           "A shifted fog grid preserves its temporal history");
    expect(effects.center == vec3(3, 4, 5) + by && effects.seaLevel == by.y &&
               effects.fog.volumes[0].center == vec3(6, 0, -1) + by && effects.fog.layerHeight == by.y &&
               effects.weather.fogTop == by.y && effects.weather.drift == glm::dvec2(by.x, by.z) &&
               effects.cutaways[0].position == by && vec3(effects.probes.center) == vec3(0, 2, 0) + by &&
               effects.probes.lower.w == .5f && effects.probes.upper.w == .2f,
           "Only world coordinates move");
    expect(sky.clouds.storms[0].x - sky.driftX == 80 && sky.clouds.storms[0].z - sky.driftZ == 30 &&
               sky.highClouds.trails[0].from == glm::vec2(100 + by.x, -20 + by.z),
           "Clouds, storm cells and trails remain in the same air");
    expect(vec3(gpu::detail::mirrorTransform(plane) * glm::vec4(light.pointPosition, 1)) == image + by,
           "The plane reflects the same lamp in the same place");
}
} // namespace

int main() {
    try {
        picture();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
