#pragma once
// PLACEHOLDER until the trained reader arrives.
#include <array>
#include <deque>
#include <span>
#include <vector>
namespace engine::sound {
struct Mouth {
    static constexpr unsigned SHAPES = 15;
    static constexpr float STEP = .02f;
    std::array<float, SHAPES> shapes{1};
};
class MouthReader {
    unsigned size;
    std::vector<float> rest;
    std::deque<Mouth> ready;
  public:
    explicit MouthReader(unsigned rate) : size(rate / 50) {}
    void push(std::span<const float> samples);
    bool next(Mouth& out);
    void finish();
};
} // namespace engine::sound
