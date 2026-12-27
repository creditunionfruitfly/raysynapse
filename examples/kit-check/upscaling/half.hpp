#pragma once
// Half floats for the CPU side of the replay. Included after <bit>, <cmath>, <cstdint> and <limits>.
float fromHalf(std::uint16_t h) {
    const float sign = h & 0x8000 ? -1.f : 1.f;
    const unsigned e = (h >> 10) & 31, m = h & 1023;
    if (!e) return sign * std::ldexp(float(m), -24);
    if (e == 31) return m ? std::numeric_limits<float>::quiet_NaN() : sign * std::numeric_limits<float>::infinity();
    return sign * std::ldexp(1.f + float(m) / 1024, int(e) - 15);
}
// Round to nearest, ties to even. Used only for finite CPU fixture inputs.
std::uint16_t toHalf(float value) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const auto sign = (bits >> 16) & 0x8000u;
    const int exponent = int((bits >> 23) & 255) - 127 + 15;
    const auto mantissa = bits & 0x7fffffu;
    if (exponent >= 31) return std::uint16_t(sign | 0x7c00u);
    if (exponent <= 0) {
        if (exponent < -10) return std::uint16_t(sign);
        const auto full = mantissa | 0x800000u;
        const auto shift = unsigned(14 - exponent);
        auto rounded = full >> shift;
        const auto remainder = full & ((1u << shift) - 1);
        const auto midpoint = 1u << (shift - 1);
        rounded += remainder > midpoint || (remainder == midpoint && (rounded & 1));
        return std::uint16_t(sign | rounded);
    }
    auto rounded = (std::uint32_t(exponent) << 10) | (mantissa >> 13);
    const auto remainder = mantissa & 8191;
    rounded += remainder > 4096 || (remainder == 4096 && (rounded & 1));
    return std::uint16_t(sign | rounded);
}
