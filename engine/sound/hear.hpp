#pragma once
// Finds the mouth shapes of a file that was read, a part at a time. Runs beside the game like decode.hpp.

#include "core.hpp"
#include "decode.hpp"
#include "mouth.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace engine::sound {
class Hearing {
    MouthReader reader{core::RATE};
    std::vector<std::int16_t> piece;
    std::vector<float> mono;
    std::uint32_t at = 0;
    bool done = false;

  public:
    static constexpr std::uint32_t PART = core::RATE / 4;

    // Listens to the next quarter of a second and adds the steps that are clear by then. False when nothing is left.
    bool step(Track& track, std::vector<std::uint8_t>& shapes) {
        if (done)
            return false;
        const auto& pcm = track.pcm;
        const auto count = std::min(PART, pcm.frames - at);
        const std::size_t channels = pcm.channels;
        const std::int16_t* from = pcm.samples.data() + std::size_t(at) * channels;
        if (pcm.head) { // A long file. Voices use the copies below this one.
            piece.resize(std::size_t(count) * channels);
            track.piece(core::STREAMS, at, false, piece.data(), count);
            from = piece.data();
        }
        mono.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            float sum = 0;
            for (std::size_t c = 0; c < channels; ++c)
                sum += float(from[i * channels + c]);
            mono[i] = sum / (32768.f * float(channels));
        }
        reader.push(mono);
        at += count;
        if (at >= pcm.frames) {
            reader.finish();
            done = true;
            if (pcm.head)
                track.leave(core::STREAMS);
        }
        for (Mouth now; reader.next(now);)
            for (const float shape : now.shapes)
                shapes.push_back(std::uint8_t(std::lround(std::clamp(shape, 0.f, 1.f) * 255)));
        return !done;
    }
};
} // namespace engine::sound
