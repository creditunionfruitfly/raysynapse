# Sun shadows over a whole level

Up to four shadow maps, called cascades, follow the camera. They give soft shadows with fine detail nearby. Two wide maps can shade distant streets. With enough pages, the renderer can reuse tiles as you walk. Direct3D 12 and WebGPU use the same settings.

## Turn it on

A [new game](../examples/starter/README.md) already has them: three cascades on Medium and four on High, with [far shadows](#shade-the-distance) out to 320 m on both. Low keeps one shadow map around the player.

In your own loop, include `<engine/device/pipeline.hpp>`. Reserve one page per cascade for each view you draw, then choose the cascades once.

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 3, .pageSize = 1024};
engine::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setSunCascades(3, 80); // Three cascades out to 80 m. setSunCascades(0, 0) turns them off.
// Every frame, as before. The sun is light.direction.
pipeline.draw(view, light, effects);
```

Stage the [page shaders](../engine/device/README.md#local-lights-and-shadow-pages). Each view, including `renderTo`, draws from the same pool. `setSunCascades` keeps lights selected with `setShadowPages`. [District](../examples/district/README.md) uses three cascades to 90 m.

| Setting | Meaning | Default |
|---|---|---|
| `Options::sunDistance` | Metres of view depth that get sun shadows. The last tenth fades to lit. Zero keeps the nested cascades around `Effects::center` | 0 |
| `Options::cascades` | 1 to 4 with a distance. Each one is a page | 2 |
| `Options::sunSplit` | 0 spaces the cascades evenly, 1 spaces them by ratio. Between blends the two | 0.75 |
| `Options::sunReach` | Metres around the camera with [far shadows](#shade-the-distance). More than `sunDistance`, or zero for none | 0 |
| `Quality::pageSize` | Texels along a page side: 128, 256, 512 or 1024 | 256 |
| `Quality::shadowPages` | Pages in the pool. `cascades` for each view that keeps its cascades between frames, two more with `sunReach`, plus any for local lights | 0 |
| `shadows::Options::bias` | Least depth offset of every shadow page, in metres | 0.0005 |
| `Effects::bias` | Depth offset of the single sun map, which Low uses and the bounce light reads | 0.002 |

The first cascade covers the ground around the player and gets the finest texels. Doubling `pageSize` halves the size of a texel. Halving the distance sharpens the far cascades most.

### Reuse shadows while the camera moves

`Quality::sunCache` defaults to true. For a stationary sun, try `quality.pageSize = 512` and `quality.shadowPages = 192` before construction. Set `quality.sunCache = false` for fitted cascades.

After drawing, check `pipeline.shadowStats()`. Both `sunCascades` and `sunTiles` contribute while `sunBlend` rises to one. `sunFallback` explains when cascades draw.

### Shade the distance

Without this, a street beyond the last cascade lies in the sun, whatever stands in its way. Two wide maps around the camera shade it:

```cpp
engine::gpu::Quality quality{.photometric = true, .shadowPages = 5, .pageSize = 1024}; // Two pages more.
engine::gpu::Pipeline pipeline(scene, config, quality);
pipeline.setSunCascades(3, 80, 320); // Cascades out to 80 m, far shadows out to 320 m.
```

In the starter the last value of a row in `raster.hpp` is the reach. Zero turns it off. Say `style.moves` for doors, cars and lifts, as below.

### Let bodies move without drawing the place again

A body that moves redraws every page it shows in, and the whole place with it. Keep the place apart:

```cpp
quality.movingShadows = true; // Before you create the Pipeline. Default false.
```

Skinned characters and surfaces whose shader moves them count as moving by themselves. Say it for anything else, such as a door or a car, in the draw policy:

```cpp
void configure(unsigned id, const engine::render::Material&, engine::render::DrawStyle& style) const {
    style.moves = isMoving[id]; // Your own list. Leave it set while the draw rests.
}
```

It works for the pages of the sun and of [shadowed lamps](display.md#cast-spotlight-shadows-in-every-view). The picture is the same.

### Change the edge filter

**The starter uses soft pages.** Hard edges and remaining receiver specks make the other filters a choice for your scene. In `raster.hpp` add `q.pageFilter = engine::gpu::PageFilter::compact;` in `prepared` before returning q. Add `engine_stage_page_filters(game)`. In your loop reserve pages with `q.shadowPages = 4;` before creating the Pipeline. There is no Effects selector. Use `engine::gpu::PageFilter::soft` to restore the default. Keep the compact filter separate from lobes, occlusion, reflections, atmosphere and directional refinement.

## Cost

| Tier | Suggestion | Page memory | Sun depth passes per view per frame |
|---|---|---|---|
| Low | Off. One sun map | 0 | 0 |
| Medium | 3 cascades of 1024, D = 40 m, far shadows to 320 m | 20 MiB | 0 still, 1 to 3 with an animated caster, up to 3 moving |
| High | 4 cascades of 1024, D = 80 to 160 m, far shadows to 320 m | 24 MiB | 0 still, 1 to 4 with an animated caster, up to 4 moving |

A depth page uses `pageSize² × 4` bytes. The starter reserves six 1024² pages on Medium and High, 24 MiB. It keeps Low's 512² sun map for [bounce panels](indirect-light.md#keep-a-supplied-panel-list), at `shadowResolution² × 20` bytes.

A stationary view reuses unchanged cascades. Animated casters redraw the cascades they touch. Turning or walking usually redraws all near cascades. Reserve a set per view for independent reuse. On High, the far maps redraw every 25 and 50 metres of travel or whenever the sun moves.

A cascade that is redrawn often [leaves out casters](engineering/how-it-works.md#casters-nobody-needs) whose shadow you cannot see.

`Quality::movingShadows` doubles page memory to [save the depth of static casters](progress.md#keep-the-shadows-of-a-place-while-bodies-move). The optional 192-page pool uses 192 MiB, or 384 MiB with moving shadows.

`shadowStats()` counts updates. The [compact filter](#change-the-edge-filter) reduces the cost of soft edges. See [filter timings](progress.md#what-the-shadows-cost-before-the-next-stage) and [far shadow timings](progress.md#sun-shadows-into-the-distance).

## Limits

- **Raster pipelines only.** DXR traces the sun itself.
- **Beyond `sunDistance` only what stands still has a shadow.** A character or a car has none there. Something that moves without `style.moves` draws both far maps again every frame.
- **Far shadows are coarse.** At a reach of 320 m a texel is 0.4 m wide, and 0.8 m beyond 160 m. A post or a narrow step in a wall is lost there.
- **Fitted cascades cover a moving sun, a cold cache, large cuts, distant coordinates and crowded motion.** They also cover orthographic cameras, pools of 16 pages or fewer and any pool too small for the grid and lamp roots. Filling unused slots takes extra work. Edges can change during the transition. To keep the same projection, turn off `sunCache`.
- **Low draws one sun map** in a box around `Effects::center`, `Effects::extent` metres wide. So does a pipeline without pages. Shadows end at the edge of that box.
- **A surface almost along the sun's rays** can shade itself a little, up to about 1° off them. A roof closer above it than 32 shadow texels, 3 m where a texel is 10 cm, can let some sun through. Use more cascades or a shorter `sunDistance`.
- **A slight leak and a few specks remain**, mostly on curved terrain under a low sun, which can also leave a dashed pattern on a kerb. Give thin blockers a thickness.
- **Edges show steps** of one texel where a caster touches the surface it shades, such as a post on the ground. Bodies with a skeleton, [skin](skin.md) and [cloth with sheen](surfaces.md) get a soft edge there. [Contact shadows](contact-shadows.md) draw a sharp one.
- **The sun's width follows the single map.** Soft edges use `Effects::penumbra` divided by the pipeline's `shadowResolution`, even when only the pages are read. If you make that map smaller, scale `penumbra` with it, as `raster::frame` in the starter does.
- **Without `sunDistance` shadow pages cover the whole scene.** On wide land a texel is then metres wide.
- **Very large or high land in one model** leaves a gap between a foot and its shadow. Cut it into models up to 6 km wide. Stay near the origin and move the world: shadows start up to 3 cm later at 32 km and up to 10 cm at 100 km.
- **The cascades fit the camera, not the content.** A far plane closer than `sunDistance` ends them.
- **An orthographic view gets one cascade** whatever `cascades` says.
- **A sun that crosses straight overhead** makes the edge steps jump once. Keep a time-of-day sun 3° off the zenith.
- `sunDistance` needs `directional = true` and does not work with `refineDirectional`. `Effects::extendSunReceivers` rejects directional pages.
- A pipeline with `Quality::alternateRaster` shares its page pool between profiles. Fit it at setup with `Quality::sunCascades` and `Quality::sunDistance`, and switch between frames with `pipeline.selectRaster(profile, 3, 40, 512)`. A smaller page size replaces the pool, so memory follows the size in use.

## When it fails

- **A setting is rejected.** `setShadowPages` and `setSunCascades` throw `std::invalid_argument` and name the setting: zero or more than four cascades, a negative, infinite or NaN distance, a split outside 0 to 1, or a reach that is no farther than the distance. The last good options and lights stay in use.
- **The pool is too small.** `setShadowPages`, `setSunCascades` or `setLights` rejects it as soon as it is known: `Quality::shadowPages (3) is smaller than the 4 pages shadows::Options needs: 3 sun cascades, 1 for light 0`. Reserve more pages, ask for fewer cascades or set the reach to zero.
- **The frame throws.** A distance at or under the camera's near plane is only known when the frame is drawn: `shadows::Options::sunDistance (X m) and the camera far plane must exceed the camera near plane (Y m)`.
- **A moving character loses its shadow far away,** or beside a lamp with `movingShadows`. Its draw bounds did not follow the deformed mesh. Update them from `Skinning::bounds` after posing, as the [skinning guide](skinning.md#behavior-and-compatibility) says. Stage does this for you. Where bounds cannot follow, pad them with `DrawStyle::padding` by the furthest a vertex can move.
- **Far shadows look blocky.** Shorten the distance or raise `pageSize`.
- **Turn it off.** Call `setSunCascades(0, 0)` or `setShadowPages({})`, or make the pipeline without `shadowPages`.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#sun-shadows-75) · [How it works](engineering/how-it-works.md#sun-shadows)
