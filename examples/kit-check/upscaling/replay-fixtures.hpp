#pragma once
// Test-only analytic scenes. Included by replay.test.cpp after its half helpers.
// No runtime target includes this file; every value below is caller-authored input.

enum class Scene { flat, moving, empty, hairline, thick, exposure, cut, disocclusion, masks };
struct Sequence {
    const char* name;
    Scene scene;
    UpscaleMode mode;
    unsigned frames;
    bool pan;
    Extent output{192, 144};
};
constexpr std::array sequences{
    Sequence{"flat-quality", Scene::flat, UpscaleMode::quality, 3, false, {96, 96}},
    Sequence{"moving-quality", Scene::moving, UpscaleMode::quality, 3, false, {193, 195}},
    Sequence{"empty-quality", Scene::empty, UpscaleMode::quality, 3, false, {96, 96}},
    Sequence{"hairline-pan-native", Scene::hairline, UpscaleMode::native, 32, true},
    Sequence{"hairline-pan-quality", Scene::hairline, UpscaleMode::quality, 32, true},
    Sequence{"hairline-pan-balanced", Scene::hairline, UpscaleMode::balanced, 32, true},
    Sequence{"hairline-pan-performance", Scene::hairline, UpscaleMode::performance, 32, true},
    // Ultra Performance needs both render edges >=64; only this output is taller.
    Sequence{"hairline-pan-ultra-performance", Scene::hairline, UpscaleMode::ultraPerformance, 32, true, {192, 192}},
    Sequence{"hairline-still-quality", Scene::hairline, UpscaleMode::quality, 96, false},
    Sequence{"thick-still-quality", Scene::thick, UpscaleMode::quality, 32, false},
    Sequence{"thick-pan-quality", Scene::thick, UpscaleMode::quality, 32, true},
    Sequence{"exposure-step-quality", Scene::exposure, UpscaleMode::quality, 32, false},
    Sequence{"cut-quality", Scene::cut, UpscaleMode::quality, 32, true},
    Sequence{"disocclusion-quality", Scene::disocclusion, UpscaleMode::quality, 32, false},
    Sequence{"masks-quality", Scene::masks, UpscaleMode::quality, 32, false},
};
constexpr float ground = .015f, panX = .1875f, panY = .0625f;
constexpr unsigned referenceSamples = 16;
using Color = std::array<float, 3>;
struct SceneSample {
    Color color{ground, ground, ground};
    float depth = .4f;
    std::array<float, 2> motion{}; // Current to previous UV, excluding jitter.
    std::array<std::uint8_t, 2> masks{};
};

SceneSample sampleScene(const Sequence& sequence, float x, float y, unsigned frame) {
    SceneSample s;
    const bool cut = sequence.scene == Scene::cut && frame >= 16;
    if (sequence.pan) {
        x += panX * float(frame); y += panY * float(frame);
        if (frame && !(cut && frame == 16)) s.motion = {panX / float(sequence.output.width), panY / float(sequence.output.height)};
    }
    if (cut) { x += 24; y -= 12; }
    if (sequence.scene == Scene::empty) { s.color = {}; s.depth = 1; return s; }
    if (sequence.scene == Scene::flat) { s.color = {.25f, .5f, 1}; return s; }
    if (sequence.scene == Scene::moving) {
        const auto render = renderSize(sequence.output, sequence.mode);
        const float rx = x * float(render.width) / float(sequence.output.width);
        const float ry = y * float(render.height) / float(sequence.output.height);
        const bool rectangle = rx >= float(13 + frame) && rx < float(42 + frame) && ry >= 11 && ry < 47;
        s.color = rectangle ? Color{.25f, .5f, 1} : Color{0, .25f, .5f};
        s.depth = rectangle ? .4f : .7f;
        if (rectangle && frame) s.motion[0] = -1.f / float(render.width);
        if (rx > 30 && ry > 29) s.masks = {128, 255};
        return s;
    }
    if (sequence.scene == Scene::disocclusion || sequence.scene == Scene::masks) {
        const bool farCell = (int(std::floor(x / 8)) + int(std::floor(y / 11))) % 2 == 0;
        s.color = farCell ? Color{.055f, .16f, .32f} : Color{.32f, .065f, .035f};
        s.depth = .75f;
        const float left = 28 + 1.25f * float(frame);
        const bool rectangle = x >= left && x < left + 40 && y >= 32 && y < 112;
        if (rectangle) {
            const bool nearCell = (int(std::floor((x - left) / 5)) + int(std::floor(y / 5))) % 2 == 0;
            const Color near = nearCell ? Color{.8f, .65f, .1f} : Color{.1f, .5f, .18f};
            if (sequence.scene == Scene::disocclusion) {
                s.color = near; s.depth = .25f;
                if (frame) s.motion[0] = -1.25f / float(sequence.output.width);
            } else {
                // Known composited material: depth/motion belong to the far surface.
                // Left half exercises reactive only; right half also resets composition.
                const float opacity = (frame / 4) % 2 ? .75f : .35f;
                for (unsigned c = 0; c != 3; ++c) s.color[c] = std::lerp(s.color[c], near[c], opacity);
                s.masks = {std::uint8_t(std::lround(255 * opacity)), std::uint8_t(x >= left + 20 ? 255 : 0)};
            }
        }
        return s;
    }
    const bool thick = sequence.scene != Scene::hairline;
    const float period = thick ? 10.5f : 5.25f;
    const auto distance = [period](float position) {
        const float local = position - std::floor(position / period) * period;
        return std::min(local, period - local);
    };
    float value = ground;
    if (x > 8 && x < 104 && y > 8 && y < 136 && (distance(x) < (thick ? 1.5f : .325f) || distance(y) < (thick ? 1.5f : .325f))) value = .35f;
    if (std::abs(x - (138.f + .11f * (y - 72.f))) < (thick ? 1.25f : .35f)) value = 1;
    // Illumination 1->3, pre-exposure 1->.5: exposed RGB becomes 1.5x.
    // Exposure texture stays 1, so only deltaPreExposure changes at the step.
    if (sequence.scene == Scene::exposure && frame >= 16) value *= 1.5f;
    s.color = {value, value, value};
    return s;
}

RecordedFrame fixture(const Sequence& sequence, unsigned frame) {
    RecordedFrame f;
    f.outputSize = sequence.output; f.renderSize = renderSize(f.outputSize, sequence.mode); f.sceneSize = f.outputSize;
    f.frameIndex = frame; f.reset = frame == 0 || (sequence.scene == Scene::cut && frame == 16);
    const auto phase = jitterPhaseCount(f.renderSize.width, f.outputSize.width);
    f.jitter = jitter(frame, phase);
    // AMD fsr3/internal/ffx_fsr3upscaler.cpp:945 starts context jitter at zero.
    f.previousJitter = frame ? jitter(frame - 1, phase) : std::array<float, 2>{0, 0};
    f.viewSpaceToMeters = .01f; // Result alpha must remain in engine units.
    // AMD fsr3/internal/ffx_fsr3upscaler.cpp:957-960 uses horizontal tanHalfFOV.
    // Preserve the original value1; derive vertical projection scale from aspect.
    f.deviceToViewDepth[2] = f.tanHalfFov;
    f.deviceToViewDepth[3] = f.tanHalfFov * float(f.renderSize.height) / float(f.renderSize.width);
    if (sequence.scene == Scene::exposure && frame == 16) f.deltaPreExposure = .5f;
    const auto nr = std::size_t(f.renderSize.width) * f.renderSize.height, nd = std::size_t(f.sceneSize.width) * f.sceneSize.height;
    f.color.assign(4 * nr, 0); f.depth.assign(nd, 1); f.motion.assign(4 * nd, 0); f.masks.assign(2 * nd, 0);
    for (unsigned y = 0; y != f.renderSize.height; ++y) for (unsigned x = 0; x != f.renderSize.width; ++x) {
        const auto p = std::size_t(y) * f.renderSize.width + x, d = std::size_t(y) * f.sceneSize.width + x;
        const float sx = (float(x) + .5f - f.jitter[0]) * float(f.outputSize.width) / float(f.renderSize.width);
        const float sy = (float(y) + .5f - f.jitter[1]) * float(f.outputSize.height) / float(f.renderSize.height);
        const auto sample = sampleScene(sequence, sx, sy, frame);
        for (unsigned c = 0; c != 3; ++c) f.color[4 * p + c] = toHalf(sample.color[c]);
        f.color[4 * p + 3] = 0x3c00; f.depth[d] = sample.depth;
        for (unsigned c = 0; c != 2; ++c) { f.motion[4 * d + c] = toHalf(sample.motion[c]); f.masks[2 * d + c] = sample.masks[c]; }
    }
    return f;
}

std::vector<float> exactReference(const Sequence& sequence, unsigned frame) {
    const auto size = sequence.output;
    std::vector<float> image(3 * std::size_t(size.width) * size.height);
    for (unsigned y = 0; y != size.height; ++y) for (unsigned x = 0; x != size.width; ++x) {
        std::array<double, 3> sum{};
        for (unsigned sy = 0; sy != referenceSamples; ++sy) for (unsigned sx = 0; sx != referenceSamples; ++sx) {
            const auto color = sampleScene(sequence, float(x) + (float(sx) + .5f) / referenceSamples, float(y) + (float(sy) + .5f) / referenceSamples, frame).color;
            for (unsigned c = 0; c != 3; ++c) sum[c] += color[c];
        }
        for (unsigned c = 0; c != 3; ++c) image[3 * (std::size_t(y) * size.width + x) + c] = float(sum[c] / (referenceSamples * referenceSamples));
    }
    return image;
}

std::vector<float> bilinear(const RecordedFrame& f) {
    std::vector<float> image(3 * std::size_t(f.outputSize.width) * f.outputSize.height);
    const auto load = [&](int x, int y, unsigned c) {
        x = std::clamp(x, 0, int(f.renderSize.width) - 1); y = std::clamp(y, 0, int(f.renderSize.height) - 1);
        return fromHalf(f.color[4 * (std::size_t(y) * f.renderSize.width + unsigned(x)) + c]);
    };
    for (unsigned y = 0; y != f.outputSize.height; ++y) for (unsigned x = 0; x != f.outputSize.width; ++x) {
        const float fx = (float(x) + .5f) * float(f.renderSize.width) / float(f.outputSize.width) + f.jitter[0] - .5f;
        const float fy = (float(y) + .5f) * float(f.renderSize.height) / float(f.outputSize.height) + f.jitter[1] - .5f;
        const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
        const float tx = fx - float(ix), ty = fy - float(iy);
        for (unsigned c = 0; c != 3; ++c) image[3 * (std::size_t(y) * f.outputSize.width + x) + c] =
            std::lerp(std::lerp(load(ix, iy, c), load(ix + 1, iy, c), tx), std::lerp(load(ix, iy + 1, c), load(ix + 1, iy + 1, c), tx), ty);
    }
    return image;
}
