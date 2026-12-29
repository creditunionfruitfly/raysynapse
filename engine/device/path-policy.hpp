// SPDX-License-Identifier: MIT
#pragma once

#include "path-tracing.hpp"
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <algorithm>
#include <cmath>
#include <string_view>

namespace engine::gpu::detail {

// Describe an unavailable feature without changing the raster view, even
// if a saved option from another computer asks for it on an unsupported one.
struct PathSupport {
    bool browser = false, dxr11 = false, reserved = false, photometric = false;
    bool oldTrace = false, upscaling = false, jitter = false, target = false, inspecting = false;
    unsigned samples = 1;

    [[nodiscard]] PathTracingState state(const PathTracing& ask) const {
        PathTracingState result;
        result.prepared = !browser && dxr11 && reserved && photometric && !oldTrace;
        if (browser)
            result.reason = "WebGPU has no DXR 1.1. Use the Direct3D 12 player for path tracing.";
        else if (!dxr11)
            result.reason = "Path tracing needs DXR 1.1 and shader model 6.5";
        else if (!reserved)
            result.reason = "Set Quality::pathTracing before creating the pipeline";
        else if (!photometric)
            result.reason = "Path tracing needs the photometric colour pass";
        else if (oldTrace)
            result.reason = "Set Quality::tracing to raster to share the shadow trees";
        else if (samples != 1)
            result.reason = "Set antialiasing to one sample for path tracing";
        else if (upscaling)
            result.reason = "Turn off upscaling and temporal reconstruction for path tracing";
        else if (ask.enabled && jitter)
            result.reason = "Use single-frame sampling to hold the still camera steady";
        else if (target)
            result.reason = "Path tracing draws only to the window";
        else if (inspecting)
            result.reason = "Finish surface inspection before tracing";
        else if (!ask.bounces || ask.bounces > 8)
            result.reason = "Choose one to eight path bounces";
        else if (!(std::isfinite(ask.origin.x) && std::isfinite(ask.origin.y) && std::isfinite(ask.origin.z)))
            result.reason = "The medium origin must be finite";
        else {
            result.available = true;
            if (!ask.enabled)
                result.reason = "Photo mode off";
        }
        return result;
    }
};

struct PathView {
    PathTracing style;
    glm::mat4 camera{1};
    glm::uvec2 size{0};
    bool operator==(const PathView&) const = default;
};

// The next sample becomes history only after submission. An aborted draw
// leaves both the numbering of paths and the last complete buffer intact.
struct PathHistory {
    PathView previous{};
    unsigned samples = 0, write = 0;
    static constexpr unsigned maximum = 1u << 22;

    [[nodiscard]] unsigned before(const PathView& next, bool cut) const {
        return !cut && next.style.enabled && previous == next ? samples : 0;
    }
    void submitted(const PathView& next, unsigned old) {
        previous = next;
        samples = std::min(old + 1u, maximum);
        write = 1u - write;
    }
    void reset() { samples = write = 0; }
};

} // namespace engine::gpu::detail
