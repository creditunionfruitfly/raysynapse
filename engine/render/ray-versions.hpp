// SPDX-License-Identifier: MIT
#pragma once
// Which version of an animated mesh shadow rays meet. Every such mesh has a tree of its own that follows its pose, and a
// tree of a simpler version costs less of everything. What it gets wrong shows where the shadow falls, which can be much
// closer to the camera than the body. So the choice looks along the light, for as long as that stays in the picture.

#include "error-scale.hpp"
#include "scene.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
// Pixels that an error of a caster can cover in one view: on the caster and in its shadow.
class ShadowScale {
    ErrorScale scale;
    std::array<glm::dvec4, 6> planes{}; // Of the view. A point inside has no negative distance to any of them.
    glm::dvec3 eye{0};
    struct Light {
        glm::dvec3 place; // Towards the sun, or a lamp.
        double range;     // Of a lamp. Negative for the sun.
    };
    std::vector<Light> lights;
    static constexpr double REACH = 1e5; // As far as rays go.

    // The largest scale along a line on which the sphere and its error grow by `growth` a metre, inside the view.
    [[nodiscard]] double along(glm::dvec3 center, double radius, glm::dvec3 way, double length, double growth) const {
        double from = 0, to = length;
        for (const auto& plane : planes) {
            const double size = glm::length(glm::dvec3(plane)) * radius;
            const double here = glm::dot(plane, glm::dvec4(center, 1)) + size, change = glm::dot(glm::dvec3(plane), way) + size * growth;
            if (change > 0)
                from = (std::max)(from, -here / change);
            else if (change < 0)
                to = (std::min)(to, here / -change);
            else if (here < 0)
                return 0;
        }
        if (!(from <= to))
            return 0;
        // The error over the depth, both straight along the line, so it is largest at one of the ends.
        const auto at = [&](double s) {
            const double grown = 1 + growth * s, depth = scale.depth(center + way * s) - scale.spread() * radius * grown;
            return depth > 0 ? scale.unit() * grown / depth : std::numeric_limits<double>::infinity();
        };
        return (std::max)(at(from), at(to));
    }

  public:
    ShadowScale() = default;
    ShadowScale(const glm::mat4& viewProjection, glm::vec2 viewport, glm::vec3 from) : scale(viewProjection, viewport), eye(from) {
        const glm::dmat4 m = glm::transpose(glm::dmat4(viewProjection));
        planes = {m[3] + m[0], m[3] - m[0], m[3] + m[1], m[3] - m[1], m[2], m[3] - m[2]};
    }
    void sun(glm::vec3 towards) { lights.push_back({glm::normalize(glm::dvec3(towards)), -1}); }
    void lamp(glm::vec3 place, float range) { lights.push_back({glm::dvec3(place), range > 0 ? range : REACH}); }
    // Pixels that a metre covers in the picture where this box is closest to the camera, wherever the camera looks.
    [[nodiscard]] double metre(const Bounds& box) const {
        const glm::dvec3 center(box.center), half(box.half);
        const double away = scale.spread() > 0 ? scale.spread() * glm::distance(eye, glm::clamp(eye, center - half, center + half)) : 1;
        return away > 0 ? scale.unit() / away : std::numeric_limits<double>::infinity();
    }
    // For a unit of a mesh that lies in this box.
    [[nodiscard]] double pixels(const Bounds& box) const {
        const glm::dvec3 center(box.center);
        const double radius = glm::length(glm::dvec3(box.half));
        // What the camera does not see now, it may see after a turn. This changes with the distance alone.
        const double away = scale.spread() > 0 ? scale.spread() * (glm::distance(center, eye) - radius) : 1;
        double most = away > 0 ? scale.unit() / away : std::numeric_limits<double>::infinity();
        most = (std::max)(most, along(center, radius, glm::dvec3(0), 0, 0));
        for (const auto& light : lights) {
            if (light.range < 0) {
                most = (std::max)(most, along(center, radius, -light.place, REACH, 0));
                continue;
            }
            const auto way = center - light.place;
            const double length = glm::length(way);
            if (length - radius > light.range)
                continue;
            most = (std::max)(most, length > radius ? along(center, radius, way / length, (std::max)(light.range - length, 0.), 1 / length)
                                                    : std::numeric_limits<double>::infinity());
        }
        return most;
    }
};

// The versions of all animated draws, from frame to frame. A choice is an order: the tree has to be of that version in the
// frame that chose it. After a cut each has the version it needs at once. Otherwise a frame changes a few of them.
class RayVersions {
  public:
    static constexpr std::uint64_t BUDGET = 500'000; // Triangles of new trees in a frame, or one tree with more.
    // Share of the error that a caster allows. A simpler version has to stay below it, so a small step back and forth changes
    // nothing.
    static constexpr double SIMPLER = .75;
    // A mesh keeps every triangle where a metre covers more pixels than this. Light that grazes a surface shows there what a
    // version within a pixel gets wrong: thin lines of light, longer than the error by far.
    static constexpr double CLOSE = 215;
    // What a view needs counts a little less in each frame after it. So a view that draws every few frames, such as a
    // monitor in the scene, does not take turns with the others.
    static constexpr double FADE = .95;
    static constexpr double MOST = 4; // Times what is allowed. More counts as this much, so that it fades soon.

    struct Caster {
        std::uint32_t id = 0;              // From 0, for one draw after the other.
        std::span<const MeshLevel> levels; // Each simpler than the one before.
        std::uint32_t triangles = 0;       // Of the whole mesh.
        double pixels = 0;                 // ShadowScale::pixels, times the stretch of the mesh.
        double allowed = 1;                // Pixels that a version may be off. 0 for every triangle.
        double metre = 0;                  // ShadowScale::metre.
    };

  private:
    static constexpr std::uint8_t NEW = 255;
    struct Mesh {
        double need = 0;          // The largest scale of the views.
        double close = 0;         // The largest share of CLOSE.
        std::uint8_t level = NEW; // 0 is every triangle.
        bool seen = false;
    };
    struct Wish {
        double order;
        std::uint32_t caster;
        std::uint8_t level;
    };
    std::vector<Mesh> meshes;
    std::vector<Wish> wishes;
    std::vector<bool> drawn; // The pictures that this frame has drawn.
    std::uint64_t spent = 0;

    // Of what is allowed. Over 1 is too much.
    [[nodiscard]] static double off(const Caster& c, const Mesh& mesh, unsigned level) {
        const double error = level ? c.levels[level - 1].error : 0;
        return error > 0 ? (std::max)(error * mesh.need / c.allowed, mesh.close) : 0;
    }
    [[nodiscard]] static std::uint8_t simplest(const Caster& c, const Mesh& mesh, double share) {
        unsigned level = 0;
        while (c.allowed > 0 && level < c.levels.size() && level + 1 < NEW && off(c, mesh, level + 1) <= share)
            ++level;
        return std::uint8_t(level);
    }
    // Enough pixels for every triangle, and no more, so that it can fade from there.
    [[nodiscard]] static double enough(const Caster& c) {
        for (const auto& level : c.levels)
            if (level.error > 0)
                return MOST * c.allowed / level.error;
        return 0;
    }
    void next() {
        for (auto& mesh : meshes)
            mesh.need *= FADE, mesh.close *= FADE, mesh.level = std::exchange(mesh.seen, false) ? mesh.level : NEW;
        drawn.assign(drawn.size(), false);
        spent = 0;
    }

  public:
    // For one view. `picture` is FrameView::picture: a frame is over once a picture comes again. `cut`: nobody can compare
    // this one with the picture before.
    void choose(std::span<const Caster> casters, unsigned picture, bool cut) {
        if (drawn.size() <= picture)
            drawn.resize(std::size_t(picture) + 1);
        if (drawn[picture])
            next();
        drawn[picture] = true;
        wishes.clear();
        for (std::uint32_t i = 0; i < casters.size(); ++i) {
            const auto& c = casters[i];
            if (meshes.size() <= c.id)
                meshes.resize(std::size_t(c.id) + 1);
            auto& mesh = meshes[c.id];
            const bool fresh = mesh.level > c.levels.size() || !(c.allowed > 0);
            const double pixels = (std::min)(c.pixels, enough(c)), close = (std::min)(c.metre / CLOSE, MOST);
            mesh.need = fresh ? pixels : (std::max)(pixels, mesh.need);
            mesh.close = fresh ? close : (std::max)(close, mesh.close), mesh.seen = true;
            const auto goal = simplest(c, mesh, 1);
            const double wrong = fresh ? 0 : off(c, mesh, mesh.level);
            if (fresh || (cut && wrong > 1))
                mesh.level = goal;
            else if (wrong > 1)
                wishes.push_back({-wrong, i, goal});
            else if (const auto less = simplest(c, mesh, SIMPLER); less > mesh.level)
                wishes.push_back({1 / (1. + c.triangles), i, less});
        }
        // The worst first, then what saves most. The nearest first showed more: each of those takes its whole mesh, while the
        // others wait with trees that are off by more.
        std::ranges::sort(wishes, {}, [](const Wish& w) { return std::pair(w.order, w.caster); });
        for (const auto& w : wishes) {
            const auto& c = casters[w.caster];
            const std::uint64_t cost = w.level ? c.levels[w.level - 1].indexCount / 3 : c.triangles;
            if (spent && spent + cost > BUDGET)
                continue;
            spent += cost;
            meshes[c.id].level = w.level;
        }
    }
    // 0 is every triangle, and so is a draw that nobody chose for.
    [[nodiscard]] unsigned level(std::uint32_t id) const { return id < meshes.size() && meshes[id].level != NEW ? meshes[id].level : 0; }
};
} // namespace engine::render
