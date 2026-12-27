// Reads one channel of 32-bit floats, writes the shapes as 32-bit floats. For measure.py and to compare compilers.
//   run RATE PIECE < sound > shapes
#include <engine/sound/mouth.hpp>

#include <cstdio>
#include <cstdlib>
#include <vector>

int main(int count, char** words) {
    using namespace engine::sound;
    const auto rate = unsigned(count > 1 ? std::atoi(words[1]) : 16000), piece = unsigned(count > 2 ? std::atoi(words[2]) : 4096);
    MouthReader reader(rate);
    std::vector<float> in(piece);
    Mouth mouth;
    const auto give = [&] {
        while (reader.next(mouth))
            std::fwrite(mouth.shapes.data(), 4, Mouth::SHAPES, stdout);
    };
    while (const auto got = std::fread(in.data(), 4, piece, stdin))
        for (std::span<const float> left(in.data(), got); !left.empty(); left = left.subspan(reader.push(left)))
            give();
    give(), reader.finish(), give();
    std::fflush(stdout);
}
