#pragma once
// The names of camera programs with Direct3D 12. A variant is a program of its own there, so that no game pays for what it does
// not use. A browser has one program and leaves code out with constants.
#include <array>
#include <string>
#include <string_view>

namespace engine::gpu::detail {
struct CameraVariant {
    std::string_view air;   // "sky-" for the open sky, "weather-" for weather as well, or nothing.
    bool rays = false;      // Reads ray-traced shadows.
    std::string_view light; // "grid-", "baked-", "plain-" or nothing.

    // `pass`: the ordinary program. `bare`: the one for frames where only the sun casts a shadow, which some cameras have.
    // The build lays its variants over each other in this order. tools/staging.test.mjs reads the line with `parts` and asks
    // the build for every combination.
    [[nodiscard]] std::string name(std::string_view pass, bool bare = false) const {
        const std::array<std::string_view, 5> parts{air, bare ? "bare-" : "", rays ? "rays-" : "", light, pass};
        std::string all;
        for (const auto part : parts)
            all += part;
        return all;
    }
};
} // namespace engine::gpu::detail
