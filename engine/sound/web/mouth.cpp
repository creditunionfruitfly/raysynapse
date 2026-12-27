// The mouth reader as a WebAssembly module of its own. sound.js runs a copy for each file that somebody speaks in,
// in the worker that read the file. Only a game that calls Mixer::mouth carries it.
#include "../hear.hpp"

#define EXPORT(name) extern "C" __attribute__((export_name(name)))

namespace {
engine::sound::Lips lips;
std::vector<float> samples;
std::vector<std::uint8_t> shapes;
std::uint32_t found[2];
} // namespace

// A place for `count` samples of one channel.
EXPORT("place") float* place(std::uint32_t count) {
    samples.resize(count);
    return samples.data();
}
// Reads them. Two words: how many bytes of mouth shapes are clear by now, and where they are.
EXPORT("read") const std::uint32_t* read(std::uint32_t last) {
    shapes.clear();
    lips.read(samples, last != 0, shapes);
    found[0] = std::uint32_t(shapes.size()), found[1] = std::uint32_t(std::uintptr_t(shapes.data()));
    return found;
}
