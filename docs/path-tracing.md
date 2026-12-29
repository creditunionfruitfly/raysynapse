# Path-traced stills

Hold the camera still while light bounces around a room, through glass and off polished metal. Each draw adds one sample on a DXR 1.1 card. The normal raster view stays available everywhere.

## Turn it on

**Path tracing is off by default.** Add `engine_stage_path_tracing(game)` in CMakeLists.txt. In `raster.hpp` set `q.pathTracing = true;` in `quality`. For a still use one sample, turn off upscaling and temporal reconstruction, then set `fx.pathTracing.enabled = true;` in `frame`.

```cpp
engine::gpu::Quality q{.photometric = true};
q.sceneSamples = 1;
q.pathTracing = true;
engine::gpu::Pipeline pipeline(scene, config, q);

engine::gpu::Effects fx;
fx.pathTracing = {.enabled = true, .bounces = 8, .seed = 17};
view.sampling = engine::render::Sampling::single;
pipeline.draw(view, light, fx);
const auto& state = pipeline.pathTracing();
```

Freeze the simulation, lighting, wind, pose and camera. Use manual exposure. On later frames keep drawing the same view with `view.cut = false`. Save the image with `pipeline.capture` when `state.samples` reaches the number you want. A camera change, cut, resize, seed, bounce count, origin, filter switch or raster frame starts the count over. Advance `fx.pathTracing.epoch` when you change a lamp, material or object.

| Field of `pipeline.pathTracing()` | Use |
| --- | --- |
| `prepared` | The device can trace and the programs loaded. A menu can offer stills on this pipeline even while a temporal view is active. |
| `available`, `reason` | The current frame settings allow tracing. Show the reason if disabled. Check after the first draw with new settings. |
| `drawn`, `technique` | Say what actually drew the last window frame. A raster frame can appear while the ray scene loads. |
| `samples`, `bounces` | How many frames went into the still and how many hits each path can visit. |
| `bytes` | Buffers for the still. The shared trees are counted by `rayShadows()`. |

### An authored liquid

Use `engine_stage_path_tracing(game MEDIUM "${CMAKE_CURRENT_SOURCE_DIR}/shaders/medium.slang")` instead of the plain call. Set `fx.pathTracing.mediumShader` to your shader slot. Give the liquid a blended surface, the right index of refraction in `Material::lobes.ior`, and its real shape in the mesh. Opaque cutouts in that slot retain the raster material.

```hlsl
bool pathMedium(uint shader, float4 parameters, float3 position, float3 incident,
                float3 normal, float distance, float seconds,
                out float3 absorption, out float3 scatter,
                out float3 reflection, out float roughness) {
    absorption = float3(.12, .04, .02);
    scatter = float3(.014, .037, .045);
    reflection = 1.;
    roughness = .14;
    return true;
}
```

Supply linear values. Absorption is per metre. The renderer applies exponential attenuation to the transmitted light, fills the loss with the scatter colour and applies Fresnel to reflection. Give the callback an absolute position by setting `fx.pathTracing.origin` to the offset from local to absolute coordinates. The first call uses distance zero. On a transmitted path the second uses the distance to the next hit. A shader that samples `hostPicture1` with `wrap` needs that picture in the quality settings.

For a displaced sheet, define `PATH_DISPLACEMENT` in your medium source and add both callbacks below. Return a world-space offset in metres from each. Set the outward optical normal in the second. Supply a conservative `Material::displacement` and use an actual mesh for the silhouette. The first function may be called twice per hit. The second receives an estimate of pixel width in metres. Both `hostPicture0` and `hostPicture1` can be sampled.

```hlsl
float3 pathOffset(uint shader, float4 parameters, float3 position,
                  float3 eye, float seconds);
float3 pathDisplacement(uint shader, float4 parameters, float3 position,
                        float3 eye, float seconds, float footprint, out float3 normal);
```

## Cost

Two 48-byte records per pixel cost about 190 MiB at 1920 by 1080 and 759 MiB at 3840 by 2160. They grow on demand. On a raster frame the pipeline returns them once the GPU finishes the last still. Each in-flight frame adds 96 bytes per draw and a 256-byte header. [Ray-traced shadows](ray-traced-shadows.md) share the mesh hierarchy. A still adds trees for visible surfaces that cast no shadows. Reduce resolution first.

## Limits

- Experimental stills on Direct3D 12 with DXR 1.1 and shader model 6.5. WebGPU and older adapters keep raster lighting, its normal reflections and shadow maps. They cannot accumulate light paths.
- Window only, photometric colour, one sample and `Quality::tracing = Tracing::raster`. Keep the camera at native resolution. The older tracing mode uses a separate renderer.
- Choose one to eight hits. Keep `denoise` on for a quick preview. Turn it off for a numerical comparison.
- One active medium. The transmission model approximates thin glass and cannot resolve nested liquids. Material maps and resident mesh poses are visible to rays. Local displacement cannot extend the silhouette. Strand and subsurface lighting are approximations.
- The sky lights traced objects. Clouds, smoke, weather and remaining overlays use raster composition and cannot appear in every secondary reflection.
- Native image quality and frame time still need qualification on a DXR adapter. See the [hardware checks](engineering/how-it-works.md#path-traced-stills).

## When it fails

Read `reason` from the last draw. If settings conflict, finish inspection, turn off upscaling and multisampling, then draw once more. If programs are missing, rebuild the player with the staging call. If the scene needs more memory, try a smaller window or less geometry. If samples stay at one, look for repeated cuts, jitter or a changing transform. The raster view continues while the first trees arrive.
