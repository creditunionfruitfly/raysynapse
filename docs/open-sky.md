# A sky with weather

Sun, moon, stars, clouds, storms and lightning that you state as numbers. The sky lights your level, casts the shadows of its clouds and fades the distance, at every hour, from the ground up to the air above the clouds. There is no file to load, and it changes while the game runs.

## Turn it on

**The open sky is off** because it replaces the sun and the sky light of your level. Add `engine_stage_open_sky(game)` to CMakeLists.txt. In `raster.hpp` add `q.openSky = true;` after `q.shaders = looks::shaders;` in `prepared`. In `effects` add `fx.openSky.tier = engine::render::SkyTier::low;` before `return fx;`, or `medium` or `high` for a faster card. Set the tier to `off` to return to your own light.

This gives a clear day. Keep one `OpenSky` beside your game, change it and copy it into the effects of each frame.

```cmake
engine_stage_pipeline(my_game)
engine_stage_photometric(my_game)
engine_stage_open_sky(my_game)
```

```cpp
#include <engine/device/pipeline.hpp>

namespace render = engine::render;

engine::gpu::Quality q{.photometric = true};
q.openSky = true;
engine::gpu::Pipeline pipeline(scene, config, q);

render::OpenSky sky;
sky.tier = render::SkyTier::medium;
sky.clouds.cover = .35f;       // A third of the ground has a cloud above it.
sky.highClouds.cirrus = .4f;   // Feathers of ice, far above them.

// Each frame, `step` seconds after the last:
sky.time += step;              // Clouds change their shape with it.
sky.driftX += sky.clouds.wind.x * step;
sky.driftZ += sky.clouds.wind.y * step;
engine::gpu::Effects fx;
fx.openSky = sky;
pipeline.draw(view, light, fx);
```

The sky sets `Lighting::direction` and `Lighting::radiance` for the picture, so yours no longer count. Read them from `pipeline.openSkyState().light`. `sky.sunlight` is the strength of the sun above the air, in the unit of your lamps. Use [automatic exposure](exposure.md) for a day that turns to night.

The first 20 to 40 frames have no clouds, so the sun shines unshaded even in rain. Like the starters, draw them behind your loading screen while `pipeline.openSkyState().cloudsComing` is true, for two seconds at most.

### Set the hour

Point `sky.sun` and `sky.moon` yourself, or let a place and a date do it.

```cpp
const render::SkyPlace alps{.latitude = 47, .longitude = 8, .north = {0, 0, -1}};
render::placeSky(sky, alps, {.year = 2026, .month = 6, .day = 21, .hour = 17.5}); // Universal time.
```

Sun, moon, its phase and the stars then stand where they do on earth. The moon takes over the shadows once the sun is down. Raise `sky.moonlight` when players must see at night.

### Choose the clouds

| For | Set |
|---|---|
| Small clouds of a fine day | `clouds.cover = .3f`, `clouds.thickness = 400` |
| White towers | `clouds.cover = .3f`, `clouds.thickness = 4000` |
| A grey lid | `clouds.cover = 1`, `clouds.heaps = 0`, `clouds.thickness = 500` |
| Feathers of ice | `highClouds.cirrus = .5f` |
| Small lumps in rows | `highClouds.ripples = .6f`, `highClouds.rows = .6f` |
| A ring around the sun | `highClouds.veil = .3f`, `highClouds.crystals = .6f` |
| A red evening | `highClouds.ripples = .7f`, `highClouds.ripplesHeight = 8000`, the sun 1 to 4 degrees below the horizon |
| A hazy or a very clear day | `air.visibility = 15000` or `150000` |
| Mist that glows far around the sun | `air.hazeSize = 4`. At .4, dry air, the glow stays close to the sun |

Heights are metres above `air.seaLevel`. When you change a number, the clouds go over to it in about four seconds. Another `clouds.seed` gives another sky of the same kind. The [header](../engine/render/open-sky.hpp) lists every field with unit and range.

### Give it your own look

`sky.look` bends the sky to your taste, and the light on your level, reflections, fog and distance follow. Every number at 1, every colour at white and `nightVision` at 0 is the real sky.

| For | Set |
|---|---|
| Stronger or paler colours | `look.saturation`, or `look.dusk` around sunset alone |
| A bright band along the horizon | `look.horizonGlow = 2` |
| A deep blue night | `look.nightVision = .8f`, `look.nightColor = {.4f, 1, 1.45f}` |
| A night without a moon that players can see in | `look.nightLight = 3`, `look.galaxy = 3` |
| Stars that stand still | `look.twinkle = 0` |
| A carpet of small stars, or only the bright ones | `look.faintStars = 3`, or 0 |
| Larger stars, more colour in them, a wider glow around the bright ones | `look.starSize`, `look.starColor`, `look.starGlow` |
| A milky way as in a long exposure | `look.galaxy = 5`, `look.galaxyContrast = 1.3` for darker dust, `look.galaxyColor`, `look.nebulae` for its red gas |
| A shooting star now and then | `sky.shootingStars = 30`, how many fall in an hour |
| A wide glow around the sun, or a tight one | `look.aureole` above or below 1 |
| A sun like an even disc, or like a ball | `look.sunEdge = 0`, or 2 |
| Distance in another colour, or farther away | `look.airTint`, `look.airReach = 2` |
| Clouds in another colour | `look.cloudColor` for the light of the sun in them, `look.cloudShade` for the dark side |
| Flat clouds or dramatic ones | `look.cloudContrast` below or above 1, `look.silver` for bright rims |
| Shapes in a closed grey layer | `look.cloudContrast` near .5: above 1 flattens it |
| Faint or strong halos and rainbows | `look.halo`, `look.rainbow` |

`sky.sunColor` and `sky.moonColor` tint the two lights. For a sun that dazzles, add the [bloom](finish.md#bloom-pyramid) of the camera, .06 as in the starter.

### Start from a finished sky

The starter brings seventeen skies in [skies.hpp](../examples/starter/template/skies.hpp), from a clear day to a blizzard, a storm at dusk and a bright galaxy. Copy the file into any game and change it.

```cpp
const auto now = skies::blend(skies::fairWeather(), skies::downpour(), t); // t goes from 0 to 1 over the change.
skies::show(now, fx, render::SkyTier::medium, seconds);
```

Rain begins a little after the middle of the change and stops before its clouds are gone. `show` also limits automatic exposure, so that a night stays dark and snow white. The starter's `low` level has none: turn on `autoExposure` in its line of [raster.hpp](../examples/starter/template/raster.hpp). Nights are brighter than real ones, so that your lamps do not blind the camera.

### Go from one sky to another

Keep each mood as an `OpenSky` of your own and blend two of them.

```cpp
#include <engine/render/sky-blend.hpp>

fx.openSky = render::blend(calm, wild, t); // t goes from 0 to 1 over your change.
```

Sun and moon take the shorter way, and storms grow or fade. In a long change, clouds with another `seed` clear up before the new ones grow. `tier`, `time` and the drift stay those of the first sky, so keep them running there. Clouds need at least four seconds, and 20 or more look natural. Set your own cloud numbers before the blend.

### Bring a storm

A storm is a tower with an anvil, rain below it and lightning. Place up to four.

```cpp
sky.clouds.storms[0] = {.x = 0, .z = -20000, .radius = 5000, .age = .5f, .rain = 40, .flashes = 6};
```

From near and below, a narrow storm looks like a funnel. A `radius` of 5000 or more, seen from 15 km or more, reads as a storm at once. Turn `clouds.wind` across your view to see its whole anvil, and keep `cover` low. Move `x` and `z` with the drift and let `age` run from 0 to 1 over the life of the storm. Rain hangs below it, with a rainbow when the sun is low behind the camera.

The thunder comes from the same storm. Call this once a frame.

```cpp
#include <engine/render/lightning.hpp>

const auto storm = render::skyStorm(sky, 0);
for (const auto& clap : render::thunder(storm, camera.eye, sky.time - step, sky.time))
    playThunder(clap.position, clap.loudness, clap.rumble); // Your own sounds.
```

**Flashes can harm people who are sensitive to light.** Each flash rises and falls once, and all storms together flash at most 30 times a minute with a second between two of them. Still give players a switch that sets `flashes` to 0.

### Shape the lightning

`sky.lightning` says how flashes look. Its defaults are those of nature, and none of it costs more.

```cpp
sky.lightning = {.color = {1, .5f, 2}, .bolts = .6f, .branches = 2}; // Violet, many bolts, richly forked.
```

| For | Set |
|---|---|
| Colour and strength of all the light | `color`, `strength` |
| More bolts, more channels along the cloud, or flashes only inside it | `bolts`, `crawlers`, both 0 for the last |
| Several strikes at once | `forks` |
| Bare or rich channels, short or far branches, straight or crooked | `branches`, `reach`, `crooked` |
| Thicker or brighter channels, a softer light around them | `width`, `line`, `glow` |
| What lights up around them | `clouds`, `rain` |
| A quick or a slow flash | `duration` |

`flicker = true` shows the strokes one by one, up to ten a second, as real lightning does. Such light can harm, so warn players before it and let them turn it off.

### Let it rain on the player

The sky draws rain in the distance. [Rain, snow and wet ground](rain-and-snow.md) adds rain, snow, fog and dust around the camera, wet ground and snow that stays. Leave `driftX` and `driftZ` at 0 and the clouds go with its wind.

## Cost

| Tier | Clouds | GPU time at 1080p | Memory at 1080p |
|---|---|---|---|
| Any | None, a clear sky | TBD | 8 MB. At night 10, 13 or 17 by tier |
| `low` | Worked out for each view, at an eighth of its pixels across and down, with long steps. For phones and small laptops | TBD | 42 MB, 44 with a storm, up to 68 during a change of weather and for ten seconds after it |
| `medium` | Worked out for each view, at a quarter of its pixels across and down | TBD | 99 MB, 103 with a storm, up to 160 during a change of weather and for a minute after it |
| `high` | More pixels, more steps, every ray in every frame. For a fast graphics card | TBD | 175 MB, 182 with a storm, up to 298 during a change of weather and for a minute after it |

Clouds take memory when you first ask for them, and each storm adds a map of its own. The first frame after a [camera cut](cameras.md) does more work than the next.

**A change of weather costs more, steady weather does not.** While clouds change, the sky draws two sets of them. That takes about 2.5 ms a frame at 1080p on a small laptop, on `low` as on `medium`: for six seconds in a quick change, nearly all of one of a minute, half of one of five minutes. Without room for it, change the weather while nobody sees the sky, indoors or behind a black screen. With `view.cut = true` in that frame, the new clouds stand at once.

On the processor the sky takes TBD ms a frame. `openSkyState().bytes` is the memory of your own setup.

On Windows the sky adds a variant of each camera program. The starter grows by about 120 programs or 11 MB, 8 MB packed, and a full build takes about 80 seconds longer on four cores.

## Limits

- **Every tier draws the same sky.** On `low`, clouds are coarser, their edges show steps up close, and a night has fewer faint stars. A picture less than 256 pixels wide, and what a mirror shows of the sky, have softer clouds that follow a change over half a second, without lightning. The game reads what ran in `openSkyState().tier`, and why in `reason`.
- **If a device cannot make the clouds,** the sky with sun, moon, stars and air still draws.
- **Glass, fire and particles** show in front of a cloud before them.
- **One sky for all views of a frame.** A second camera high above the first gets the light of the first. All views draw with the tier of the window, or of the first target if no window draws.
- **Cloud shadows** reach 24 km from the camera. Farther away the ground is evenly lit. They dim light that bounces too, but no [baked light](baked-light.md). Leave the sun out of a bake.
- **Clouds are not solid.** They stop no bullet and no ray of your own.
- **The stars are invented.** They turn as real ones do, but form no known constellation. The milky way has its real shape. Water and mirrors show its glow and the brightest stars.
- **Sunlight on far water** ignores the mountain in front of the sun once it lies beyond the reach of your [shadow maps](sun-shadows.md).
- **Parallel cameras** look in one direction only, so the sky has one colour.
- **Photometric raster only.** `Quality::sky`, `Quality::atmosphere` and `Quality::tracing` are refused by name. To paint your own sky, use [a picture](sky.md).

## When it fails

- **`Quality::openSky requires Quality::photometric and Tracing::raster`.** Set `q.photometric = true` and leave `q.tracing` alone.
- **`Quality::openSky draws the sky itself. Leave out Quality::sky`.**
- **Effects::openSky is refused.** Set `q.openSky = true` before the pipeline is created.
- **`Missing shader open-sky-...`.** Call `engine_stage_open_sky(game)`, then rebuild and relink the player.
- **`SkyClouds::cover must be in [0, 1]`** and messages like it name the field and its range. The last good frame stays until you correct it. `render::blend needs a share in [0, 1]` asks you to clamp `t`.
- **The picture is white or black.** Turn on [automatic exposure](exposure.md), or set `sky.sunlight` to the strength of your old sun.
- **Clouds jump when the wind changes.** Add small steps to `driftX` and `driftZ` as above. Never multiply the wind by the whole time.
- **Clouds do not change.** `sky.time` stands still.
- **There are no clouds.** Look at `openSkyState()`. While `cloudsComing` is true they are being made. After that `reason` says what is missing.

[Compiled example](../examples/kit-check/open-sky.cpp) · [How it works](engineering/how-it-works.md#a-sky-with-weather) · [How this was measured](progress.md)
