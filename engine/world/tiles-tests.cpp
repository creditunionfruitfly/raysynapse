#include <engine/world/tiles.hpp>

#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace engine::world;
namespace {
void require(bool condition, const char* why) {
    if (!condition)
        throw std::runtime_error(why);
}
void rejects(auto run) {
    try {
        run();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected invalid tile input to be refused");
}
TileDemand grid(std::uint64_t id, double x, double z, double spacing = 1, double feather = 0,
                std::uint32_t width = 3, std::uint32_t height = 3) {
    return {{id, std::uint64_t(width) * height * sizeof(float), double(id)}, {{x, z}, spacing, width, height, feather}};
}
std::vector<float> plane(const TileLayout& g) {
    std::vector<float> data;
    data.reserve(std::size_t(g.columns) * g.rows);
    for (std::uint32_t z = 0; z < g.rows; ++z)
        for (std::uint32_t x = 0; x < g.columns; ++x)
            data.push_back(float(10 + g.corner.x + x * g.spacing + 2 * (g.corner.y + z * g.spacing)));
    return data;
}
void slots() {
    TileSet maps(2, 1, 72);
    const auto a = grid(1, 0, 0), b = grid(2, 2, 0), c = grid(3, 4, 0);
    maps.select(std::array{a, a, b, c});
    require(maps.slots() == 2 && maps.desired() == 2 && maps.bytes() == 72 && maps.revision() == 0,
            "Repeated demands must not cost another slot");
    for (const auto bad : {grid(0, -4, 0), grid(3, 0, 0, 0), grid(3, 0, 0, 1, -1), grid(3, 0, 0, 1, 0, 1),
                           grid(3, std::numeric_limits<double>::infinity(), 0)}) {
        rejects([&] { maps.select(std::array{bad}); });
        require(maps.desired() == 2, "Invalid demands leave the previous selection intact");
    }
    rejects([&] { maps.select(std::array{grid(1, 1, 0)}); });
    rejects([&] { maps.select(std::array{a, grid(4, 1, 0)}); });
    rejects([&] { maps.select(std::array{a, grid(4, 2, 1)}); });
    rejects([&] { maps.select(std::array{a, grid(4, 2, 0, 1, 1)}); });

    const auto old = *maps.issue();
    maps.select(std::array{b, c});
    require(!maps.current(old) && !maps.issue() && !maps.complete(old, plane(a.grid)), "Cancel an in-flight read");
    auto first = *maps.issue();
    require(first.id == b.page.id && !maps.stage(first, {0, 1}) && maps.failed() == 1, "Reject a truncated tile");
    maps.retry();
    first = *maps.issue();
    auto data = plane(b.grid);
    data.back() = std::numeric_limits<float>::quiet_NaN();
    require(maps.stage(first, std::move(data)) && !maps.advance(8) && maps.current(first),
            "Stop at the sample budget");
    require(!maps.advance(1) && maps.failed() == 1 && !maps.find(first.id) && maps.revision() == 0,
            "Reject non-finite samples before publication");
    maps.retry();
    first = *maps.issue();
    data = plane(b.grid);
    const auto* bytes = data.data();
    require(maps.stage(first, std::move(data)) && !maps.stage(first, plane(b.grid)), "One payload per ticket");
    unsigned calls = 0;
    auto publish = [&](Ticket ticket, const auto& payload) {
        require(ticket == first && !maps.find(first.id) && payload.data() == bytes, "Move the payload once");
        return ++calls == 2;
    };
    require(!maps.advance(9, publish) && calls == 1 && maps.pending() == 1 && maps.ready() == 0,
            "No upload room leaves the old picture visible");
    require(maps.advance(0, publish) == 1 && maps.find(first.id)->data() == bytes && maps.revision() == 1,
            "Retry a deferred publication without walking the grid again");
    const auto next = *maps.issue();
    require(maps.stage(next, plane(c.grid)) && !maps.advance(11), "Compare shared samples inside the same budget");
    maps.select(std::array{b});
    require(maps.pending() == 0 && maps.ready() == 1 && maps.slot(first.id) == first.slot && maps.revision() == 1,
            "Evict a staged result without disturbing a live slot");
    maps.select(std::array{a, b});
    const auto replacement = *maps.issue();
    require(replacement.slot == next.slot && maps.complete(replacement, plane(a.grid)) && !maps.fail(next),
            "A late response cannot overwrite the reused slot");
    maps.select({});
    require(!maps.height({0, 0}) && !maps.normal({0, 0}) && !maps.raycast({0, 1, 0}, {0, -1, 0}, 2) &&
            !maps.find(1) && !maps.layout(1) && maps.revision() == 3, "Evictions invalidate cached meshes");
}

void neighbours() {
    // Four fine grids with shared edges and unaligned coarse coverage.
    const auto base = grid(1, -2.5, -2.5, 4, 0, 4, 4);
    const auto a = grid(2, 0, 0, 1, 1, 4, 3), b = grid(3, 3, 0, 1, 1, 4, 3);
    const auto c = grid(4, 0, 2, 1, 1, 4, 3), d = grid(5, 3, 2, 1, 1, 4, 3);
    TileSet maps(5, 4, 256);
    maps.select(std::array{d, b, base, a, c});
    require(maps.complete(*maps.issue(), std::vector<float>(16)), "Seed coarse coverage");
    const auto one = *maps.issue(), two = *maps.issue(), three = *maps.issue(), four = *maps.issue();
    require(maps.complete(one, plane(a.grid)), "First child is ready");
    require(maps.height({3, 1}) == 0 && maps.height({2.5, 1}) == 7.25, "Fade a missing edge to its parent");
    auto shifted = plane(b.grid);
    shifted[4] += 1;
    require(!maps.complete(two, std::move(shifted)) && maps.height({3, 1}) == 0, "A mismatched edge stays hidden");
    maps.retry();
    require(maps.complete(*maps.issue(), plane(b.grid)) && maps.height({3, 1}) == 15, "Remove the internal fade");
    require(maps.complete(three, plane(c.grid)) && maps.height({3, 2}) == 0,
            "A missing diagonal cannot open a hole at the three-way junction");
    auto corner = plane(d.grid);
    corner.front() += 1;
    require(!maps.complete(four, std::move(corner)), "Corner samples must agree");
    maps.retry();
    require(maps.complete(*maps.issue(), plane(d.grid)) && maps.height({3, 2}) == 17, "Remove the corner fade");
    require(glm::distance(*maps.normal({3, 2}), glm::normalize(glm::dvec3(-1, 1, -2))) < 1e-10,
            "Use both sides of the shared border for a normal");
    bool fine = false;
    require(maps.sample({4.25, 2.5}, [&](const auto& s) {
        if (s.id == 1) {
            require(!fine && s.weight == 1, "Coarse coverage comes first");
            return;
        }
        require(s.id == 5 && s.index() == 1 && s.weight == 1 && s.uv == glm::dvec2(.25, .5),
                "A custom channel sees the correct cell");
        fine = true;
    }) && fine, "Visit both overlapping grids");
    const auto seam = maps.raycast({-1, 7, 1}, {1, 0, 0}, 6);
    require(seam && seam->position.x > .5 && seam->position.x < 1 &&
            std::abs(*maps.height({seam->position.x, 1}) - 7) < 1e-4, "Find a ray hit on the blended edge");
    maps.select(std::array{base, d, a});
    require(maps.height({3, 2}) == 0 && maps.height({3, 1}) == 0,
            "Reinstate the edge fade as neighbours leave");
}

struct Pixels {
    std::vector<std::uint16_t> samples;
};
struct Read {
    std::size_t size(const Pixels& p) const { return p.samples.size(); }
    double operator()(const Pixels& p, std::size_t i) const { return double(p.samples[i] >> 4) * .25; }
    bool equal(const Pixels& a, std::size_t i, const Pixels& b, std::size_t j) const {
        return a.samples[i] == b.samples[j];
    }
};
void quantized() {
    TileSet<Pixels, Read> maps(2, 2, 128);
    maps.select(std::array{grid(1, -2, -2), grid(2, 0, 0)});
    require(maps.complete(*maps.issue(), Pixels{std::vector<std::uint16_t>(9, 80)}), "Custom reader");
    require(maps.height({-.5, -1.5}) == 1.25, "Decode a quantized height");
    require(!maps.complete(*maps.issue(), Pixels{std::vector<std::uint16_t>(9, 81)}),
            "Matching heights alone are insufficient for packed layers");
}

struct Count : TileHeights {
    std::size_t* calls;
    double operator()(const auto& tile, std::size_t i) const {
        ++*calls;
        return double(tile[i]);
    }
};

void grazing() {
    // On this line the edge blend is exactly half. One conservative
    // distance bound must reject the entire interval above the surface.
    std::size_t calls = 0;
    TileSet<std::vector<float>, Count> maps(2, 2, 256, Count{{}, &calls});
    maps.select(std::array{grid(1, -10, -10, 30), grid(2, 0, 0, 10, 5, 5, 5)});
    require(maps.complete(*maps.issue(), std::vector<float>(9, -100)) &&
            maps.complete(*maps.issue(), std::vector<float>(25, 100)), "Prepare two overlapping levels");
    calls = 0;
    require(!maps.raycast({2.5, .00011, 10}, {0, 0, 1}, 5) && calls <= 40,
            "A grazing ray parallel to a missing edge should not subdivide the entire path");
}

void rays() {
    TileSet maps(1, 1, 36);
    maps.select(std::array{grid(1, 1000000, -500000)});
    require(maps.complete(*maps.issue(), {0, 0, 0, 0, 8, 0, 0, 0, 0}), "A narrow peak");
    const glm::dvec3 peak{1000001, 8, -499999};
    const auto first = maps.raycast(peak + glm::dvec3(-2, -4, 0), {10, 0, 0}, 4);
    const auto back = maps.raycast(peak + glm::dvec3(2, -4, 0), {-10, 0, 0}, 4);
    require(first && back && std::abs(first->distance - 1.5) < 1e-4 && std::abs(back->distance - 1.5) < 1e-4,
            "The nearer face of a ridge wins in either direction");
    const auto graze = maps.raycast(peak + glm::dvec3(-2, 0, -2), {1, 0, 1}, 6);
    require(graze && glm::distance(graze->position, peak) < 1e-4, "A ray through one grid point still hits");
    require(!maps.raycast(peak + glm::dvec3(-2, .01, -2), {1, 0, 1}, 6), "A ray above a peak misses");
    const auto down = maps.raycast(peak + glm::dvec3(0, 2, 0), {0, -3, 0}, 2);
    const auto up = maps.raycast(peak + glm::dvec3(0, -2, 0), {0, 2, 0}, 2);
    const auto exact = maps.raycast(peak, {0, 1, 0}, 0);
    require(down && down->distance == 2 && up && up->distance == 2 && exact && exact->distance == 0,
            "Vertical rays use distance in metres");
    require(!maps.raycast(peak + glm::dvec3(0, 2, 0), {0, -1, 0}, 1), "Respect the distance limit");
    rejects([&] { (void)maps.raycast(peak, {}, 100); });
    rejects([&] { (void)maps.raycast(peak, {0, 1, 0}, -2); });
    rejects([&] { (void)maps.raycast(peak, {0, 1, 0}, 2, 0); });
}

// Five metres per tick, 60 ticks per second. Reuse three fine pages for a
// 200 km transect. Delay reads and keep one completed upload per frame.
void travel() {
    TileSet maps(4, 2, 16384);
    const auto base = grid(1, 0, -250, 250, 0, 801, 3);
    maps.select(std::array{base});
    require(maps.complete(*maps.issue(), plane(base.grid)), "Prepare permanent coarse coverage");
    std::array<std::optional<Ticket>, 2> workers{};
    std::uint32_t published = 0;
    for (std::uint32_t tick = 0; tick <= 40000; ++tick) {
        const double x = tick * 5.;
        if (tick % 200 == 0) {
            const auto sector = tick / 200;
            const auto child = [](std::uint32_t index) { return grid(2 + index, index * 1000., -10, 10, 5, 101, 3); };
            maps.select(std::array{base, child(sector), child(sector + 1), child(sector + 2)});
        }
        for (auto& w : workers) {
            if (!w) {
                w = maps.issue();
            } else if ((w->serial + tick) % 7 == 0) {
                require(maps.stage(*w, plane(*maps.layout(w->id))), "Accept a background result");
                w.reset();
            }
        }
        unsigned room = 1;
        const auto loaded = maps.advance(64, [&](Ticket, const auto&) {
            if (!room)
                return false;
            --room;
            ++published;
            return true;
        });
        require(loaded <= 1 && maps.find(1) && maps.ready() <= 4 && maps.pending() <= 2 && maps.bytes() <= 16384,
                "Stay inside the upload, slot, read and byte budgets");
        require(maps.height({x, 0}) == x + 10, "No hole or seam along the transect");
        if (tick % 31 == 0) {
            const auto hit = maps.raycast({x, x + 310, 0}, {0, -1, 0}, 1000);
            require(hit && hit->distance == 300 && hit->normal.y > 0, "Continuous queries across tile boundaries");
        }
    }
    require(published >= 200 && !maps.failed(), "The fine pages must actually move with the view");
    std::cout << "40001 samples at 300 m/s over 200 km, " << published << " child grids admitted in four slots.\n";
}
} // namespace

int main() {
    try {
        slots();
        neighbours();
        quantized();
        grazing();
        rays();
        travel();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
