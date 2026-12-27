#pragma once
// Faces and swinging parts of the npm package, behind the calls of src/living.ts. living.cpp is built for size, like
// the cameras. Every call but the drafts takes a copy that has joints. The page checks that first.
#include "cameras.hpp"

#include <engine/stage/stage.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace package {
class Living : public Cameras {
  public:
    Living(engine::stage::Stage& scene, engine::gpu::Effects& look) : Cameras(scene, look), stage(scene) {}

    emscripten::val faceNames(double object) const;
    void faceSet(double object, const std::string& name, float amount, float seconds) { face(object).set(name, amount, seconds); }
    void faceClear(double object, float seconds) { face(object).clear(seconds); }
    float faceAmount(double object, const std::string& name) const { return face(object).amount(name); }
    bool faceHas(double object, const std::string& name) const { return face(object).has(name); }
    void faceLook(double object, float x, float y, float z) { face(object).look({x, y, z}); }
    void faceAhead(double object) { face(object).lookAhead(); }
    bool faceLooks(double object) const { return face(object).looking(); }
    void faceBlink(double object) { face(object).blink(); }
    Address faceMouth() const; // Fifteen shapes for faceSpeak().
    void faceSpeak(double object) { face(object).mouth(shapes); }
    Address faceBlinking(double object) const;
    Address faceGaze(double object) const;
    float faceSpeech(double object) const { return face(object).speech(); }
    void setFaceSpeech(double object, float amount) { face(object).speech(amount); }

    // A face of the caller's own: what the names say, then changes, then useFace().
    Address draftFace(double object); // struct FaceSetup.
    void faceExpression(const std::string& name, float blink, float gaze, float speech); // The next keys are its own.
    void faceKeys(unsigned list); // Or those of the lids, the gaze and the mouth, in the order of src/living.ts.
    void faceKey(const std::string& shape, float weight);
    void faceJoint(double object, unsigned which, const std::string& name); // Head, neck, eyes and jaw. "" is none.
    void useFace(double object);

    Address swingAt(unsigned count); // struct SwingPart.
    unsigned swing(double object, bool parts); // Those of swingAt(), or what the file says. Returns how many chains swing.
    Address swingWind(double object) const;
    void setSwingWind(double object, float x, float y, float z);
    void swingRest(double object);

  protected:
    std::uint64_t owner = 0; // Of every handle of this stage.

  private:
    engine::animation::Face& face(double object) const;
    engine::animation::Swing& swinging(double object) const;
    engine::stage::Object object(double id) const;

    engine::stage::Stage& stage;
    std::array<float, 15> shapes{};
    engine::animation::FaceSetup draft;
    std::vector<engine::animation::ExpressionPart>* keys = nullptr;
    std::vector<engine::animation::SwingPart> parts;
};
} // namespace package
