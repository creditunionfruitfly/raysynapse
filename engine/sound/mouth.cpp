// Three parts: the sound at 16 kHz, how loud 28 bands of it are 100 times a second, and a small network that knows
// from those what the mouth does. tools/mouth makes the numbers of the network. listen.py and net.py there do the same as
// this file, step by step.
#include "mouth.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

namespace engine::sound {
namespace {
#include "mouth-weights.inc"

constexpr unsigned RATE = 16000, HOP = 160, WINDOW = 400, SIZE = 512;
constexpr unsigned HEARD = BANDS + 2; // Numbers the network gets for each 10 ms.
constexpr float NOTHING = 1e-12f;     // Power of a band that counts as silence. Below the hiss of 16 bits.
constexpr double PI = std::numbers::pi;

// Any rate to 16 kHz. The bands end at 7.2 kHz, so the filter may take from 7.3 to 8.7 kHz to close.
class Resampler {
    static constexpr unsigned PHASES = 64;
    std::uint64_t rate, in = 0, out = 0;
    unsigned half, taps, at = 0;
    std::vector<float> kernel; // One for each of 64 places between two samples, and one more to blend with.
    std::vector<float> past;   // The last samples, twice in a row, so that they are always there in one piece.

  public:
    explicit Resampler(unsigned r) : rate(r) {
        const double cut = .5 * std::min(r, RATE) / r; // Cycles in a sample.
        half = (unsigned(std::ceil(9 / cut)) + 1) & ~1u, taps = 2 * half; // Four at a time below.
        kernel.resize(std::size_t(PHASES + 1) * taps), past.resize(std::size_t(2) * taps);
        for (unsigned p = 0; p <= PHASES; ++p) {
            auto* k = kernel.data() + std::size_t(p) * taps;
            double sum = 0;
            for (unsigned t = 0; t < taps; ++t) {
                const double x = double(t) - double(half - 1) - double(p) / PHASES, turn = 2 * PI * cut * x;
                const double window = std::abs(x) < half ? .5 + .5 * std::cos(PI * x / half) : 0;
                const double value = (std::abs(x) < 1e-9 ? 1 : std::sin(turn) / turn) * window;
                k[t] = float(value), sum += value;
            }
            for (unsigned t = 0; t < taps; ++t)
                k[t] = float(double(k[t]) / sum);
        }
    }
    [[nodiscard]] double behind() const { return double(half) / double(rate); }
    template <class Give>
    void push(float x, Give&& give) {
        past[at] = past[at + taps] = x;
        at = at + 1 == taps ? 0 : at + 1;
        ++in;
        // Number `out` is at out * rate / RATE of the input, and ready as soon as `half` samples after that are there.
        for (; out * rate / RATE + half < in; ++out) {
            const float phase = float(out * rate % RATE) * (float(PHASES) / RATE);
            const auto p = std::min(unsigned(phase), PHASES - 1);
            const float blend = phase - float(p);
            const float *k = kernel.data() + std::size_t(p) * taps, *more = k + taps, *from = past.data() + at;
            float sums[4]{};
            if (blend == 0) // As always from 48 or 96 kHz.
                for (unsigned t = 0; t < taps; t += 4)
                    for (unsigned l = 0; l < 4; ++l)
                        sums[l] += from[t + l] * k[t + l];
            else
                for (unsigned t = 0; t < taps; t += 4)
                    for (unsigned l = 0; l < 4; ++l)
                        sums[l] += from[t + l] * (k[t + l] + (more[t + l] - k[t + l]) * blend);
            give((sums[0] + sums[1]) + (sums[2] + sums[3]));
        }
    }
};

// How loud the bands are in 25 ms of sound, beside the loudest that the voice was lately.
class Ear {
    static constexpr unsigned HALF = SIZE / 2;
    std::array<float, WINDOW> window;
    std::array<float, HALF> turnReal, turnImag; // Of SIZE steps for a full turn.
    std::array<float, HALF + 1> rising;         // How far a bin is from the corner below it to the one above it.
    std::array<std::uint16_t, BANDS + 2> edges; // The first bin at or above each corner of the triangles.
    std::array<float, BANDS> even;              // Makes the sum of each triangle 1.
    std::array<std::uint8_t, HALF> swap;        // Where a number starts in the transform.
    float top = 0, low = 0;
    bool started = false;

  public:
    Ear() {
        double power = 0;
        for (unsigned i = 0; i < WINDOW; ++i) {
            const double w = .5 - .5 * std::cos(2 * PI * i / WINDOW);
            window[i] = float(w), power += w * w;
        }
        for (auto& w : window)
            w = float(w / std::sqrt(power));
        for (unsigned i = 0; i < HALF; ++i) {
            turnReal[i] = float(std::cos(2 * PI * i / SIZE)), turnImag[i] = float(-std::sin(2 * PI * i / SIZE));
            unsigned back = 0;
            for (unsigned b = 0; b < 8; ++b)
                back |= (i >> b & 1) << (7 - b);
            swap[i] = std::uint8_t(back);
        }
        // Triangles, evenly on the mel scale, which has steps as the ear does.
        const auto mel = [](double hertz) { return 1127 * std::log(1 + hertz / 700); };
        const double first = mel(LOW), step = (mel(HIGH) - first) / (BANDS + 1);
        for (unsigned e = 0; e < BANDS + 2; ++e) {
            unsigned bin = 0;
            while (bin <= HALF && (mel(double(bin) * RATE / SIZE) - first) / step < e)
                ++bin;
            edges[e] = std::uint16_t(bin);
        }
        for (unsigned bin = 0; bin <= HALF; ++bin) {
            const double place = (mel(double(bin) * RATE / SIZE) - first) / step;
            rising[bin] = float(place - std::floor(place));
        }
        for (unsigned b = 0; b < BANDS; ++b) {
            double sum = 0;
            for (unsigned bin = edges[b]; bin < edges[b + 1]; ++bin)
                sum += double(rising[bin]);
            for (unsigned bin = edges[b + 1]; bin < edges[b + 2]; ++bin)
                sum += 1 - double(rising[bin]);
            even[b] = float(1 / sum);
        }
    }
    void hear(const float* sound, float* out) {
        // The even samples as real and the odd ones as imaginary parts: half the work.
        std::array<float, HALF> real{}, imag{};
        for (unsigned i = 0; i < WINDOW / 2; ++i)
            real[swap[i]] = sound[2 * i] * window[2 * i], imag[swap[i]] = sound[2 * i + 1] * window[2 * i + 1];
        for (unsigned size = 1; size < HALF; size *= 2)
            for (unsigned start = 0; start < HALF; start += 2 * size)
                for (unsigned i = 0; i < size; ++i) {
                    const float c = turnReal[i * (HALF / size)], s = turnImag[i * (HALF / size)];
                    const unsigned a = start + i, b = a + size;
                    const float r = real[b] * c - imag[b] * s, m = real[b] * s + imag[b] * c;
                    real[b] = real[a] - r, imag[b] = imag[a] - m;
                    real[a] += r, imag[a] += m;
                }
        std::array<float, HALF + 1> power;
        for (unsigned i = 0; i <= HALF; ++i) {
            const unsigned a = i % HALF, b = (HALF - i) % HALF;
            const float evenR = real[a] + real[b], evenI = imag[a] - imag[b], oddR = imag[a] + imag[b], oddI = real[b] - real[a];
            const float c = i < HALF ? turnReal[i] : -1.f, s = i < HALF ? turnImag[i] : 0.f;
            const float r = evenR + oddR * c - oddI * s, m = evenI + oddR * s + oddI * c;
            power[i] = (r * r + m * m) * .25f;
        }
        float loudest = -1e9f;
        for (unsigned b = 0; b < BANDS; ++b) {
            float sum = 0;
            for (unsigned bin = edges[b]; bin < edges[b + 1]; ++bin)
                sum += power[bin] * rising[bin];
            for (unsigned bin = edges[b + 1]; bin < edges[b + 2]; ++bin)
                sum += power[bin] * (1 - rising[bin]);
            out[b] = std::log(sum * even[b] + NOTHING);
            loudest = std::max(loudest, out[b]);
        }
        // The loudest falls slowly, and hardly in a pause: a pause does not make the voice quieter. A change of the
        // volume adds the same to all of these numbers and falls out.
        const float least = std::log(NOTHING) + 2, was = started ? top : least;
        low = started ? std::min(loudest, low + .01f) : loudest;
        top = std::max({loudest, was - (loudest > low + 2.5f ? .012f : .002f), least});
        for (unsigned b = 0; b < BANDS; ++b)
            out[b] = std::max(out[b] - top, -10.f) * .25f + 1;
        out[BANDS] = started ? std::min(top - was, 6.f) * .25f : 0;
        out[BANDS + 1] = std::max(low - top, -10.f) * .25f + 1;
        started = true;
    }
};

// Layers one after the other. Each keeps what it still needs of the past, so every 10 ms are worked on once.
class Network {
    static constexpr unsigned ROWS1 = (BANDS + 1) / 2, ROWS2 = (ROWS1 + 1) / 2, JOIN = SECOND * ROWS2 + 2;
    std::vector<std::int8_t> numbers;    // All weights in the order they are used.
    const std::int8_t* weight = nullptr; // These go on through the table while a step is made.
    const std::int16_t *scale = scales, *offset = offsets;
    unsigned frame = 0, step = 0;
    std::array<std::array<float, HEARD>, 3> heard{};               // The last three, by frame % 3.
    std::array<std::array<float, FIRST * (ROWS1 + 2)>, 3> first{}; // With an empty row at both ends.
    std::vector<float> past;                                       // Of the blocks: rings of vectors.

    // out = (weights * in) * scale + offset, all numbers of the table in turn.
    void mix(const float* in, unsigned ins, float* out, unsigned outs) {
        std::fill_n(out, outs, 0.f);
        for (unsigned i = 0; i < ins; ++i, weight += outs)
            for (unsigned o = 0; o < outs; ++o)
                out[o] += float(weight[o]) * in[i];
        level(out, outs);
    }
    void level(float* out, unsigned outs) {
        for (unsigned o = 0; o < outs; ++o)
            out[o] = out[o] * (float(scale[o]) * SCALE) + float(offset[o]) * OFFSET;
        scale += outs, offset += outs;
    }
    static void cut(float* out, unsigned outs) { // Nothing below zero.
        for (unsigned o = 0; o < outs; ++o)
            out[o] = std::max(out[o], 0.f);
    }

  public:
    Network() {
        const auto* from = weights;
        const auto unpack = [&](unsigned count, unsigned bits) { // Two in a byte where 4 bits are enough, the lower one first.
            for (unsigned i = 0; i < count; ++i) {
                const int byte = bits == 8 ? int(*from++) : i % 2 ? int(*from++) >> 4 : int(*from) & 15;
                numbers.push_back(std::int8_t(byte < 1 << (bits - 1) ? byte : byte - (1 << bits)));
            }
        };
        std::size_t size = 0;
        numbers.reserve(sizeof weights * 2);
        unpack(15 * FIRST, 8), unpack(9 * FIRST * SECOND, 8), unpack(JOIN * WIDTH, BITS);
        for (const auto& b : blocks) {
            unpack(b.taps * WIDTH, 8), unpack(WIDTH * WIDTH, BITS);
            size += std::size_t((b.taps - 1) * b.apart + 1) * WIDTH;
        }
        unpack(WIDTH * Mouth::SHAPES, 8);
        past.resize(size);
        for (auto& f : first) // What the first patterns find in nothing at all.
            for (unsigned i = FIRST; i < FIRST * (ROWS1 + 1); ++i)
                f[i] = std::max(float(offsets[i % FIRST]) * OFFSET, 0.f);
    }
    // True for every second frame, when `out` has new shapes. The first belong to AHEAD frames before time 0.
    bool hear(const std::array<float, HEARD>& now, std::array<float, Mouth::SHAPES>& out) {
        const auto ago = [&](unsigned n) { return (frame + 3 - n) % 3; };
        weight = numbers.data(), scale = scales, offset = offsets;
        heard[ago(0)] = now;
        // Small patterns of 5 bands and 3 frames, the same for all heights: a small head sounds like a big one, higher.
        const auto* keepWeight = weight;
        const auto *keepScale = scale, *keepOffset = offset;
        for (unsigned row = 0; row < ROWS1; ++row) {
            std::array<float, 15> patch{};
            for (unsigned b = 0; b < 5; ++b)
                if (const unsigned band = 2 * row + b; band >= 2 && band < BANDS + 2)
                    for (unsigned t = 0; t < 3; ++t)
                        patch[b * 3 + t] = heard[ago(2 - t)][band - 2];
            weight = keepWeight, scale = keepScale, offset = keepOffset;
            auto* to = first[ago(0)].data() + (row + 1) * FIRST;
            mix(patch.data(), 15, to, FIRST), cut(to, FIRST);
        }
        if (frame % 2) {
            ++frame;
            return false;
        }
        // Patterns of those, over 3 rows and 3 frames.
        std::array<float, JOIN> join;
        keepWeight = weight, keepScale = scale, keepOffset = offset;
        for (unsigned row = 0; row < ROWS2; ++row) {
            std::array<float, FIRST * 9> patch;
            for (unsigned r = 0; r < 3; ++r)
                for (unsigned t = 0; t < 3; ++t)
                    std::copy_n(first[ago(2 - t)].data() + (2 * row + r) * FIRST, FIRST, patch.data() + (r * 3 + t) * FIRST);
            weight = keepWeight, scale = keepScale, offset = keepOffset;
            mix(patch.data(), FIRST * 9, join.data() + row * SECOND, SECOND), cut(join.data() + row * SECOND, SECOND);
        }
        join[JOIN - 2] = now[BANDS], join[JOIN - 1] = now[BANDS + 1];
        std::array<float, WIDTH> x, y;
        mix(join.data(), JOIN, x.data(), WIDTH), cut(x.data(), WIDTH);
        // Each number looks along its own past, then all are mixed and added to what was there.
        auto* ring = past.data();
        for (const auto& b : blocks) {
            const unsigned size = (b.taps - 1) * b.apart + 1;
            std::copy_n(x.data(), WIDTH, ring + std::size_t(step % size) * WIDTH);
            y.fill(0);
            for (unsigned t = 0; t < b.taps; ++t, weight += WIDTH) {
                const auto* then = ring + std::size_t((step + 1 + t * b.apart) % size) * WIDTH;
                for (unsigned i = 0; i < WIDTH; ++i)
                    y[i] += float(weight[i]) * then[i];
            }
            level(y.data(), WIDTH), cut(y.data(), WIDTH);
            std::array<float, WIDTH> more;
            mix(y.data(), WIDTH, more.data(), WIDTH);
            for (unsigned i = 0; i < WIDTH; ++i)
                x[i] += more[i];
            ring += std::size_t(size) * WIDTH;
        }
        mix(x.data(), WIDTH, out.data(), Mouth::SHAPES);
        ++frame, ++step;
        // To shares of one.
        const float most = *std::ranges::max_element(out);
        float sum = 0;
        for (auto& o : out)
            o = std::exp(o - most), sum += o;
        for (auto& o : out)
            o /= sum;
        return true;
    }
};
} // namespace

struct MouthReader::Impl {
    static constexpr unsigned ROOM = 272, SPARE = 16; // Shapes that can wait, and how many of them finish() may need.
    unsigned rate;
    Resampler resampler;
    Ear ear;
    Network network;
    std::array<float, WINDOW> sound{}; // At 16 kHz. Starts with half a window of nothing, before time 0.
    unsigned filled = WINDOW / 2, seen = 0;
    std::array<Mouth, 2> last; // From the network, the two before the newest one.
    std::array<Mouth, ROOM> ready;
    unsigned from = 0, count = 0;
    std::uint64_t taken = 0, made = 0; // Samples, and shapes.
    bool done = false;

    explicit Impl(unsigned r) : rate(r), resampler(r) {}
    void take(float x) {
        resampler.push(x, [this](float y) {
            sound[filled++] = y;
            if (filled < WINDOW)
                return;
            std::array<float, HEARD> heard;
            ear.hear(sound.data(), heard.data());
            std::copy(sound.begin() + HOP, sound.end(), sound.begin());
            filled = WINDOW - HOP;
            Mouth now;
            if (!network.hear(heard, now.shapes))
                return;
            if (++seen <= AHEAD / 2) // Of the time before the start.
                return;
            if (seen == AHEAD / 2 + 1) {
                last = {now, now};
                return;
            }
            // Each is blended with the ones beside it, which takes away most of the flicker.
            Mouth out;
            for (unsigned i = 0; i < Mouth::SHAPES; ++i)
                out.shapes[i] = .25f * last[0].shapes[i] + .5f * last[1].shapes[i] + .25f * now.shapes[i];
            last = {last[1], now};
            if (count < ROOM && !(done && made * rate >= taken * 50)) // finish() goes on until the end is behind.
                ready[(from + count++) % ROOM] = out, ++made;
        });
    }
};

MouthReader::MouthReader(unsigned rate) : impl(std::make_unique<Impl>(std::clamp(rate, 8000u, 192000u))) {}
MouthReader::~MouthReader() = default;
MouthReader::MouthReader(MouthReader&&) noexcept = default;
MouthReader& MouthReader::operator=(MouthReader&&) noexcept = default;

std::size_t MouthReader::push(std::span<const float> samples) {
    auto& m = *impl;
    std::size_t used = 0;
    for (; used < samples.size() && !m.done && m.count < Impl::ROOM - Impl::SPARE; ++used, ++m.taken) {
        const float x = samples[used]; // What is not a number is silence, and what is far too loud is only loud.
        m.take(x > -1e6f ? std::min(x, 1e6f) : x <= -1e6f ? -1e6f : 0);
    }
    return used;
}
bool MouthReader::next(Mouth& out) {
    auto& m = *impl;
    if (!m.count)
        return false;
    out = m.ready[m.from];
    m.from = (m.from + 1) % Impl::ROOM, --m.count;
    return true;
}
void MouthReader::finish() {
    auto& m = *impl;
    if (std::exchange(m.done, true))
        return;
    while (m.made * m.rate < m.taken * 50) // Steps that start before the end.
        m.take(0);
}
float MouthReader::behind() const {
    return float(impl->resampler.behind() + double(WINDOW / 2) / RATE + AHEAD * .01 + double(Mouth::STEP));
}
} // namespace engine::sound
