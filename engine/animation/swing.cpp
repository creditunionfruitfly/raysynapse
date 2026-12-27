#include "swing.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

// Each link is a stick with its weight at the end. The first one goes with the body. The ends keep their motion,
// fall, are pulled toward the pose, held together by the sticks and pushed out of the capsules. Then each joint
// turns so that its stick points at its end.
namespace engine::animation {
namespace {
constexpr float EARTH = 9.81f;
constexpr float AIR = 1.6f;     // Share of its speed in the air that hair loses in a second. It then falls at 6 m/s at most.
constexpr float STEP = 1.f / 120;
constexpr int MOST_STEPS = 12;  // A tenth of a second. A longer frame moves the parts by that much only.
constexpr float SETTLE = 1;     // Seconds that pass at once after a start or a jump.
constexpr float LEAP = 60;      // Metres a second. Faster than that it was put somewhere else.

bool finite(const glm::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
glm::vec3 unitOr(const glm::vec3& v, const glm::vec3& otherwise) {
    const float length = glm::length(v);
    return length > 1e-8f && std::isfinite(length) ? v / length : otherwise;
}
// The turn of a matrix without its scale. Good enough for the joints of a body, which scale evenly.
glm::quat turnOf(const glm::mat4& m) {
    const glm::vec3 x = unitOr(glm::vec3(m[0]), {1, 0, 0});
    const glm::vec3 y = unitOr(glm::vec3(m[1]) - x * glm::dot(x, glm::vec3(m[1])), {0, 1, 0});
    return glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))));
}
glm::quat between(const glm::vec3& from, const glm::vec3& to) {
    const float along = glm::dot(from, to);
    if (along > .9999999f)
        return {1, 0, 0, 0};
    if (along < -.9999999f) {
        const glm::vec3 side = std::abs(from.x) < .8f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        return glm::angleAxis(glm::pi<float>(), glm::normalize(glm::cross(from, side)));
    }
    const glm::vec3 axis = glm::cross(from, to);
    return glm::normalize(glm::quat(1 + along, axis.x, axis.y, axis.z));
}
glm::vec3 closest(const glm::vec3& a, const glm::vec3& b, const glm::vec3& p) {
    const glm::vec3 along = b - a;
    const float size = glm::dot(along, along);
    return size > 1e-12f ? a + along * glm::clamp(glm::dot(p - a, along) / size, 0.f, 1.f) : a;
}
float scaleOf(const glm::mat4& m) {
    return std::cbrt(std::abs(glm::determinant(glm::mat3(m))));
}
std::vector<glm::mat4> restWorlds(const Rig& rig) {
    std::vector<glm::mat4> out(rig.bones.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto& t = rig.bones[i].rest;
        glm::mat4 local = glm::mat4_cast(glm::normalize(t.rotation));
        for (int c = 0; c < 3; ++c)
            local[c] *= t.scale[c];
        local[3] = glm::vec4(t.translation, 1);
        out[i] = rig.bones[i].parent < 0 ? local : out[std::size_t(rig.bones[i].parent)] * local;
    }
    return out;
}
[[noreturn]] void refuse(const std::string& why) {
    throw std::invalid_argument("Swing: " + why);
}
std::string jointsOf(const Rig& rig) {
    std::string names;
    for (std::size_t i = 0; i < rig.bones.size() && i < 60; ++i)
        names += (i ? ", " : "") + rig.bones[i].name;
    return names + (rig.bones.size() > 60 ? " and more" : "");
}
int jointOf(const Rig& rig, const std::string& name) {
    const int bone = rig.bone(name);
    if (bone < 0)
        refuse("there is no joint \"" + name + "\". There are " + jointsOf(rig));
    return bone;
}
// The joints below each joint that belong to these parts, themselves included.
std::vector<bool> loose(const Rig& rig, std::span<const SwingPart> parts) {
    std::vector<bool> out(rig.bones.size());
    for (const auto& part : parts)
        out[std::size_t(jointOf(rig, part.joint))] = true;
    for (std::size_t i = 0; i < out.size(); ++i)
        if (rig.bones[i].parent >= 0 && out[std::size_t(rig.bones[i].parent)])
            out[i] = true;
    return out;
}
// Where the last joint of a part ends: through the middle of what it moves. Without a mesh it goes on as the one before.
glm::vec3 tipOf(const Rig& rig, const std::vector<glm::mat4>& world, std::uint32_t bone) {
    glm::vec3 sum(0);
    float weight = 0;
    for (std::size_t i = 0; i < rig.influences.size(); ++i)
        for (std::size_t k = 0; k < 8; ++k) {
            const float w = rig.influences[i].weights[k];
            if (!(w > 0) || rig.bindings[rig.influences[i].bindings[k]].bone != bone)
                continue;
            sum += w * glm::vec3(rig.bindings[rig.influences[i].bindings[k]].inverseBind * glm::vec4(rig.vertices[i].position, 1));
            weight += w;
        }
    const float scale = std::max(scaleOf(world[bone]), 1e-9f);
    if (weight > 0 && glm::length(sum / weight) * scale > .002f)
        return 1.5f * sum / weight;
    const int above = rig.bones[bone].parent;
    const glm::vec3 from(world[bone][3]), before = above < 0 ? glm::vec3(0) : glm::vec3(world[std::size_t(above)][3]);
    const float length = std::max(glm::distance(from, before), .01f);
    return glm::vec3(glm::inverse(world[bone]) * glm::vec4(from + length * unitOr(from - before, {0, -1, 0}), 1));
}
} // namespace

std::vector<std::uint32_t> bodyTriangles(const Rig& rig, std::span<const std::uint32_t> triangles, std::span<const SwingPart> parts) {
    const auto swings = loose(rig, parts);
    std::vector<bool> moved(rig.vertices.size());
    for (std::size_t i = 0; i < moved.size() && i < rig.influences.size(); ++i) {
        float share = 0;
        for (std::size_t k = 0; k < 8; ++k)
            if (rig.influences[i].weights[k] > 0 && swings[rig.bindings[rig.influences[i].bindings[k]].bone])
                share += rig.influences[i].weights[k];
        moved[i] = share > .25f;
    }
    std::vector<std::uint32_t> out;
    out.reserve(triangles.size());
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        const auto corners = triangles.subspan(i, 3);
        if (std::ranges::all_of(corners, [&](auto v) { return v < moved.size() && !moved[v]; }))
            out.insert(out.end(), corners.begin(), corners.end());
    }
    return out;
}

SwingSetup makeSwing(const Rig& rig, std::span<const SwingPart> parts, std::span<const Limb> body) {
    SwingSetup out;
    const auto swings = loose(rig, parts);
    for (const auto& limb : body)
        if (limb.bone < swings.size() && !swings[limb.bone])
            out.bodies.push_back({limb.bone, limb.a, limb.b, limb.radius});
    std::vector<std::uint32_t> all(out.bodies.size());
    for (std::uint32_t i = 0; i < all.size(); ++i)
        all[i] = i;
    std::vector<bool> taken(rig.bones.size());
    const auto world = restWorlds(rig);
    for (const auto& part : parts) {
        if (!(part.stiffness >= 0 && part.stiffness <= 1000) || !(part.drag >= 0 && part.drag <= 1) || !(std::abs(part.gravity) <= 100) ||
            !(part.radius >= 0 && part.radius <= 100) || !(part.limit >= 0))
            refuse("\"" + part.joint + "\" needs a stiffness, radius and limit from 0, a drag from 0 to 1 and finite numbers");
        std::vector<std::uint32_t> starts{std::uint32_t(jointOf(rig, part.joint))};
        while (!starts.empty()) {
            SwingChain chain;
            std::uint32_t at = starts.back();
            starts.pop_back();
            chain.name = rig.bones[at].name;
            if (part.collides)
                chain.bodies = all;
            for (;;) {
                if (taken[at])
                    refuse("\"" + rig.bones[at].name + "\" belongs to two parts. Name only the joint where a part starts");
                taken[at] = true;
                chain.joints.push_back({at, part.stiffness, part.drag, part.gravity, part.radius, part.limit});
                std::uint32_t next = 0;
                for (std::uint32_t i = at + 1; i < rig.bones.size(); ++i)
                    if (rig.bones[i].parent == int(at)) {
                        if (next)
                            starts.push_back(i);
                        else
                            next = i;
                    }
                if (!next)
                    break;
                at = next;
            }
            chain.tip = tipOf(rig, world, at);
            out.chains.push_back(std::move(chain));
        }
    }
    return out;
}

Swing::Swing(const Rig& rig, const SwingSetup& setup) {
    const auto world = restWorlds(rig);
    parents_.reserve(rig.bones.size());
    for (const auto& bone : rig.bones)
        parents_.push_back(bone.parent);
    for (const auto& body : setup.bodies) {
        if (body.bone >= rig.bones.size() || !finite(body.a) || !finite(body.b) || !(body.radius >= 0) || !std::isfinite(body.radius))
            refuse("a body has no joint of the rig or is not finite");
        bodies_.push_back({.shape = body});
    }
    for (const auto& source : setup.chains) {
        Chain chain;
        const auto count = source.joints.size();
        const bool tipped = source.tip != glm::vec3(0);
        if (count + tipped < 2 || !count)
            refuse("\"" + source.name + "\" needs two joints, or one with a tip");
        if (!finite(source.tip))
            refuse("\"" + source.name + "\" has a tip that is not finite");
        for (const auto body : source.bodies)
            if (body >= setup.bodies.size())
                refuse("\"" + source.name + "\" names a body that does not exist");
        for (std::size_t i = 0; i < count; ++i) {
            const auto& joint = source.joints[i];
            if (joint.bone >= rig.bones.size())
                refuse("\"" + source.name + "\" names a joint that does not exist");
            if (!(joint.stiffness >= 0) || !(joint.drag >= 0 && joint.drag <= 1) || !(joint.radius >= 0) || !(joint.limit >= 0) || !std::isfinite(joint.stiffness) ||
                !std::isfinite(joint.gravity) || !std::isfinite(joint.radius) || !finite(joint.down))
                refuse("\"" + rig.bones[joint.bone].name + "\" has a number out of range");
            if (!i)
                continue;
            int above = int(joint.bone);
            const int before = int(source.joints[i - 1].bone);
            while (above > before)
                above = parents_[std::size_t(above)];
            if (above != before || joint.bone == source.joints[i - 1].bone)
                refuse("\"" + rig.bones[joint.bone].name + "\" does not stand below \"" + rig.bones[std::size_t(before)].name + "\"");
        }
        chain.base = parents_[source.joints[0].bone];
        chain.tip = source.tip;
        chain.anchored = source.anchored;
        chain.bodies = source.bodies;
        const auto links = tipped ? count : count - 1;
        if (!tipped)
            chain.last = int(source.joints.back().bone);
        const glm::quat base = chain.base < 0 ? glm::quat(1, 0, 0, 0) : turnOf(world[std::size_t(chain.base)]);
        std::vector<glm::vec3> ways;
        for (std::size_t i = 0; i < links; ++i) {
            const auto& joint = source.joints[i];
            Link link;
            link.bone = joint.bone;
            link.stiffness = joint.stiffness * EARTH;
            // As a rate, so that it does not depend on how often a frame comes.
            link.drag = joint.drag < 1 ? -std::log(1 - std::min(joint.drag, .9999f)) * 60 : 1e4f;
            link.radius = joint.radius;
            link.limit = joint.limit;
            link.pull = joint.gravity * EARTH * joint.down;
            link.firstReach = std::uint32_t(reach_.size());
            // Hair starts inside the capsule of the head. What touches a body in the shape that was modelled may
            // stay as deep as it is there.
            const auto& at = world[joint.bone];
            const glm::vec3 end = i + 1 < count ? glm::vec3(world[source.joints[i + 1].bone][3]) : glm::vec3(at * glm::vec4(source.tip, 1));
            ways.push_back(unitOr(end - glm::vec3(at[3]), {0, -1, 0}));
            for (const auto id : chain.bodies) {
                const auto& body = setup.bodies[id];
                const auto& m = world[body.bone];
                const float gap = glm::distance(end, closest(glm::vec3(m * glm::vec4(body.a, 1)), glm::vec3(m * glm::vec4(body.b, 1)), end));
                reach_.push_back(source.shaped ? std::min(joint.radius, gap - body.radius) : joint.radius);
            }
            chain.links.push_back(link);
        }
        // What holds the modelled shape up against gravity. All that pulls at the ends from one link on has to point
        // along that link, or it would turn. Hair that hangs needs nothing, an ear that stands up needs all of it.
        glm::vec3 load(0), held(0);
        for (std::size_t i = links; source.shaped && i-- > 0;) {
            auto& link = chain.links[i];
            const glm::vec3 own = link.stiffness * ways[i] + link.pull;
            load += own;
            const glm::vec3 along = ways[i] * std::max(glm::dot(load, ways[i]), .25f * link.stiffness * float(links - i) + .01f);
            link.support = glm::conjugate(base) * (along - held - own);
            held = load = along;
        }
        chains_.push_back(std::move(chain));
    }
    // A chain that hangs from another one comes after it.
    std::ranges::stable_sort(chains_, {}, [](const Chain& c) { return c.links[0].bone; });
    for (auto& chain : chains_)
        for (const auto& other : chains_)
            for (int above = other.base; above >= 0; above = parents_[std::size_t(above)])
                chain.feeds |= &other != &chain && std::ranges::any_of(chain.links, [&](const Link& l) { return int(l.bone) == above; });
}

void Swing::wind(const glm::vec3& metresPerSecond) {
    if (!finite(metresPerSecond))
        refuse("wind needs finite numbers");
    wind_ = metresPerSecond;
}

void Swing::move(Chain& chain, const glm::mat4& base, float placed, float seconds, bool still) {
    const float scale = scaleOf(base);
    if (!(scale > 1e-9f))
        return;
    // The frame of the base without its scale. It may be mirrored, which is fine for directions.
    const auto unscaled = [&](const glm::mat4& m) {
        const float inverse = 1 / std::max(scaleOf(m), 1e-9f);
        return glm::mat4(glm::vec4(glm::vec3(m[0]) * inverse, 0), glm::vec4(glm::vec3(m[1]) * inverse, 0), glm::vec4(glm::vec3(m[2]) * inverse, 0), m[3]);
    };
    const glm::mat4 now = unscaled(base);
    const bool leapt = glm::distance(glm::vec3(now[3]), glm::vec3(chain.before[3])) > LEAP * std::max(seconds, STEP);
    if (still || leapt) {
        // Take the parts along as they hang.
        const glm::mat4 along = now * glm::inverse(chain.before);
        for (auto& link : chain.links) {
            link.end = glm::vec3(along * glm::vec4(link.end, 1));
            link.speed = still ? glm::vec3(0) : glm::mat3(along) * link.speed;
        }
        chain.before = now;
    }
    // Parts that gravity bends come to rest before anyone sees them.
    const float time = still ? SETTLE : std::min(seconds, STEP * MOST_STEPS);
    const int steps = still ? int(SETTLE / STEP) : std::clamp(int(std::ceil(time / STEP - .01f)), 1, MOST_STEPS);
    const float h = time / float(steps);
    const glm::mat4 before = chain.before;
    const auto count = chain.links.size();
    glm::mat4 last = before;
    if (still) {
        glm::quat turn(1, 0, 0, 0);
        glm::vec3 from = glm::vec3(now[3]) + glm::mat3(now) * chain.links[0].offset * scale;
        for (auto& link : chain.links) {
            turn = turn * link.turn;
            link.end = from += glm::mat3(now) * (turn * link.axis) * link.length * scale;
        }
    }
    // Turn each joint so that its link points at its end.
    const auto follow = [&](const glm::mat4& frame, auto&& each) {
        const glm::mat3 back = glm::transpose(glm::mat3(frame));
        glm::quat turn(1, 0, 0, 0);
        glm::vec3 from = glm::vec3(frame[3]) + glm::mat3(frame) * chain.links[0].offset * scale;
        for (auto& link : chain.links) {
            turn = turn * link.turn;
            const glm::vec3 own = turn * link.axis;
            each(link, own);
            turn = between(own, unitOr(back * (link.end - from), own)) * turn;
            link.own = turn;
            from = link.end;
        }
    };
    for (int step = 1; step <= steps && h > 0; ++step) {
        const float f = float(step) / float(steps);
        glm::mat4 frame = now;
        if (step < steps) {
            for (int c = 0; c < 3; ++c)
                frame[c] = glm::vec4(unitOr(glm::mix(glm::vec3(before[c]), glm::vec3(now[c]), f), glm::vec3(now[c])), 0);
            frame[3] = glm::mix(before[3], now[3], f);
        }
        const glm::mat3 axes(frame);
        const glm::mat3 lastBack = glm::transpose(glm::mat3(last));
        const glm::vec3 root = glm::vec3(frame[3]) + axes * chain.links[0].offset * scale;
        follow(last, [&](Link& link, const glm::vec3& own) {
            link.way = axes * own;
            // What the end does if it goes along with the body.
            const glm::vec3 along = chain.anchored ? (axes * (lastBack * (link.end - glm::vec3(last[3]))) + glm::vec3(frame[3]) - link.end) / h : glm::vec3(0);
            glm::vec3 speed = along + (link.speed - along) * std::exp(-link.drag * h);
            if (chain.anchored)
                speed += (wind_ - speed) * (1 - std::exp(-AIR * h));
            else
                speed += wind_ * AIR * h;
            speed += (link.stiffness * link.way + link.pull + axes * link.support) * h;
            link.next = link.end + speed * h;
        });
        // The links pull on each other. All of those pulls at once: a chain gives three unknowns in each row, so one
        // pass down and one up solve it. Moving one link after the other instead would add speed from nowhere.
        for (int round = 0; round < 2; ++round) {
            float above = 0, pull = 0;
            glm::vec3 from = root, way(0);
            for (std::size_t i = 0; i < count; ++i) {
                auto& link = chain.links[i];
                const glm::vec3 stretched = link.next - from, along = unitOr(stretched, link.way);
                const float side = i ? -glm::dot(way, along) : 0;
                const float pivot = (i ? 2.f : 1.f) - side * above;
                above = i + 1 < count ? -1 / pivot : 0; // Times the cosine to the next link, once it is known.
                pull = (glm::length(stretched) - link.length * scale - side * pull) / pivot;
                link.along = along, link.above = above, link.tension = pull;
                if (i + 1 < count)
                    above *= glm::dot(along, unitOr(chain.links[i + 1].next - link.next, chain.links[i + 1].way)), link.above = above;
                from = link.next, way = along;
            }
            for (std::size_t i = count; i-- > 0;)
                if (i + 1 < count)
                    chain.links[i].tension -= chain.links[i].above * chain.links[i + 1].tension;
            for (std::size_t i = 0; i < count; ++i) {
                auto& link = chain.links[i];
                link.next -= link.along * link.tension;
                if (i + 1 < count)
                    link.next += chain.links[i + 1].along * chain.links[i + 1].tension;
            }
        }
        glm::vec3 from = root;
        for (auto& link : chain.links) {
            const float length = link.length * scale;
            glm::vec3 end = from + unitOr(link.next - from, link.way) * length;
            for (int round = 0; round < 3; ++round) {
                bool touched = false;
                for (std::size_t k = 0; k < chain.bodies.size(); ++k) {
                    const auto& body = bodies_[chain.bodies[k]];
                    const float reach = body.radius + reach_[link.firstReach + k] * placed;
                    const glm::vec3 centre = closest(glm::mix(body.a[0], body.a[1], f), glm::mix(body.b[0], body.b[1], f), end);
                    const glm::vec3 out = end - centre;
                    if (reach <= 0 || glm::dot(out, out) >= reach * reach)
                        continue;
                    end = from + unitOr(centre + unitOr(out, link.way) * reach - from, link.way) * length;
                    touched = true;
                }
                if (!touched)
                    break;
            }
            if (link.limit < glm::pi<float>() && length > 0) {
                const glm::vec3 way = (end - from) / length;
                if (std::acos(glm::clamp(glm::dot(way, link.way), -1.f, 1.f)) > link.limit)
                    end = from + (link.way * std::cos(link.limit) + unitOr(way - link.way * glm::dot(way, link.way), glm::vec3(0)) * std::sin(link.limit)) * length;
            }
            link.speed = (end - link.end) / h;
            link.end = from = end;
        }
        last = frame;
    }
    follow(now, [](Link&, const glm::vec3&) {});
    chain.before = now;
}

void Swing::apply(Player& player, const Frame& frame) {
    const auto locals = player.locals();
    if (chains_.empty() || locals.size() != parents_.size() || !std::isfinite(frame.seconds) || frame.seconds < 0)
        return;
    const bool still = std::exchange(fresh_, false) || frame.jumped;
    const float placed = scaleOf(frame.at);
    for (auto& body : bodies_) {
        const glm::mat4 at = frame.at * player.joints()[body.shape.bone];
        body.a[0] = body.a[1], body.b[0] = body.b[1];
        body.a[1] = glm::vec3(at * glm::vec4(body.shape.a, 1)), body.b[1] = glm::vec3(at * glm::vec4(body.shape.b, 1));
        body.radius = body.shape.radius * placed;
        if (still || glm::distance(body.a[0], body.a[1]) > LEAP * std::max(frame.seconds, STEP))
            body.a[0] = body.a[1], body.b[0] = body.b[1];
    }
    const auto write = [&](std::size_t first, std::size_t end) {
        (void)player.amend([&](std::span<Transform> out, std::span<float>) {
            for (std::size_t i = first; i < end; ++i) {
                const auto& chain = chains_[i];
                glm::quat above(1, 0, 0, 0); // Of the link before, as it was turned.
                for (const auto& link : chain.links) {
                    // link.turn is the way from the link before, over joints between them, to this one as the pose has it.
                    const auto rotation = glm::normalize(out[link.bone].rotation);
                    const auto parent = above * link.turn * glm::conjugate(rotation);
                    out[link.bone].rotation = glm::normalize(glm::conjugate(parent) * link.own);
                    above = link.own;
                }
            }
        });
    };
    std::size_t waiting = 0;
    for (std::size_t i = 0; i < chains_.size(); ++i) {
        auto& chain = chains_[i];
        const auto joints = player.joints();
        const glm::mat4 root = chain.base < 0 ? glm::mat4(1) : joints[std::size_t(chain.base)];
        const float scale = std::max(scaleOf(root), 1e-9f);
        glm::quat before = turnOf(root);
        glm::vec3 end(root[3]);
        for (std::size_t k = 0; k < chain.links.size(); ++k) {
            auto& link = chain.links[k];
            const auto& at = joints[link.bone];
            const glm::quat own = turnOf(at);
            const glm::vec3 from(at[3]);
            const int next = k + 1 < chain.links.size() ? int(chain.links[k + 1].bone) : chain.last;
            const glm::vec3 to = next >= 0 ? glm::vec3(joints[std::size_t(next)][3]) : glm::vec3(at * glm::vec4(chain.tip, 1));
            link.turn = glm::normalize(glm::conjugate(before) * own);
            // From the end of the link before. It is nothing where the joint sits there, as nearly always.
            link.offset = glm::conjugate(before) * (from - end) / scale;
            const float length = glm::distance(from, to);
            link.axis = glm::conjugate(own) * unitOr(to - from, own * glm::vec3(0, 1, 0));
            link.length = length / scale;
            before = own, end = to;
        }
        move(chain, frame.at * root, placed, frame.seconds, still);
        if (chain.feeds)
            write(waiting, i + 1), waiting = i + 1;
    }
    write(waiting, chains_.size());
}
} // namespace engine::animation
