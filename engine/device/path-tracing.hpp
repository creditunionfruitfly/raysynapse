// SPDX-License-Identifier: MIT
#pragma once

#include <glm/vec3.hpp>
#include <cstdint>
#include <string>

#define RAYSYNAPSE_PATH_TRACING 1

namespace engine::gpu {

// A still is complete after as many samples as the host chooses. Hold the
// scene and camera, request one sample per draw and capture the last frame.
// An origin is added to scene coordinates before a custom medium sees them.
struct PathTracing {
    bool enabled = false;
    unsigned bounces = 8; // From 1 to 8 surface interactions, including the first.
    std::uint32_t seed = 1;
    glm::vec3 origin{0};
    std::uint64_t epoch = 0; // Advance after a change of scene, light or material.
    bool denoise = true;
    // The blended surfaces of this optional host shader enclose a medium.
    // Opaque cutouts using the same shader still draw in the raster pass.
    unsigned mediumShader = UINT32_MAX;
    bool operator==(const PathTracing&) const = default;
};

struct PathTracingState {
    bool prepared = false;  // The still programs loaded on this device.
    bool available = false; // This window can start a new photograph with these settings.
    bool drawn = false;     // This frame contains a new path sample.
    unsigned samples = 0, bounces = 0;
    std::uint64_t bytes = 0; // The photographer's buffers. Trees shared with rayShadows are counted there.
    std::string technique = "Raster";
    std::string reason;
};

} // namespace engine::gpu
