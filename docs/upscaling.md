# Upscaling

Draw a smaller scene and rebuild it at the screen’s size to save drawing work. Menus and text stay sharp. Choose a mode and see which technique draws. This experimental option is off by default; the game keeps its existing picture until you enable it.

## Turn it on

### In the starter

In your game’s `CMakeLists.txt`, change `GAME_UPSCALING` from `OFF` to `ON`. Run `./dev --web --clean` for the browser or `./dev --clean` on Windows. The clean build applies the changed setting. The menu gains a mode and technique, starting at Off. See [the starter](../examples/starter/README.md).

### In your C++ loop

Use a photometric raster `Pipeline`. Enable device, assets and animation when adding `engine/`; link `engine::device` and `engine::stage`. Stage upscaling after your other camera and material groups:

```cmake
engine_stage_pipeline(game)
engine_stage_photometric(game)
engine_stage_output(game)
engine_stage_upscaling(game)
```

```cpp
#include <engine/device/pipeline.hpp>
#include <engine/stage/stage.hpp>

// stage, config, view, light and effects belong to your game.
engine::gpu::Quality q{.photometric = true};
q.outputPass = true;
q.upscale = engine::gpu::Upscale{}; // Prepared, starting Off.
engine::gpu::Pipeline pipeline(stage.scene(), config, q);
pipeline.setUpscale({.mode = engine::gpu::UpscaleMode::quality});

// After the game's edits and animation, before each draw:
(void)stage.sync(pipeline);
view.sampling = engine::render::Sampling::temporal;
pipeline.draw(view, light, effects, stage.policy());
const auto state = pipeline.upscaleState();
```

Keep Stage alive longer than Pipeline. Settings and state are copies. Dimensions are output pixels; call `resize` when they change and set `view.cut` after a camera jump. Change settings between draws. `setUpscale({})` restores Off. Omitting `q.upscale` prepares nothing; recreate the Pipeline to enable it later.

### In TypeScript

```ts
import { checkSupport, createRenderer } from 'raysynapse';
const support = await checkSupport(); // Before the renderer downloads.
if (!support.ok) throw new Error([support.title, ...support.steps].join(' '));
const renderer = await createRenderer({
  canvas: document.querySelector('canvas')!,
  pipeline: { upscale: { mode: 'off' } },
});
// Load your content and start the loop as in the TypeScript guide.
renderer.setUpscale({ mode: 'quality', technique: 'fsr' });
const state = renderer.upscaleState(); // Also renderer.stats.upscale.
renderer.setUpscale({ mode: 'off' });
```

This browser API uses one canvas per renderer. It downloads extra shaders only with a present `upscale` option. See [TypeScript](typescript.md) for the game loop.

### Offer it in a menu

Mode chooses how much scene detail to draw; technique chooses how to rebuild it.

| Mode | Picture |
|---|---|
| Off | The game’s saved image settings |
| Native | Full-size temporal antialiasing |
| Quality | Smaller scene, favouring detail |
| Balanced | Less drawing work and less fine detail |
| Performance | A smaller scene again |
| Ultra Performance | The smallest scene and greatest detail loss |

Automatic chooses a supported technique. Read `support` to fill the list; hide choices with `backendUnavailable` or `notBuilt`. The viewer requires Cinematic quality.

Show what draws and its sizes first. Explain a fallback only for an explicit choice that could not draw. While Off, say “Off”. Keep `detail` in the developer console or JSON state, not in player messages.

**Tools that draw on demand must keep drawing** while `preparing` or `heldLastPicture` is true. Read state after every draw, without repeating the setter. Limit this to 600 frames per change; then stop automatic retries, keep the last picture and show a restart or retry message. The active technique and sizes describe that last picture; before any completed draw they are Off and zero.

In the browser, a present `upscale` option starts program preparation in the background, including when its mode is Off. If you enable it before preparation finishes, the current technique keeps drawing: `preparing` is true, `heldLastPicture` is false and `reason` is `notPrepared`. A game that starts with upscaling uses prepared temporal reconstruction, otherwise Off, until FSR is ready.

## Cost

Rebuilding the image takes time and memory, even when the smaller scene costs less. Each active view keeps earlier pictures; read `gpuBytes` for memory use. Prepared Off keeps programs without FSR images or histories. Browser programs compile in the background; Windows creates them with the Pipeline. In the browser the old picture keeps moving until a new mode is ready, so a change of mode does not stop the game; see [the switch measurements](engineering/upscaling.md#preparation-and-live-switches). A change allocates new images.

A browser downloads the extra shaders only when your game prepares upscaling. TypeScript fetches those for the cameras your game uses; `./dev package --web` stores them in one small file. See [download sizes](engineering/upscaling.md#shader-download-size).

Speed on a PC graphics card, pauses on Windows and memory at 4K are [not measured yet](engineering/upscaling.md#measurements-still-needed), so compare the frame time of your own game with Off.

## Limits

On Windows and in the browser, FSR draws surfaces, glass, smoke, fire, particles, the sky with its clouds, weather, reflections, mirrors, bloom and lens blur. The renderer’s earlier reconstruction draws instead, and `detail` says why, with:

- an orthographic camera, path tracing, or a resolve shader or distance field of your own;
- clouds in a scene drawn less than 256 pixels wide;
- [wires kept visible](meshes.md#keep-a-wire-visible) together with motion blur, compact focus blur or local bloom, and solid parts of them with caps;
- `coverageBloom`.

In recorded tests, FSR comes about as close to the ideal picture as AMD’s own program. A small difference where motion reveals hidden surfaces is still open. See [the comparison](engineering/upscaling.md#browser-comparison).

Active upscaling uses one scene sample; Off can restore four where supported. Reconstruction can soften detail; enlargement without earlier pictures can shimmer. There is no frame generation. See [techniques](features.md#upscaling-techniques) and [combinations](game-api.md#which-features-work-together).

## When it fails

- **Invalid setting:** correct the named mode or technique. C++ throws `invalid_argument`; TypeScript reports an option error. The old request survives.
- **Not prepared:** while `preparing` is true, keep drawing and let the current technique run. If `upscale` was absent at construction, recreate with it present and the staged programs. For a bad C++ target index, use a current target.
- **Program refused:** read the program name in `detail`; a fallback keeps drawing. Correct missing shader files or update a failing graphics driver before retrying the setting.
- **Too little memory or an unsupported combination:** read `reason`, lower the size or choose Off. The renderer uses a fallback or keeps the last picture. To try again, choose Off and then the mode.
- **Device lost:** use the game’s device recovery. A browser without WebGPU shows guidance before downloading the game.

[Compiled example](recipes/upscaling.md) · [How it works](engineering/how-it-works.md#upscaling)
