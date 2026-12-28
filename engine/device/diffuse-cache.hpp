// SPDX-License-Identifier: MIT
#pragma once
#include "diffuse-mesh.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu::detail {
// Device layout after the fixed light list, shadow pages and probe field.
// Only the trees survive a move of the grid. Their base never changes.
// Try a larger reservation on a packet and keep it once the draw submits.
struct DiffuseReservation {
    static constexpr unsigned gridLimit = 4u << 20;
    static constexpr unsigned treeLimit(unsigned draws) { return (12u << 20) * ((std::max(draws, 1u) + 511) / 512); }
    unsigned trees = 256u << 10, grid = 64u << 10;

    static unsigned grow(unsigned kept, std::size_t words, unsigned limit) {
        if (words > limit / 4)
            throw std::length_error("Diffuse grid or mesh trees exceed their reserved limit");
        return std::max(kept, std::min(limit, std::bit_ceil(unsigned(words) * 4)));
    }
    void fitTrees(std::size_t words, unsigned draws) { trees = grow(trees, words, treeLimit(draws)); }
    void fitGrid(std::size_t words) { grid = grow(grid, words, gridLimit); }
    [[nodiscard]] unsigned bytes() const { return trees + grid; }
};

// Every updated probe reads the same previous field. The copy holds its key,
// state, illumination, visibility planes, offset and shape (snapshotField).
// Light points and contact overwrite this space later in the same view.
constexpr std::uint64_t probeSnapshotBytes(unsigned cells) {
    return std::uint64_t(cells) * 268 * sizeof(std::uint32_t);
}

// A slot and its ten-bit coordinates can repeat after a large camera cut.
// Once even the coarsest grid has no overlap, nothing in the old field can
// contribute. Match fieldSize and fieldSpacing in shaders/diffuse-grid.slang.
inline bool disjointProbeFields(glm::vec3 previous, glm::vec3 current, unsigned levels) {
    const auto spacing = DIFFUSE_SPACING * float(1u << (levels - 1));
    return glm::any(glm::greaterThanEqual(glm::abs(current - previous), glm::vec3(16, 8, 16) * spacing));
}

// Prepare on a copy. Until submission the origin and the counters must
// still describe the probes that the next view will actually read.
struct ProbeView {
    glm::vec3 eye{0};
    std::uint64_t pixels = 0;
    unsigned target = UINT32_MAX, idle = 0, rest = 0, refill = 0;

    bool select(unsigned candidate, std::uint64_t area, glm::vec3 camera, bool windowActive, bool cold) {
        if (candidate != UINT32_MAX) {
            if (windowActive)
                return false;
            if (!cold && candidate != target && area <= pixels && ++idle <= 8)
                return false;
        }
        target = candidate;
        pixels = area;
        eye = camera;
        idle = 0;
        return true;
    }
};

struct ProbeSchedule {
    unsigned level = 0, passes = 1;
    unsigned refill = 0; // Leading draws left after this one submits.
    bool all = false;
};

inline ProbeSchedule probeSchedule(unsigned update, unsigned settle, bool replace, bool haste, unsigned refill) {
    if (settle)
        return {.passes = settle, .all = true};
    // During cooldown a cut still overwrites every slot once. For two draws
    // spend the same four levels of work on the nearest probes alone. After
    // seven more full updates every level has its eight turns of captureField.
    if (replace)
        return {.refill = 9, .all = true};
    if (refill > 7)
        return {.passes = 4, .refill = refill - 1};
    if (refill)
        return {.refill = refill - 1, .all = true};
    if (haste)
        return {.all = true};
    constexpr unsigned levels[]{0, 1, 0, 2, 0, 1, 0, 3};
    return {.level = levels[update % 8]};
}

// Relocate one complete, internally built mesh from the previous packing.
// The nine words before the root hold eight absolute sample addresses
// (zero means absent) and a float area. Every node has an absolute end
// address and a leaf count. Triangles themselves contain only floats.
inline unsigned copyDiffuseTree(std::span<const std::uint32_t> old, unsigned root, unsigned base,
                                std::vector<std::uint32_t>& next) {
    const unsigned start = root - base - 9;
    const unsigned end = old[root - base + 3] - base;
    const auto at = unsigned(next.size());
    next.insert(next.end(), old.begin() + start, old.begin() + end);
    if (at == start)
        return root;
    const auto move = [start, at](unsigned address) { return address - start + at; };
    for (unsigned i = at; i < at + 8; ++i)
        if (next[i])
            next[i] = move(next[i]);
    for (auto node = at + 9; node < next.size(); node += 8 + next[node + 7] * 9)
        next[node + 3] = move(next[node + 3]);
    return move(root);
}
} // namespace engine::gpu::detail
