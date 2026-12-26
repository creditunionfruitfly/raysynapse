// CPU checks for the draws that keep their triangles because Scene::baked has values for them.
#include "baked-draws.hpp"
#include <cstdio>

namespace {
using engine::gpu::detail::BakedDraws;
namespace render = engine::render;
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "baked-draws: FAILED %s\n", what);
        ++failures;
    }
}
const auto dark = render::bakeLight({0, 0, 0}, 0);

// `meshes` triangles with vertices of their own, and one draw for each.
render::Scene scene(unsigned meshes) {
    render::Scene out;
    out.nodes.emplace_back();
    out.materials.emplace_back();
    for (unsigned i = 0; i < meshes; ++i) {
        out.draws.push_back({0, 0, 3 * i, 3});
        for (unsigned k = 0; k < 3; ++k)
            out.indices.push_back(3 * i + k), out.vertices.emplace_back();
    }
    return out;
}

void values() {
    auto s = scene(3);
    BakedDraws draws;
    draws.begin(s);
    expect(!draws(0) && !draws(2), "a scene without baked light has none");
    s.baked.resize(6);
    s.baked[4] = dark;
    draws.begin(s);
    expect(!draws(0), "neutral entries are no values");
    expect(draws(1), "one other vertex is enough");
    expect(!draws(2), "a draw behind the end of the entries has none");
    s.baked[4] = {};
    s.baked[3].lamps[2] = 0;
    draws.begin(s);
    expect(draws(1), "a lamp that does not reach it is a value");
    s.draws.push_back({0, 0, 3, 3}), s.draws.push_back({0, 0, 0, 0});
    draws.begin(s);
    expect(draws(3), "a copy has the values of its mesh");
    expect(!draws(4), "a draw without triangles has none");
}

void edits() {
    auto s = scene(3);
    s.baked.assign(9, {});
    BakedDraws draws;
    draws.begin(s);
    expect(!draws(0) && !draws(1) && !draws(2), "neutral to begin with");
    const auto edit = [&](render::SceneEdit::Range vertices, render::SceneEdit::Range indices = {0, 0}, render::SceneEdit::Range of = {0, 0}) {
        draws.edited({.vertices = {&vertices, 1}, .indices = {&indices, 1}, .draws = {&of, 1}});
    };
    s.baked[4] = dark;
    expect(!draws(1), "nothing changes before the edit");
    edit({4, 1});
    expect(draws(1) && !draws(0) && !draws(2), "an edit adds a value");
    s.baked[4] = {};
    edit({4, 1});
    expect(!draws(1), "an edit takes it away again");
    s.baked[8] = dark;
    edit({3, 3});
    expect(!draws(2), "a mesh that the edit does not list stays as it was");
    edit({8, 1});
    expect(draws(2), "the last vertex counts");
    // Another mesh for a draw, by its indices and by its range.
    s.indices[0] = 8;
    edit({0, 0}, {0, 1});
    expect(draws(0), "new indices reach a value");
    s.draws[1].firstIndex = 6;
    edit({0, 0}, {0, 0}, {1, 1});
    expect(draws(1), "a draw that shows another mesh has its values");
    // One more draw.
    s.draws.push_back({0, 0, 3, 3});
    edit({0, 0}, {0, 0}, {3, 1});
    expect(!draws(3), "a new draw is looked at");
}

void lengths() {
    auto s = scene(3);
    BakedDraws draws;
    draws.begin(s);
    expect(!draws(1), "none before");
    // The entries arrive while the game runs. Those behind the old end count without being listed.
    s.baked.assign(9, {});
    s.baked[4] = dark;
    expect(!draws(1), "the device has not read them");
    draws.edited({});
    expect(draws(1) && !draws(0), "all of them are new");
    s.baked.clear();
    expect(draws(1) && !draws(0), "the device still has them");
    draws.edited({});
    expect(!draws(1), "none after");
    // A caller that let go of its arrays gets triangles, which show the right values.
    s.baked.assign(9, {});
    draws.begin(s);
    s.baked.clear();
    expect(draws(0), "entries that are gone");
    s.baked.assign(9, {});
    draws.begin(s);
    s.indices.clear();
    expect(draws(0), "triangles that are gone");
}
} // namespace

int main() {
    values();
    edits();
    lengths();
    return failures != 0;
}
