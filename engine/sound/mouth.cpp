#include "mouth.hpp"
#include <algorithm>
#include <cmath>
namespace engine::sound {
void MouthReader::push(std::span<const float> samples) {
    rest.insert(rest.end(), samples.begin(), samples.end());
    std::size_t at = 0;
    for (; at + size <= rest.size(); at += size) {
        float sum = 0;
        for (unsigned i = 0; i < size; ++i)
            sum += rest[at + i] * rest[at + i];
        Mouth m;
        m.shapes[10] = std::min(std::sqrt(sum / float(size)) * 4, 1.f), m.shapes[0] = 1 - m.shapes[10];
        ready.push_back(m);
    }
    rest.erase(rest.begin(), rest.begin() + std::ptrdiff_t(at));
}
bool MouthReader::next(Mouth& out) {
    if (ready.empty())
        return false;
    out = ready.front(), ready.pop_front();
    return true;
}
void MouthReader::finish() {}
} // namespace engine::sound
