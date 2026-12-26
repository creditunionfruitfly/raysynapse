#pragma once
// A face that lives: expressions that come and go, blinks, eyes that look at something and never stand quite
// still, a head that follows them, and a mouth that speaks.
//
//     auto* face = stage.face(hero);
//     face->set("happy", .7f);        // An expression of the file, a shape key, or both sides: "mouthSmile".
//     face->look(player.eyes);        // A place in the world. lookAhead() lets go.
//     face->mouth(sounds.mouth(voice)); // Every frame while somebody speaks.
//
// With Stage that is all: every update moves the face on top of the clip or graph that plays. Without it, call
// apply() after those and before the skin. The model brings the shape keys. findFace() knows the names of Apple's
// ARKit, of VRM avatars and of the usual 15 mouth shapes, and finds eyes, head and neck by the names of joints.
// See docs/faces.md.

#include "animation.hpp"

#include <optional>

namespace engine::animation {
// The mouth shapes that speech is made of, in the order that most tools use.
inline constexpr std::array<std::string_view, 15> MOUTH_SHAPES{"sil", "PP", "FF", "TH", "DD", "kk", "CH", "SS", "nn", "RR", "aa", "E", "ih", "oh", "ou"};

struct Blinking {
    float every = 4;     // Seconds between two, on average. 0 is never.
    float close = .075f; // Seconds that the lids take to fall, stay shut and rise.
    float shut = .035f;
    float open = .17f;
    float twice = .12f;  // The share of blinks that come as two.
};
struct Gaze {
    float alone = glm::radians(8.f);  // The eyes turn this far before the head helps.
    float share = .8f;                // Of the rest, what neck and head take over. 0 keeps the head still.
    float side = glm::radians(65.f);  // The most the head turns to a side, and up or down.
    float tilt = glm::radians(30.f);
    float seconds = .45f;             // That the head needs for it. The eyes are there first.
    float restless = 1;               // How much the eyes wander over what they look at. 0 is a stare.
    float lost = glm::radians(115.f); // Further round than this the character looks ahead again.
};

// What a face is made of. findFace() fills it in. Change what it got wrong, or start from an empty one.
struct FaceSetup {
    std::vector<Expression> expressions; // What set() knows by name, besides the shape keys.
    int head = -1, neck = -1, leftEye = -1, rightEye = -1, jaw = -1; // Rig::bone(name). -1 is none. Left is the character's own.
    std::vector<ExpressionPart> blinkLeft, blinkRight;
    // Shape keys for eyes, or only their lids, that look toward the nose, away from it, up and down.
    std::array<std::vector<ExpressionPart>, 4> lookLeft, lookRight;
    std::array<GazeRange, 4> range{};
    std::array<std::vector<ExpressionPart>, 15> mouth; // In the order of MOUTH_SHAPES.
    float jawOpen = glm::radians(17.f);  // Turn of the jaw joint for the widest mouth, where no shape key opens it.
    float speech = 1; // How far the mouth moves for the same words. .7 mumbles, 1.3 is clear from far away.
    Blinking blink{};
    Gaze gaze{};
    glm::vec3 forward{0, 0, 1}, up{0, 1, 0}; // Of the model.
    std::uint32_t seed = 1; // Of blinks and small eye movements. The same seed does the same.
};
[[nodiscard]] FaceSetup findFace(const Rig& rig);

class Face final : public Finish {
  public:
    // Copies what it needs of the rig and allocates here only. Throws std::invalid_argument for a shape key or a
    // joint that the rig does not have.
    explicit Face(const Rig& rig) : Face(rig, findFace(rig)) {}
    Face(const Rig& rig, FaceSetup setup);

    // Show an expression, or a shape key, this much: 0 is not at all, 1 is fully. It takes `seconds` to get there
    // and stays until it is set again. A name without its side, such as "mouthSmile", moves left and right.
    // Throws std::invalid_argument naming the ones that exist.
    void set(std::string_view name, float amount, float seconds = .25f);
    void clear(float seconds = .25f); // All of them back to 0.
    [[nodiscard]] float amount(std::string_view name) const; // How much of it shows now.
    [[nodiscard]] bool has(std::string_view name) const { return find(name) >= 0; }
    [[nodiscard]] std::vector<std::string> names() const; // Expressions first, then the shape keys.

    // Look at a place in the world. Call it every frame for something that moves.
    void look(const glm::vec3& at);
    void lookAhead(); // At nothing. The eyes wander a little.
    [[nodiscard]] bool looking() const { return target_.has_value(); }
    void blink();     // Now, besides the blinks that come by themselves.
    // Speak: how much of each of MOUTH_SHAPES, 0 to 1. Call it every frame. The mouth closes when the calls end.
    void mouth(std::span<const float> shapes);

    // Blinks, gaze and speech may change while the game runs. The rest is fixed.
    [[nodiscard]] Blinking& blinking() { return setup_.blink; }
    [[nodiscard]] Gaze& gaze() { return setup_.gaze; }
    void speech(float amount) { setup_.speech = amount; }
    [[nodiscard]] float speech() const { return setup_.speech; }

    void apply(Player& player, const Frame& frame) override;

  private:
    struct Key {
        std::uint32_t morph;
        float weight;
    };
    using Keys = std::vector<Key>;
    struct Look { // An expression, or a shape key by its own name.
        std::string name;
        Keys keys;
        float blink = 1, gaze = 1, speech = 1;
        float shown = 0, from = 0, to = 0, seconds = 0, passed = 0;
    };
    struct Eye {
        int bone = -1;
        glm::vec3 centre{0};  // Between the lids, in the space of the head.
        glm::mat3 rest{1};    // Turns the axes of the model into those of the joint at rest.
        std::array<Keys, 4> look;
        Keys lids;
        glm::vec2 shown{0}, off{0}; // Angles to the left and up. What is left of the last jump.
    };
    FaceSetup setup_;
    std::vector<Look> looks_;
    std::array<Eye, 2> eyes_;
    std::array<Keys, 15> mouth_;
    std::array<float, 15> spoken_{}, wanted_{};
    glm::quat headRest_{1, 0, 0, 0}, jawAxis_{1, 0, 0, 0};
    glm::mat3 axes_{1}; // Left, up and forward of the model as columns.
    std::vector<float> added_;
    std::vector<int> parents_;
    std::optional<glm::vec3> target_;
    glm::vec2 head_{0}, headSpeed_{0}; // Angles to the left and up that the head has turned.
    glm::vec2 wander_{0};              // Of the eyes over what they look at, in metres.
    float fixed_ = 0;                  // Seconds until the eyes go on.
    float jump_ = 1, jumpSeconds_ = .03f; // How far the last jump of the eyes has come.
    glm::vec2 aimed_{0};
    float blinkIn_ = 2, blinkAt_ = -1;
    bool again_ = false, speaking_ = false, fresh_ = true, eyeKeysTurn_ = false;
    std::uint64_t random_;

    [[nodiscard]] int find(std::string_view name) const;
    [[nodiscard]] Keys keys(const Rig& rig, const std::vector<ExpressionPart>& parts) const;
    float chance();
    float lids(float seconds);
    void turnHead(Player& player, const Frame& frame, float amount);
    void turnEyes(Player& player, const Frame& frame, float amount);
};
} // namespace engine::animation
