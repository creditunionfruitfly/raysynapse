# Give a character a living face

Let a character blink, look at the player who comes near and smile, whatever its body plays.

```cpp
#include "host/world.hpp"

// Call it every frame before world.animate(seconds). `eyes` is where the player looks from.
inline void greetPlayer(host::World& world, const host::Model& character, glm::vec3 eyes) {
    auto* face = world.stage.face(character.object); // The first call makes it, and it blinks from then on.
    if (!face) return; // A model without joints.
    const glm::vec3 feet(world.stage.where(character.object)[3]);
    const bool near = glm::distance(feet, eyes) < 4;
    if (near) face->look(eyes);
    else face->lookAhead();
    // An expression of a VRM avatar, or the ARKit shape keys on both sides.
    for (const char* smile : {"happy", "mouthSmile"})
        if (face->has(smile)) {
            face->set(smile, near ? .7f : 0, .5f);
            break;
        }
}
```

## What you should see

The character blinks every few seconds. Come closer than four metres and its eyes find you first, then its head turns and it smiles. Walk away and it looks ahead again.

## Likely mistakes

- **Nothing moves with the robot of the starter**: it has no shape keys. Use a model with a face, such as a `.vrm` avatar. [Which names work](https://raysynapse.com/docs/faces/#models-that-work-at-once).
- **A name that does not exist**: `set` throws and lists the names there are. Ask `has` first when models differ.
