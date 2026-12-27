#pragma once
// Loose parts that swing: a ponytail, ears, a tail, straps, earrings. Name the joint where one starts and it
// follows the body, hangs, streams behind a runner and stays out of the body.
//
//     stage.swing(hero, {{.joint = "hair.1"}, {.joint = "strap", .stiffness = 1.5f}});
//
// With Stage that is all: every update moves them. Without it, make a Swing for each character and call apply()
// after the clip, the graph and IK, and before the skin. The parts need joints of their own, each below the one
// before it. This is a cheap picture of hair and straps, not physics: nothing in the world is pushed by them.
// See docs/swinging-parts.md.

#include "animation.hpp"
#include "limbs.hpp"

#include <initializer_list>

namespace engine::animation {
// One loose part, from the joint where it starts down to its last joint.
struct SwingPart {
    std::string joint{};
    float stiffness = .6f; // Pull back to its own pose, in times its weight. 0 hangs freely, 5 hardly moves.
    float drag = .12f;     // The share of its swing that it loses in a 60th of a second, 0 to 1.
    float gravity = 1;     // 1 is as on earth.
    float radius = .015f;  // Metres that it keeps from the body.
    float limit = glm::pi<float>(); // The most each joint bends away from its own pose, in radians.
    bool collides = true;  // Stay out of the body.
    bool operator==(const SwingPart&) const = default;
};

// Chains for these parts, over the capsules of the body: fitLimbs(rig, bodyTriangles(rig, triangles, parts)). Where
// a joint has several below it, each of them goes on as a part of its own. Throws std::invalid_argument, naming the
// joints that exist, for a joint that the rig does not have, and for numbers out of range.
[[nodiscard]] SwingSetup makeSwing(const Rig& rig, std::span<const SwingPart> parts, std::span<const Limb> body = {});
// The triangles that none of the parts move, so that a capsule around the head leaves out the ponytail.
[[nodiscard]] std::vector<std::uint32_t> bodyTriangles(const Rig& rig, std::span<const std::uint32_t> triangles, std::span<const SwingPart> parts);

class Swing final : public Finish {
  public:
    // Rig::swing holds what the model file says, for example a VRM avatar. Copies what it needs and allocates here
    // only. Throws std::invalid_argument for a setup that does not fit the rig.
    explicit Swing(const Rig& rig) : Swing(rig, rig.swing) {}
    Swing(const Rig& rig, const SwingSetup& setup);

    // Moving air, in metres a second along the axes of the world. Vary it a little for gusts.
    void wind(const glm::vec3& metresPerSecond);
    [[nodiscard]] const glm::vec3& wind() const { return wind_; }
    // Forget all motion. The parts continue from their own pose.
    void rest() { fresh_ = true; }
    [[nodiscard]] std::size_t chains() const { return chains_.size(); }

    void apply(Player& player, const Frame& frame) override;

  private:
    struct Link {
        std::uint32_t bone = 0;
        float stiffness = 0, drag = 0, radius = 0, limit = 0;
        glm::vec3 pull{0};     // Gravity, in metres a second squared.
        glm::vec3 support{0};  // What keeps the modelled shape against it, in the space of the base.
        std::uint32_t firstReach = 0; // In reach_, one for each body of the chain.
        // Of this frame, in the space of the base.
        glm::quat turn{1, 0, 0, 0}, own{1, 0, 0, 0}; // From the link before, and as the pose has it below its parent.
        glm::vec3 axis{0, 1, 0}, offset{0}; // Toward its end. The offset counts for the first link only.
        float length = 0;
        // Of the end of the link, in the world.
        glm::vec3 end{0}, speed{0};
        // Of one step.
        glm::vec3 next{0}, way{0, 1, 0}, along{0, 1, 0};
        float above = 0, tension = 0;
    };
    struct Chain {
        std::vector<Link> links;
        std::vector<std::uint32_t> bodies;
        int base = -1;  // Joint that carries it. -1: the character itself.
        int last = -1;  // Joint at the end of the last link, or none with a tip.
        glm::vec3 tip{0};
        bool anchored = true;
        bool feeds = false; // A later chain hangs from this one.
        glm::mat4 before{1};
    };
    struct Body {
        SwingBody shape;
        glm::vec3 a[2]{}, b[2]{}; // Before and now, in the world.
        float radius = 0;
    };
    std::vector<Chain> chains_;
    std::vector<Body> bodies_;
    std::vector<float> reach_;
    std::vector<int> parents_;
    glm::vec3 wind_{0};
    bool fresh_ = true;
    void move(Chain& chain, const glm::mat4& base, float placed, float seconds, bool still);
};
} // namespace engine::animation
