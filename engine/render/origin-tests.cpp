#include "origin.hpp"
#include "body-shade.hpp"
#include "camera-director.hpp"
#include "fx-runtime.hpp"
#include "lights.hpp"
#include "renderer.hpp"
#include "shadow-pages.hpp"
#include "trail.hpp"

#include <array>
#include <iostream>
#include <limits>
#include <string>

namespace {
using namespace engine;
using namespace engine::render;
using glm::vec3;
using glm::vec4;

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
void rejects(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected a rejected shift");
}

struct Marker {
    vec3 place{};
    bool busy = false;
    friend void checkOrigin(const Marker& item, vec3) {
        if (item.busy)
            throw std::invalid_argument("Marker is in use");
    }
    friend void moveOrigin(Marker& item, vec3 by) noexcept { item.place += by; }
};

void validation() {
    std::array<Marker, 2> points{};
    vec3 first{4, 8, -7};
    const auto saved = first;
    points.back().busy = true;
    shiftOrigin({}, first, points);
    rejects([&] { shiftOrigin({100, 2, 0}, first, points); });
    points.back().busy = false;
    rejects([&] { shiftOrigin({0, std::numeric_limits<float>::infinity(), 0}, points, first); });
    rejects([&] { shiftOrigin({0, 0, std::numeric_limits<float>::quiet_NaN()}, first); });
    check(first == saved && points[0].place == vec3(0), "Validation must run before any participant moves");
    const vec3 by{4096, -3, -4096};
    shiftOrigin(by, first, points);
    check(first == saved + by && points[0].place == by && points[1].place == by, "Add a shift exactly once");
}

Scene makeScene() {
    Scene s;
    s.vertices.resize(3);
    s.vertices[0].position = {-1, -1, 0};
    s.vertices[1].position = {1, -1, 0};
    s.vertices[2].position = {0, 1, 0};
    s.indices = {0, 1, 2};
    s.nodes = {{"body"}, {"cloth", 0, glm::translate(glm::mat4(1), vec3(0, .5f, 0))}};
    s.updateWorld();
    s.materials.resize(1);
    s.draws.push_back({1, 0, 0, 3, {-1, -1, 0}, {1, 1, 0}});
    return s;
}

vec3 project(const glm::mat4& vp, const glm::mat4& world) {
    const auto clip = vp * (world * vec4(.5f, 0, 0, 1));
    return vec3(clip) / clip.w;
}

// A moving object, a camera blend and two frames of motion history. Keep one
// run in the original frame of reference. Rebase the other during the blend.
struct Flight {
    Scene scene = makeScene();
    Renderer<> renderer{scene};
    camera::Director cameras;
    vec3 previous{3976, 84, -2048}, current = previous + vec3(2, .125f, -1);
    double debt = 0, time = 0;
    std::uint64_t shot = 0;
    vec3 origin{0};
    vec3 drawn{}, prior{};

    void frame(float seconds, bool rebase) {
        constexpr double tick = 1. / 60;
        debt += seconds;
        while (debt >= tick) {
            previous = current;
            current += vec3(2, .125f, -1);
            debt -= tick;
        }
        time += seconds;
        vec3 place = previous + (current - previous) * float(debt / tick);
        scene.nodes[0].local = glm::translate(glm::mat4(1), place);
        scene.updateWorld();
        cameras.offer(1, camera::look(place + vec3(-12, 4, 8), place));
        if (time > .7)
            cameras.offer(2, camera::look(place + vec3(-9, 5, 10), place), {.priority = 1, .enter = .8f});
        if (rebase && current.x >= 4096) {
            const vec3 by{-4096, -64, 2048};
            const auto cloth = scene.nodes[1].local;
            const auto before = scene.nodes[1].world;
            shiftOrigin(by, previous, current, scene, cameras, renderer);
            origin -= by;
            check(scene.nodes[1].local == cloth && scene.nodes[1].world[3] == before[3] + vec4(by, 0),
                  "Descendants move once, preserving their local transform");
        }
        cameras.step(seconds);
        const auto shotFrame = cameras.frame(1280, 720);
        const ViewInput input{.camera = shotFrame.camera, .width = 1280, .height = 720, .time = float(time),
                              .sampling = Sampling::temporal, .shot = shotFrame.number};
        const auto& packet = renderer.prepare(input);
        check(packet.opaque.size() == 1, "The moving object must stay visible");
        const auto& object = packet.instances.front();
        prior = project(packet.view.previousVP, object.previous);
        if (shot != 0) {
            check(shotFrame.number == shot && cameras.changed() != camera::Change::guess, cameras.why());
            check(!packet.view.reset, "A shift must preserve the temporal sequence");
            check(glm::distance(prior, drawn) < .001f, "History must still project to the last frame");
        }
        shot = shotFrame.number;
        drawn = project(packet.view.viewProjection, object.world);
    }
};

void flight() {
    Flight reference, shifted;
    constexpr std::array frames{.009f, .013f, .038f, .006f, .021f};
    for (unsigned i = 0; i < 150; ++i) {
        const float dt = frames[i % frames.size()];
        reference.frame(dt, false);
        shifted.frame(dt, true);
        check(glm::distance(reference.cameras.shown().eye, shifted.cameras.shown().eye + shifted.origin) < .003f,
              "Camera motion across the shift");
        check(glm::distance(reference.drawn, shifted.drawn) < .001f && glm::distance(reference.prior, shifted.prior) < .001f,
              "The rebased and continuous flights project to the same screen positions");
        const auto& a = reference.renderer.output().view;
        const auto& b = shifted.renderer.output().view;
        check(a.sample == b.sample && a.jitter == b.jitter && a.previousTime == b.previousTime, "Jitter and time are continuous");
    }
    check(shifted.origin.x == 4096, "The uneven flight must cross the origin threshold");
}

// The camera and shadow grids should have the same phase anywhere along a
// journey. Include a non-axial lens whose eye + forward loses precision.
void precision() {
    auto scene = makeScene();
    Renderer<> renderer(scene);
    ViewInput input{.camera = {{4096, 100, -2048}, glm::normalize(vec3(.3f, -.5f, -.8f)), .9f,
                                16.f / 9, .1f, 10000}, .width = 1920, .height = 1080, .sampling = Sampling::temporal};
    const auto first = renderer.prepare(input).view;
    const vec3 by{-4096, 0, 2048};
    shiftOrigin(by, input.camera, renderer);
    const auto& next = renderer.prepare(input).view;
    check(!next.reset && next.previousEye == input.camera.eye && next.clipAtEye == input.camera.projection()[3][2],
          "Relative projection must use the same lens and eye for both samples");
    for (int i = 0; i < 3; ++i)
        check(glm::distance(first.viewProjection[i], next.previousVP[i]) < 1e-6f,
              "A shift must not change the orientation of the lens");
    const vec3 sun = glm::normalize(vec3(.5f, 1, .35f)), at{2, 4, 8};
    for (const auto axis : {sun, shadows::detail::right(-sun)}) {
        const auto a = shadows::detail::snappedCenter(axis, at, .037f, {});
        const auto b = shadows::detail::snappedCenter(axis, at + by, .037f, by);
        check(std::abs(a - (b - glm::dot(axis, by))) < .0005f, "Sun shadows jumped across texels");
    }
}

void effects() {
    fx::World world;
    const std::array sources{fx::Source::point({2, 0, 3})};
    const auto emitter = world.play({.particlesPerSecond = 60}, {.source = sources});
    world.step();
    world.step();
    const auto first = world.particles().front();
    fx::Trail strip(3);
    for (int i = 0; i < 5; ++i)
        strip.push({{float(i), 0, 0}, double(i)});
    fx::TrailView view{.eye = {0, 0, 8}, .seconds = 4, .lifetime = 6};
    fx::Geometry mesh, later;
    strip.build(view, mesh);
    std::array<lights::Light, 2> lights{};
    lights[1].position = {3, 2, 1};
    shade::Capsule body{};
    body.a = {1, 2, 3};
    body.b = {1, 4, 3};
    const vec3 by{-1000, 2, 1024};
    shiftOrigin(by, world, strip, view.eye, lights, body);
    const auto& p = world.particles().front();
    check(p.previous == first.previous + by && p.position == first.position + by && p.velocity == first.velocity &&
              world.inspect(emitter).source[0].a == sources[0].a + by,
          "Particles, interpolation and emission sites all move together");
    strip.build(view, later);
    check(later.indices == mesh.indices && !later.indices.empty(), "The strip stays connected across ring wrap");
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        check(later.vertices[i].position == mesh.vertices[i].position + by && later.vertices[i].uv == mesh.vertices[i].uv,
              "Arc length and texture placement survive a shift");
    check(lights[1].position == vec3(3, 2, 1) + by && body.b - body.a == vec3(0, 2, 0) && body.a == vec3(1, 2, 3) + by,
          "Lamp and body shade are still attached");
}
} // namespace

int main() {
    try {
        validation();
        flight();
        precision();
        effects();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
