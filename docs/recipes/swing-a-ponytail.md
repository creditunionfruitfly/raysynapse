# Let hair and straps swing

Let a ponytail and a strap follow the body and stay out of it, with a little wind.

```cpp
#include "host/world.hpp"

#include <cmath>

// Once after the character is there. The names are the joints where each part starts.
inline void hangLooseParts(host::World& world, const host::Model& character) {
    world.stage.swing(character.object, {{.joint = "hair.1"},
                                         {.joint = "strap", .stiffness = 1.5f, .radius = .01f}});
}
// Every frame, for a breeze from the left that comes in gusts.
inline void blow(host::World& world, const host::Model& character, double time) {
    if (auto* swing = world.stage.swing(character.object))
        swing->wind({1.5f + std::sin(float(time) * 2.3f) + .5f * std::sin(float(time) * 5.1f), 0, 0});
}
```

## What you should see

The ponytail trails behind a runner, swings on when the character stops and rests on the back without sinking in.

## Likely mistakes

- **It throws and lists joints**: no joint has that name. The names are those of the bones in Blender.
- **Calling `swing` with parts every frame**: it starts again each time and never swings. Call it once.
- **It hangs like a rope**: raise `stiffness`. [What each setting does](https://raysynapse.com/docs/swinging-parts/).
