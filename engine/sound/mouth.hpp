#pragma once
// The shape of the mouth from the sound of a voice, 50 times a second. It hears sounds and not words, so it is not
// tied to a language. Runs beside the game, as decode.hpp does. Nothing here throws.

#include <array>
#include <cstddef>
#include <memory>
#include <span>

namespace engine::sound {
// How much the mouth has each shape, 0 to 1, together 1. The usual 15 of lip sync, in the usual order.
struct Mouth { // sil PP FF TH DD kk CH SS nn RR aa E ih oh ou
    static constexpr unsigned SHAPES = 15;
    static constexpr float STEP = .02f; // Seconds between two.
    std::array<float, SHAPES> shapes{1};
};

// Feed it sound in pieces of any size and take the shapes out. The pieces make no difference to the shapes, nor does
// the volume. All memory is taken at the start.
class MouthReader {
  public:
    explicit MouthReader(unsigned rate); // Samples a second of what push() gets, 8000 to 192000. One channel.
    ~MouthReader();
    MouthReader(MouthReader&&) noexcept;
    MouthReader& operator=(MouthReader&&) noexcept;

    // Takes samples from the front and says how many. All of them, unless shapes for 5 seconds wait for next():
    // then take those out and push the rest.
    std::size_t push(std::span<const float> samples);
    bool next(Mouth& out); // The oldest that is ready. The first belongs to time 0, the next to STEP and so on.
    void finish();         // No more sound: next() gives what is left, up to the end of the last sample.
    [[nodiscard]] float behind() const; // Seconds of sound it needs beyond a moment to know that moment.

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace engine::sound
