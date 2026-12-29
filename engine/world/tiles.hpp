#pragma once
// A fixed number of decoded height grids. A caller owns the file format,
// worker queue and texture uploads. Only the owner thread touches this set.
#include <engine/world/residency.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::world {

// Samples include the last column and row. Rows run toward positive Z.
// Use doubles in metres in the map's fixed frame, before any render shift.
struct TileLayout {
    glm::dvec2 corner{};
    double spacing = 1;
    std::uint32_t columns{}, rows{};
    double feather = 0; // Fade to the next coarser grid within this distance of a missing neighbour.
    bool operator==(const TileLayout&) const = default;
    [[nodiscard]] glm::dvec2 end() const { return corner + spacing * glm::dvec2(columns - 1, rows - 1); }
    [[nodiscard]] bool contains(glm::dvec2 p) const {
        return glm::all(glm::greaterThanEqual(p, corner)) && glm::all(glm::lessThanEqual(p, end()));
    }
};
struct TileDemand {
    Demand page; // Unique nonzero ID, bytes when decoded and priority. Lower numbers win.
    TileLayout grid;
};
template <class Tile> struct TileSample {
    std::uint64_t id;
    std::uint32_t slot;
    const Tile& tile;
    const TileLayout& grid;
    glm::uvec2 cell;
    glm::dvec2 uv; // Fraction within this cell.
    double weight; // Share with which to blend over the surface so far.
    [[nodiscard]] std::size_t index() const { return std::size_t(cell.y) * grid.columns + cell.x; }
};
struct TileHit {
    glm::dvec3 position, normal;
    double distance;
};

// For an ordinary linear array of heights. A custom reader can use an
// interleaved or quantized grid and leave its other channels in the tile.
struct TileHeights {
    [[nodiscard]] std::size_t size(const auto& tile) const { return tile.size(); }
    [[nodiscard]] double operator()(const auto& tile, std::size_t i) const { return double(tile[i]); }
};

template <class Tile = std::vector<float>, class Read = TileHeights> class TileSet {
    struct Slot {
        std::optional<Tile> tile;
        TileLayout grid{};
        Ticket ticket{};
        std::size_t checked = 0, edge = 0, neighbour = 0;
        std::uint64_t seen = 0;
        unsigned neighbours = 0;
        bool live = false;
    };
    Residency pages;
    std::vector<Slot> pool;
    std::vector<std::uint32_t> order;
    std::vector<TileDemand> wanted;
    Read read;
    std::uint64_t edits = 0;

    static void validate(const TileLayout& g) {
        if (g.columns < 2 || g.rows < 2 || g.columns > std::numeric_limits<std::size_t>::max() / g.rows ||
            !(g.spacing > 0 && std::isfinite(g.spacing)) || !(g.feather >= 0 && std::isfinite(g.feather)))
            throw std::invalid_argument("A tile needs a finite positive spacing, two samples per axis and a nonnegative feather");
        for (int axis = 0; axis != 2; ++axis)
            if (!(std::isfinite(g.corner[axis]) && std::isfinite(g.end()[axis]) &&
                  g.corner[axis] + g.spacing > g.corner[axis] && g.end()[axis] - g.spacing < g.end()[axis]))
                throw std::invalid_argument("Tile corners must be finite and resolvable at the requested spacing");
    }
    // A same-resolution neighbour can share an edge or one corner. A
    // coarser level can overlap arbitrarily, including an offset grid.
    enum Edge : unsigned { left = 1, right = 2, top = 4, bottom = 8, northWest = 16, northEast = 32, southWest = 64, southEast = 128 };
    static unsigned touches(const TileLayout& a, const TileLayout& b) {
        if (a.spacing != b.spacing)
            return 0;
        const auto ae = a.end(), be = b.end();
        if (ae.x < b.corner.x || ae.y < b.corner.y || be.x < a.corner.x || be.y < a.corner.y)
            return 0;
        const bool w = a.corner.x == be.x, e = ae.x == b.corner.x;
        const bool n = a.corner.y == be.y, s = ae.y == b.corner.y;
        if (w || e) {
            if (n || s)
                return w ? n ? northWest : southWest : n ? northEast : southEast;
            if (a.corner.y == b.corner.y && a.rows == b.rows)
                return w ? left : right;
        }
        if ((n || s) && a.corner.x == b.corner.x && a.columns == b.columns)
            return n ? top : bottom;
        throw std::invalid_argument("Same-resolution tiles must share full borders, a corner or no samples");
    }
    // One budget unit is one new sample or one comparison. An interleaved
    // reader can also compare attributes exactly, before interpolation.
    bool equal(const Tile& a, std::size_t i, const Tile& b, std::size_t j) const {
        if constexpr (requires { read.equal(a, i, b, j); })
            return read.equal(a, i, b, j);
        return read(a, i) == read(b, j);
    }
    enum class Check { match, mismatch, later };
    Check compare(Slot& a, const Slot& b, std::size_t& budget) const {
        const auto edge = touches(a.grid, b.grid);
        if (!edge)
            return Check::match;
        const auto ax = a.grid.columns, bx = b.grid.columns;
        const auto az = a.grid.rows, bz = b.grid.rows;
        const bool west = (edge & (left | northWest | southWest)) != 0;
        const bool north = (edge & (top | northWest | northEast)) != 0;
        const bool vertical = edge == left || edge == right, horizontal = edge == top || edge == bottom;
        const std::size_t beginA = (horizontal || west ? 0 : ax - 1) + (vertical || north ? 0 : std::size_t(az - 1) * ax);
        const std::size_t beginB = (horizontal || !west ? 0 : bx - 1) + (vertical || !north ? 0 : std::size_t(bz - 1) * bx);
        const std::size_t count = vertical ? az : horizontal ? ax : 1;
        while (a.edge < count) {
            if (!budget)
                return Check::later;
            --budget;
            const auto i = a.edge++;
            if (!equal(*a.tile, beginA + i * (vertical ? ax : 1), *b.tile, beginB + i * (vertical ? bx : 1)))
                return Check::mismatch;
        }
        return Check::match;
    }
    void changed() {
        ++edits;
        order.clear();
        for (std::uint32_t i = 0; i < pool.size(); ++i) {
            auto& slot = pool[i];
            if (!slot.live)
                continue;
            order.push_back(i);
            slot.neighbours = 0;
            for (const auto& other : pool)
                if (other.live && &other != &slot)
                    slot.neighbours |= touches(slot.grid, other.grid);
        }
        std::sort(order.begin(), order.end(), [&](auto a, auto b) {
            const auto& one = pool[a];
            const auto& two = pool[b];
            return one.grid.spacing == two.grid.spacing ? one.ticket.id < two.ticket.id : one.grid.spacing > two.grid.spacing;
        });
    }
    static double margin(const Slot& slot, glm::dvec2 p) {
        const auto lo = p - slot.grid.corner, hi = slot.grid.end() - p;
        const auto linked = slot.neighbours;
        double m = std::numeric_limits<double>::infinity();
        if (!(linked & left))
            m = std::min(m, lo.x);
        if (!(linked & right))
            m = std::min(m, hi.x);
        if (!(linked & top))
            m = std::min(m, lo.y);
        if (!(linked & bottom))
            m = std::min(m, hi.y);
        // A missing diagonal matters at a three-way junction even when
        // both of the adjacent edges have neighbours.
        const auto corner = [&](unsigned bit, double x, double z) {
            if (!(linked & bit) && x < m && z < m)
                m = std::min(m, std::sqrt(x * x + z * z));
        };
        corner(northWest, lo.x, lo.y);
        corner(northEast, hi.x, lo.y);
        corner(southWest, lo.x, hi.y);
        corner(southEast, hi.x, hi.y);
        return m;
    }

    // Tight distance bounds matter for long grazing rays parallel to a
    // feather. A sphere around the interval would repeatedly subdivide an
    // entire straight flight over a level surface.
    static glm::dvec2 marginBounds(const Slot& s, glm::dvec2 p, glm::dvec2 delta) {
        const auto lo = p - s.grid.corner, hi = s.grid.end() - p;
        const auto linked = s.neighbours;
        glm::dvec2 bounds(std::numeric_limits<double>::infinity());
        const auto edge = [&](unsigned bit, double distance, double change) {
            if (!(linked & bit))
                bounds = glm::min(bounds, glm::dvec2(distance - std::abs(change), distance + std::abs(change)));
        };
        edge(left, lo.x, delta.x);
        edge(right, hi.x, delta.x);
        edge(top, lo.y, delta.y);
        edge(bottom, hi.y, delta.y);
        const auto corner = [&](unsigned bit, unsigned sides, glm::dvec2 q) {
            if ((linked & bit) || (linked & sides) != sides)
                return; // A missing side is always as close as either of its corners.
            const auto len2 = glm::dot(delta, delta), along = glm::dot(q, delta);
            const auto t = len2 > 0 ? std::clamp(-along / len2, -1., 1.) : 0.;
            const auto nearDistance = glm::length(q + t * delta);
            const auto farDistance = std::sqrt(glm::dot(q, q) + len2 + 2 * std::abs(along));
            bounds = glm::min(bounds, glm::dvec2(nearDistance, farDistance));
        };
        corner(northWest, left | top, lo);
        corner(northEast, right | top, {-hi.x, lo.y});
        corner(southWest, left | bottom, {lo.x, -hi.y});
        corner(southEast, right | bottom, -hi);
        return bounds;
    }

    template <class Publish> bool advanceSlot(Slot& slot, std::size_t& budget, Publish& publish) {
        const auto n = std::size_t(slot.grid.columns) * slot.grid.rows;
        while (budget && slot.checked < n) {
            --budget;
            if (!std::isfinite(double(read(*slot.tile, slot.checked)))) {
                fail(slot.ticket);
                return false;
            }
            ++slot.checked;
        }
        if (slot.checked != n)
            return false;
        if (slot.seen != edits) {
            slot.seen = edits;
            slot.neighbour = slot.edge = 0;
        }
        while (slot.neighbour < order.size()) {
            const auto check = compare(slot, pool[order[slot.neighbour]], budget);
            if (check == Check::later)
                return false;
            if (check == Check::mismatch) {
                fail(slot.ticket);
                return false;
            }
            ++slot.neighbour;
            slot.edge = 0;
        }
        // Keep using the coarser parent until an ordered upload has room.
        if (!std::invoke(publish, slot.ticket, std::as_const(*slot.tile)))
            return false;
        if (!pages.complete(slot.ticket))
            throw std::logic_error("Tile selection changed during publication");
        slot.live = true;
        changed();
        return true;
    }
    [[nodiscard]] double value(const TileSample<Tile>& s, glm::dvec2 uv) const {
        const auto i = s.index(), j = i + s.grid.columns;
        const auto get = [&](std::size_t pos) { return double(read(s.tile, pos)); };
        return std::lerp(std::lerp(get(i), get(i + 1), uv.x), std::lerp(get(j), get(j + 1), uv.x), uv.y);
    }
    [[nodiscard]] bool rayCell(glm::dvec3 start, glm::dvec3 direction, double a, double b, double precision,
                               double& hit, unsigned depth) const;

  public:
    TileSet(std::uint32_t slots, std::uint32_t maxPending, std::uint64_t byteLimit, Read reader = {})
        : pages(slots, maxPending, byteLimit), pool(slots), read(std::move(reader)) {
        order.reserve(slots);
    }

    TileSet(const TileSet&) = delete;
    TileSet& operator=(const TileSet&) = delete;
    TileSet(TileSet&&) = default;
    TileSet& operator=(TileSet&&) = default;

    // Pass a local set of candidates when the view changes region.
    // Keep the coarse grid in every selection with first priority. A read
    // cancelled in flight retains its permit until it returns or fails.
    void select(std::span<const TileDemand> demands) {
        std::vector<TileDemand> next(demands.begin(), demands.end());
        std::sort(next.begin(), next.end(), [](const auto& a, const auto& b) { return a.page.id < b.page.id; });
        std::vector<Demand> list;
        list.reserve(next.size());
        for (std::size_t i = 0; i < next.size(); ++i) {
            const auto& item = next[i];
            validate(item.grid);
            const auto previous = layout(item.page.id);
            if (previous && *previous != item.grid)
                throw std::invalid_argument("A tile layout changed without a new page ID");
            for (std::size_t j = 0; j < i; ++j) {
                if (item.page.id == next[j].page.id) {
                    if (item.grid != next[j].grid)
                        throw std::invalid_argument("Conflicting tile layouts");
                } else if (touches(item.grid, next[j].grid) && item.grid.feather != next[j].grid.feather)
                    throw std::invalid_argument("Adjacent tiles need the same feather");
            }
            list.push_back(item.page);
        }
        pages.select(list);
        wanted = std::move(next);
        bool removed = false;
        for (auto& slot : pool) {
            if (!slot.tile)
                continue;
            if (slot.live) {
                if (pages.resident(slot.ticket.id))
                    continue;
                removed = true;
            } else {
                if (pages.current(slot.ticket))
                    continue;
                pages.fail(slot.ticket);
            }
            slot = {};
        }
        if (removed)
            changed();
    }
    [[nodiscard]] const TileLayout* layout(std::uint64_t id) const {
        const auto i = std::lower_bound(wanted.begin(), wanted.end(), id, [](const auto& a, auto key) { return a.page.id < key; });
        return i == wanted.end() || i->page.id != id ? nullptr : &i->grid;
    }
    [[nodiscard]] std::optional<Ticket> issue() { return pages.issue(); }
    [[nodiscard]] bool current(Ticket ticket) const { return pages.current(ticket); }
    [[nodiscard]] const Tile* find(std::uint64_t id) const {
        const auto slot = pages.resident(id);
        return slot ? &*pool[*slot].tile : nullptr;
    }
    [[nodiscard]] std::optional<std::uint32_t> slot(std::uint64_t id) const { return pages.resident(id); }
    [[nodiscard]] std::size_t ready() const { return pages.ready(); }
    [[nodiscard]] std::size_t pending() const { return pages.pending(); }
    [[nodiscard]] std::size_t failed() const { return pages.failed(); }
    [[nodiscard]] std::size_t desired() const { return pages.desired(); }
    [[nodiscard]] std::size_t slots() const { return pool.size(); }
    [[nodiscard]] std::uint64_t bytes() const { return pages.bytes(); }
    [[nodiscard]] std::uint64_t revision() const { return edits; }

    bool fail(Ticket ticket) {
        if (!pages.fail(ticket))
            return false;
        pool[ticket.slot] = {};
        return true;
    }
    void retry() { pages.retry(); }

    // Move a worker's result to the owner thread. Superseded reads cannot
    // replace newer contents of the same slot. Malformed sizes fail early.
    bool stage(Ticket ticket, Tile&& tile) {
        if (!current(ticket)) {
            pages.fail(ticket);
            return false;
        }
        auto& s = pool[ticket.slot];
        if (s.tile)
            return false;
        s.grid = *layout(ticket.id);
        if (read.size(tile) != std::size_t(s.grid.columns) * s.grid.rows) {
            fail(ticket);
            return false;
        }
        s.ticket = ticket;
        s.tile.emplace(std::move(tile));
        return true;
    }

    // At most 'samples' new heights or edge comparisons per call. Returning
    // false from publish defers admission until a later call. Do not modify
    // the set during the callback. The same slot always refers to its ticket.
    template <class Publish> std::size_t advance(std::size_t samples, Publish&& publish) {
        std::size_t loaded = 0;
        for (auto& s : pool)
            if (s.tile && !s.live && advanceSlot(s, samples, publish))
                ++loaded;
        return loaded;
    }
    std::size_t advance(std::size_t samples) {
        return advance(samples, [](Ticket, const Tile&) { return true; });
    }
    // For a small page or an initial grid before play.
    bool complete(Ticket ticket, Tile&& tile) {
        if (!stage(ticket, std::move(tile)))
            return false;
        auto all = std::numeric_limits<std::size_t>::max();
        const auto accept = [](Ticket, const Tile&) { return true; };
        return advanceSlot(pool[ticket.slot], all, accept);
    }

    // The callback sees one cell per level in coarse-to-fine order. Sample
    // references remain valid during the callback. There is no allocation.
    template <class Visit> bool sample(glm::dvec2 p, Visit&& visit) const {
        double last = 0;
        for (const auto i : order) {
            const auto& s = pool[i];
            const auto& grid = s.grid;
            if (last == grid.spacing || !grid.contains(p))
                continue;
            const auto uv = (p - grid.corner) / grid.spacing;
            const glm::uvec2 cell(glm::min(glm::floor(uv), glm::dvec2(grid.columns - 2, grid.rows - 2)));
            const double w = last > 0 && grid.feather > 0 ? glm::smoothstep(0., grid.feather, margin(s, p)) : 1;
            std::invoke(visit, TileSample<Tile>{s.ticket.id, i, *s.tile, grid, cell,
                                                glm::clamp(uv - glm::dvec2(cell), 0., 1.), w});
            last = grid.spacing;
        }
        return last > 0;
    }
    [[nodiscard]] std::optional<double> height(glm::dvec2 p) const {
        double result = 0;
        if (!sample(p, [&](const auto& s) { result = std::lerp(result, value(s, s.uv), s.weight); }))
            return {};
        return result;
    }
    [[nodiscard]] std::optional<glm::dvec3> normal(glm::dvec2 p) const {
        const auto here = height(p);
        if (!here)
            return {};
        double delta = 0;
        sample(p, [&](const auto& s) { delta = s.grid.spacing * .5; });
        const auto slope = [&](glm::dvec2 offset) {
            const auto a = height(p - offset), b = height(p + offset);
            return (b.value_or(*here) - a.value_or(*here)) / (a && b ? delta * 2 : delta);
        };
        return glm::normalize(glm::dvec3(-slope({delta, 0}), 1, -slope({0, delta})));
    }

    [[nodiscard]] std::optional<TileHit> raycast(glm::dvec3 start, glm::dvec3 direction,
                                                  double range, double precision = 1e-4) const;
};

// Within a cell, bilinear height along a straight line is quadratic. Bound
// it by its three Bernstein coefficients. For overlapping levels, bound
// the weight independently over this interval. A narrow ridge between two
// low samples remains visible even while a neighbour is loading.
template <class Tile, class Read>
bool TileSet<Tile, Read>::rayCell(glm::dvec3 start, glm::dvec3 direction, double a, double b,
                                  double precision, double& hit, unsigned depth) const {
    const auto middle = std::midpoint(a, b);
    const auto p = start + direction * middle;
    const glm::dvec2 point{p.x, p.z};
    const glm::dvec2 delta = glm::dvec2(direction.x, direction.z) * ((b - a) * .5);
    glm::dvec3 lo(0), hi(0);
    double atMiddle = 0;
    bool first = true;
    const auto enclose = [&](const TileSample<Tile>& s) {
        // Evaluate each shared endpoint using identical arithmetic on
        // either side, including at a distant peak touched by one ray.
        const auto at = [&](double t) {
            const auto q = start + direction * t;
            const auto u = (glm::dvec2(q.x, q.z) - s.grid.corner) / s.grid.spacing - glm::dvec2(s.cell);
            return value(s, glm::clamp(u, 0., 1.)) - q.y;
        };
        const auto begin = at(a), end = at(b);
        const auto center = value(s, s.uv) - p.y;
        const auto control = 2 * center - (begin + end) * .5;
        const glm::dvec3 curve(begin, control, end);
        double w0 = 1, w1 = 1;
        if (!first && s.grid.feather > 0) {
            const auto m = marginBounds(pool[s.slot], point, delta);
            w0 = glm::smoothstep(0., s.grid.feather, m.x);
            w1 = glm::smoothstep(0., s.grid.feather, m.y);
        }
        lo = glm::min(glm::mix(lo, curve, w0), glm::mix(lo, curve, w1));
        hi = glm::max(glm::mix(hi, curve, w0), glm::mix(hi, curve, w1));
        atMiddle = std::lerp(atMiddle, center, s.weight);
        first = false;
    };
    if (!sample(point, enclose) || std::min({lo.x, lo.y, lo.z}) > 0 || std::max({hi.x, hi.y, hi.z}) < 0)
        return false;
    if (b - a <= precision && std::abs(atMiddle) <= precision) {
        hit = middle;
        return true;
    }
    if (middle == a || middle == b || depth >= 60)
        return false;
    return rayCell(start, direction, a, middle, precision, hit, depth + 1) ||
           rayCell(start, direction, middle, b, precision, hit, depth + 1);
}

template <class Tile, class Read>
std::optional<TileHit> TileSet<Tile, Read>::raycast(glm::dvec3 start, glm::dvec3 direction, double range,
                                                    double precision) const {
    const auto len = glm::length(direction);
    if (!(len > 0 && std::isfinite(len) && range >= 0 && std::isfinite(range) &&
          precision > 0 && std::isfinite(precision)))
        throw std::invalid_argument("A tile ray needs a finite direction, range and positive precision");
    direction /= len;
    for (int i = 0; i != 3; ++i)
        if (!std::isfinite(start[i]) || !std::isfinite(start[i] + direction[i] * range))
            throw std::invalid_argument("Tile ray endpoints must be finite");

    const auto found = [&](double distance) -> std::optional<TileHit> {
        const auto p = start + direction * distance;
        if (const auto n = normal({p.x, p.z}))
            return TileHit{p, *n, distance};
        return {};
    };
    const auto h = height({start.x, start.z});
    if (h && start.y == *h)
        return found(0);
    if (direction.x == 0 && direction.z == 0) {
        if (h) {
            const auto t = (*h - start.y) / direction.y;
            if (t >= 0 && t <= range)
                return found(t);
        }
        return {};
    }
    // Walk the union of the resident grids rather than taking fixed steps.
    // A coarse cell may contain a finer patch starting partway across it.
    double t = 0;
    while (t < range) {
        double stop = range;
        const auto boundary = [&](double base, double v, double corner, double spacing, std::uint32_t n) {
            if (v == 0)
                return;
            const auto u = ((base + v * t) - corner) / spacing;
            double edge = v > 0 ? std::max(0., std::floor(u) + 1) : std::min(double(n - 1), std::ceil(u) - 1);
            // A quotient can round to just before the last boundary.
            for (int j = 0; j < 2 && edge >= 0 && edge < n; ++j) {
                const double candidate = (corner + edge * spacing - base) / v;
                if (candidate > t) {
                    stop = std::min(stop, candidate);
                    break;
                }
                edge += v > 0 ? 1 : -1;
            }
        };
        for (const auto i : order) {
            const auto& grid = pool[i].grid;
            boundary(start.x, direction.x, grid.corner.x, grid.spacing, grid.columns);
            boundary(start.z, direction.z, grid.corner.y, grid.spacing, grid.rows);
        }
        double hit{};
        if (rayCell(start, direction, t, stop, precision, hit, 0))
            return found(hit);
        const auto point = start + direction * stop;
        const auto y = height({point.x, point.z});
        if (y && *y == point.y)
            return found(stop); // A single outer corner can be the only point inside any grid.
        t = stop;
    }
    return {};
}
} // namespace engine::world
