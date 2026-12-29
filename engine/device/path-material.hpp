// SPDX-License-Identifier: MIT
#pragma once

#include "path-tracing.hpp"
#include "../render/renderer.hpp"

namespace engine::gpu::detail {

inline bool pathMediumSlot(const PathTracing& path, const render::Material& m) {
    return m.shader >= 0 && unsigned(m.shader) == path.mediumShader;
}

// Nine texture views follow albedo, normal and ORM. Transmission and
// scattering cannot coexist and use the same red channel in view zero.
inline unsigned pathMaps(const render::MaterialLobes& material) {
    unsigned bits = 0;
    const auto maps = material.maps();
    static_assert(maps.size() == 10);
    for (unsigned i = 0; i < maps.size(); ++i)
        if (maps[i] >= 0)
            bits |= 1u << (i == 9 ? 0 : i);
    return bits;
}

inline bool inPhotograph(const PathTracing& path, const render::Material& m, const render::Instance& object) {
    if (object.base.a <= 0) return false;
    if (pathMediumSlot(path, m))
        return render::detail::packedBlend(object.emissive.w);
    return !render::detail::packedBlend(object.emissive.w) || (m.shader < 0 && m.lobes.transmission > 0);
}

// The TLAS may also be read by the existing shadow shader. Its inclusion
// bit must be identical with tracing on and off. The other two bits choose
// camera transport and opaque visibility to the sun and lamps, respectively.
inline std::uint8_t pathMask(bool shadow, const PathTracing* path, const render::Material& m, const render::Instance& object) {
    unsigned mask = shadow ? 1u : 0u;
    if (path && inPhotograph(*path, m, object)) {
        mask |= 2u;
        if (!pathMediumSlot(*path, m) && (m.lobes.transmission <= 0 || object.surface.y >= 1))
            mask |= 4u;
    }
    return std::uint8_t(mask);
}
} // namespace engine::gpu::detail
