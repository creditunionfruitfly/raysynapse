// Isolated WebGPU replay test. Stage 1C may build it; GPU execution stays with review.
// build-replay.mjs compiles this file, recorded.cpp, and the engine planner/WebGPU graph;
// C++23, -fexceptions, --use-port=emdawnwebgpu. Define
// RAYSYNAPSE_UPSCALE_REPLAY_STANDALONE for the test-only ownership adapter below.
// Preload staged fsr31-*-{narrow,wide}.wgsl at /upscaling (Slang main entry,
// wide compiled with FSR31_WIDE=1). Supply preinitializedWebGPUDevice from a
// WebGPU test host, enabling texture-formats-tier1 only when offered. No window,
// Pipeline, authored assets, network, or graphics-library initialization here.
// Test-only depth upload uses a small fullscreen pass; the production graph
// reads the original Depth32Float directly and never makes a depth copy.
#include "recorded.hpp"
#include "../../../engine/device/webgpu/upscaling.hpp"
#include <emscripten.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(RAYSYNAPSE_UPSCALE_REPLAY_STANDALONE)
// Only this standalone test supplies these symbols; a normal engine link uses
// scene-pass.cpp's ownership adapter. All test allocations hold Allocation leases.
EM_JS_DEPS(upscale_replay_ownership, "$WebGPU");
EM_JS(void, replay_retire, (const void* item, const void* queue), {
    const object = WebGPU.getJsObject(item), gpuQueue = WebGPU.getJsObject(queue);
    gpuQueue.onSubmittedWorkDone().then(() => object.destroy(), () => object.destroy());
});
extern "C" {
int engine_gpu_own_open() { return 1; }
void engine_gpu_own_add(int, const void*) {}
void engine_gpu_own_retire(const void* item, const void* queue) { if (item) replay_retire(item, queue); }
void engine_gpu_own_close(int, const void*) {}
}
#endif

EM_JS(void, replay_watch_device, (), {
    const device = Module['preinitializedWebGPUDevice'];
    Module['replayGpuFailure'] = false;
    const fail = (why) => { Module['replayGpuFailure'] = true; console.error('Replay WebGPU failure:', why); };
    device.addEventListener('uncapturederror', (event) => fail(event.error?.message || 'uncaptured error'));
    device.lost.then((info) => fail(info.message || 'device lost'), fail);
});
EM_JS(int, replay_gpu_failed, (), { return Module['replayGpuFailure'] ? 1 : 0; });
EM_JS(int, replay_selected, (const char* sequence, const char* tier), {
    const wantedSequence = Module['replaySequence'] || 'all', wantedTier = Module['replayTier'] || 'both';
    return (wantedSequence === 'all' || wantedSequence === UTF8ToString(sequence)) && (wantedTier === 'both' || wantedTier === UTF8ToString(tier));
});
EM_JS(void, replay_capture, (const char* name, const char* tier, const char* sequence, unsigned frame, unsigned width, unsigned height, const std::uint8_t* rgba, unsigned bytes), {
    if (!Module['onReplayFrame']) throw new Error('Replay host must provide onReplayFrame');
    Module['onReplayFrame']({name: UTF8ToString(name), tier: UTF8ToString(tier), sequence: UTF8ToString(sequence), frame, width, height,
        rgba: HEAPU8.slice(rgba, rgba + bytes)});
});
EM_JS(void, replay_export, (const char* tier, const char* sequence, unsigned frame, unsigned frames, const char* extension,
    unsigned rw, unsigned rh, unsigned dw, unsigned dh, const void* data, unsigned bytes), {
    if (!Module['onReplayFile']) throw new Error('Replay host must provide onReplayFile');
    Module['onReplayFile']({tier: UTF8ToString(tier), sequence: UTF8ToString(sequence), frame, frames,
        extension: UTF8ToString(extension), renderWidth: rw, renderHeight: rh, width: dw, height: dh,
        bytes: HEAPU8.slice(data, data + bytes)});
});
EM_JS(int, replay_dump_passes, (), { return Module['replayDumpPasses'] ? 1 : 0; });
EM_JS(void, replay_export_pass, (const char* tier, const char* sequence, unsigned frame, const char* stage, const char* resource,
    unsigned width, unsigned height, const char* format, unsigned channels, const void* data, unsigned bytes), {
    if (!Module['onReplayPass']) throw new Error('Replay host must provide onReplayPass');
    Module['onReplayPass']({tier: UTF8ToString(tier), sequence: UTF8ToString(sequence), frame, stage: UTF8ToString(stage),
        resource: UTF8ToString(resource), width, height, format: UTF8ToString(format), channels,
        bytes: HEAPU8.slice(data, data + bytes)});
});

namespace {
using namespace engine::gpu;
using namespace engine::gpu::upscaling;
using namespace upscale_reference;
int failures = 0;
std::string checkContext = "codec";
void expect(bool yes, const char* message) {
    if (!yes) ++failures;
    std::printf("CHECK %s [%s]: %s\n", yes ? "PASS" : "FAIL", checkContext.c_str(), message);
}
template <class F> void rejects(F&& f, const char* field) {
    try { f(); expect(false, field); }
    catch (const std::invalid_argument& e) {
        const auto message = std::string("wrong-input diagnostic: ") + field;
        expect(std::string(e.what()).find(field) != std::string::npos, message.c_str());
    }
}
#include "half.hpp"
#include "replay-fixtures.hpp"
#include "replay-trace.hpp"

void codecChecks() {
    const auto original = fixture(sequences[1], 0);
    const auto bytes = encodeRecorded(original);
    const auto copy = decodeRecorded(bytes);
    expect(encodeRecorded(copy) == bytes, "recorded frame canonical round trip");
    auto invalid = bytes; invalid.pop_back();
    rejects([&] { (void)decodeRecorded(invalid); }, "length");
    invalid = bytes; invalid.push_back(std::byte{0});
    rejects([&] { (void)decodeRecorded(invalid); }, "trailing");
    invalid = bytes; invalid[7] = std::byte{2};
    rejects([&] { (void)decodeRecorded(invalid); }, "version");
    invalid = bytes; invalid[8] = std::byte{128};
    rejects([&] { (void)decodeRecorded(invalid); }, "flags");
    auto wrong = original; wrong.depth[0] = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)encodeRecorded(wrong); }, "depth");
    wrong = original; wrong.motion[0] = 0x7c00;
    rejects([&] { (void)encodeRecorded(wrong); }, "motion");
    wrong = original; wrong.jitter[0] = 1e30f;
    rejects([&] { (void)encodeRecorded(wrong); }, "jitter");
    wrong = original; wrong.deviceToViewDepth = {};
    rejects([&] { (void)encodeRecorded(wrong); }, "deviceToViewDepth");
    wrong = original; wrong.renderSize.width = 16385;
    rejects([&] { (void)encodeRecorded(wrong); }, "renderSize");
    wrong = original; wrong.deltaTime = 0;
    expect(decodeRecorded(encodeRecorded(wrong)).deltaTime == 0, "paused frame is legal");
}
wgpu::ShaderModule module(const wgpu::Device& gpu, const std::string& text, const char* label) {
    wgpu::ShaderSourceWGSL source;
    source.code = text.c_str();
    const wgpu::ShaderModuleDescriptor desc{.nextInChain = &source, .label = label};
    return gpu.CreateShaderModule(&desc);
}
fsr31::Constants constants(const RecordedFrame& f) {
    fsr31::Constants c;
    c.deviceToViewDepth = f.deviceToViewDepth; c.jitter = f.jitter; c.previousJitter = f.previousJitter;
    c.tanHalfFov = f.tanHalfFov; c.jitterPhaseCount = float(jitterPhaseCount(f.renderSize.width, f.outputSize.width));
    c.deltaTime = f.deltaTime; c.deltaPreExposure = f.deltaPreExposure; c.viewSpaceToMeters = f.viewSpaceToMeters;
    c.frameIndex = float(f.frameIndex); c.invertedDepth = f.invertedDepth; c.reset = f.reset;
    return c;
}

struct QualityMeasures {
    double fsrSquared = 0, bilinearSquared = 0, fsrDelta = 0, bilinearDelta = 0, fsrSum = 0, referenceSum = 0;
    std::uint64_t samples = 0, deltaSamples = 0;
    std::vector<float> previousFsrError, previousBilinearError;
    std::vector<double> centroidResiduals;
    void capture(const char* name, const char* tier, const Sequence& sequence, unsigned frame, const std::vector<float>& pixels) {
        std::vector<std::uint8_t> rgba(std::size_t(sequence.output.width) * sequence.output.height * 4);
        const auto display = [](float linear) {
            linear = std::max(0.f, linear); linear /= 1 + linear;
            const float srgb = linear <= .0031308f ? 12.92f * linear : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f;
            return std::uint8_t(std::clamp(std::lround(255 * srgb), 0l, 255l));
        };
        for (std::size_t p = 0; p != rgba.size() / 4; ++p) {
            for (unsigned c = 0; c != 3; ++c) rgba[4 * p + c] = display(pixels[3 * p + c]);
            rgba[4 * p + 3] = 255;
        }
        replay_capture(name, tier, sequence.name, frame, sequence.output.width, sequence.output.height, rgba.data(), unsigned(rgba.size()));
    }
    void add(const std::vector<std::uint16_t>& result, const RecordedFrame& input, const Sequence& sequence,
             const std::vector<float>& reference, const char* tier, unsigned frame) {
        const auto enlarged = bilinear(input);
        const auto size = input.outputSize;
        std::vector<float> fsrColor(reference.size()), fsrError(reference.size()), bilinearError(reference.size());
        for (std::size_t p = 0; p != reference.size() / 3; ++p) for (unsigned c = 0; c != 3; ++c) {
            fsrColor[3 * p + c] = fromHalf(result[4 * p + c]);
            fsrError[3 * p + c] = fsrColor[3 * p + c] - reference[3 * p + c];
            bilinearError[3 * p + c] = enlarged[3 * p + c] - reference[3 * p + c];
        }
        double frameFsr = 0, frameBilinear = 0, frameFsrDelta = 0, frameBilinearDelta = 0, frameSum = 0, frameReference = 0;
        double centroidFsr = 0, weightFsr = 0, centroidRef = 0, weightRef = 0;
        std::uint64_t count = 0;
        const bool line = sequence.scene == Scene::hairline || sequence.scene == Scene::thick;
        const bool warm = sequence.frames < 8 || frame >= 7;
        // Ignore the outer 8 pixels where clamp-to-edge has no scene outside the capture.
        for (unsigned y = 8; y + 8 < size.height; ++y) for (unsigned x = 8; x + 8 < size.width; ++x) {
            const auto p = std::size_t(y) * size.width + x;
            for (unsigned c = 0; c != 3; ++c) {
                const auto k = 3 * p + c;
                const double a = fsrError[k], b = bilinearError[k];
                frameFsr += a * a; frameBilinear += b * b; ++count;
                frameSum += fsrColor[k]; frameReference += reference[k];
                if (!previousFsrError.empty()) {
                    const double da = a - previousFsrError[k], db = b - previousBilinearError[k];
                    frameFsrDelta += da * da; frameBilinearDelta += db * db;
                }
            }
            if (line && x >= 112 && x < 172 && y >= 12 && y + 12 < 144) {
                const double actual = std::max(0.f, (fsrColor[3 * p] + fsrColor[3 * p + 1] + fsrColor[3 * p + 2]) / 3 - ground);
                const double wanted = std::max(0.f, (reference[3 * p] + reference[3 * p + 1] + reference[3 * p + 2]) / 3 - ground);
                centroidFsr += (double(x) + .5) * actual; weightFsr += actual;
                centroidRef += (double(x) + .5) * wanted; weightRef += wanted;
            }
        }
        const double residual = weightFsr > 0 && weightRef > 0 ? centroidFsr / weightFsr - centroidRef / weightRef : std::numeric_limits<double>::quiet_NaN();
        const double brightness = frameReference > 0 ? frameSum / frameReference - 1 : 0;
        std::printf("METRIC %s %s frame=%u fsr_rmse=%.8f bilinear_rmse=%.8f fsr_error_delta=%.8f bilinear_error_delta=%.8f line_residual_px=%.6f relative_brightness=%.6f\n",
            tier, sequence.name, frame + 1, std::sqrt(frameFsr / double(count)), std::sqrt(frameBilinear / double(count)),
            std::sqrt(frameFsrDelta / double(count)), std::sqrt(frameBilinearDelta / double(count)), residual, brightness);
        if (warm) {
            fsrSquared += frameFsr; bilinearSquared += frameBilinear; samples += count;
            fsrSum += frameSum; referenceSum += frameReference;
            if (!previousFsrError.empty()) { fsrDelta += frameFsrDelta; bilinearDelta += frameBilinearDelta; deltaSamples += count; }
            if (line) centroidResiduals.push_back(residual);
        }
        if (frame == 0 || frame == 7 || frame == 31 || frame + 1 == sequence.frames) {
            capture("fsr", tier, sequence, frame + 1, fsrColor);
            capture("bilinear", tier, sequence, frame + 1, enlarged);
            capture("reference", tier, sequence, frame + 1, reference);
        }
        previousFsrError = std::move(fsrError); previousBilinearError = std::move(bilinearError);
    }
    void finish(const char* tier, const Sequence& sequence) {
        const double fsrRmse = std::sqrt(fsrSquared / double(samples)), bilinearRmse = std::sqrt(bilinearSquared / double(samples));
        const double temporalFsr = deltaSamples ? std::sqrt(fsrDelta / double(deltaSamples)) : 0;
        const double temporalBilinear = deltaSamples ? std::sqrt(bilinearDelta / double(deltaSamples)) : 0;
        const double brightness = referenceSum > 0 ? fsrSum / referenceSum - 1 : 0;
        std::printf("METRIC %s %s warm_frames=%u-%u fsr_rmse=%.8f bilinear_rmse=%.8f rmse_ratio=%.6f temporal_fsr=%.8f temporal_bilinear=%.8f relative_brightness=%.6f\n",
            tier, sequence.name, sequence.frames < 8 ? 1 : 8, sequence.frames, fsrRmse, bilinearRmse,
            bilinearRmse ? fsrRmse / bilinearRmse : 0, temporalFsr, temporalBilinear, brightness);
        if (!centroidResiduals.empty()) {
            double mean = 0; for (const auto v : centroidResiduals) mean += v;
            mean /= double(centroidResiduals.size());
            const auto [low, high] = std::minmax_element(centroidResiduals.begin(), centroidResiduals.end());
            std::printf("METRIC %s %s centroid_bias_px=%.6f residual_range_px=%.6f drift_px=%.6f\n",
                tier, sequence.name, mean, *high - *low, centroidResiduals.back() - centroidResiduals.front());
        }
        if (sequence.scene == Scene::flat) expect(std::abs(brightness) <= .01, "flat linear brightness stays within one percent of reference");
        // Thin features lose coverage even in shipped temporal reconstruction.
        // Record their brightness, motion and error without inventing ideal-image
        // limits; compare.mjs judges those metrics against the signed AMD provider.
    }
};

struct Replay {
    engine::webgpu::Device gpu;
    std::shared_ptr<ResourceAllocator> allocator;
    std::unique_ptr<Fsr31> graph;
    std::array<Allocation, 8> images; // Color, depth, motion, mask, result, exposure, depth upload, readback.
    wgpu::RenderPipeline uploadDepth;
    wgpu::BindGroupLayout uploadLayout;
    wgpu::BindGroup uploadGroup;
    wgpu::TextureView depthView;
    unsigned allocations = 0;
    bool refuse = false, bound = false, replay = false;
    unsigned kind = 0, frame = 0, tierIndex = 0, caseIndex = 0;
    std::vector<std::pair<unsigned, unsigned>> cases;
    std::vector<UpscaleFormatTier> tiers{UpscaleFormatTier::wide};
    std::vector<std::vector<std::uint16_t>> baseline;
    QualityMeasures quality;
    std::unique_ptr<ReplayTrace> trace;
    RecordedFrame current;
    unsigned rowBytes = 0;
    double deadline = 0;
    unsigned finalScopes = 3;

    explicit Replay(wgpu::Device device) : gpu(std::move(device)) {
        if (gpu.HasFeature(wgpu::FeatureName::TextureFormatsTier1)) tiers.push_back(UpscaleFormatTier::narrow);
        else std::puts("texture-formats-tier1 not enabled: narrow replay is untested; wide still runs");
        for (unsigned tier = 0; tier != tiers.size(); ++tier) for (unsigned sequence = 0; sequence != sequences.size(); ++sequence)
            if (replay_selected(sequences[sequence].name, tiers[tier] == UpscaleFormatTier::wide ? "wide" : "narrow")) cases.emplace_back(sequence, tier);
        if (cases.empty()) throw std::invalid_argument("No selected replay sequence/tier is available");
        const auto base = std::make_shared<ResourceAllocator>(gpu);
        allocator = std::make_shared<ResourceAllocator>(gpu, [this, base](const ResourceRequest& r) {
            ++allocations;
            if (std::exchange(refuse, false)) throw std::bad_alloc();
            return base->allocate(r);
        });
        const auto shader = module(gpu, R"(
@group(0) @binding(0) var sourceDepth: texture_2d<f32>;
@vertex fn vertex(@builtin(vertex_index) n:u32)->@builtin(position) vec4f {
  let p=array<vec2f,3>(vec2f(-1,-1),vec2f(3,-1),vec2f(-1,3)); return vec4f(p[n],0,1);
}
@fragment fn fragment(@builtin(position) p:vec4f)->@builtin(frag_depth) f32 {
  return textureLoad(sourceDepth,vec2i(p.xy),0).x;
})", "Replay depth upload");
        const wgpu::BindGroupLayoutEntry entry{.binding = 0, .visibility = wgpu::ShaderStage::Fragment,
            .texture = {.sampleType = wgpu::TextureSampleType::UnfilterableFloat, .viewDimension = wgpu::TextureViewDimension::e2D}};
        const wgpu::BindGroupLayoutDescriptor group{.entryCount = 1, .entries = &entry};
        uploadLayout = gpu.CreateBindGroupLayout(&group);
        const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &uploadLayout};
        const auto pipelineLayout = gpu.CreatePipelineLayout(&layout);
        const wgpu::DepthStencilState depth{.format = wgpu::TextureFormat::Depth32Float, .depthWriteEnabled = true, .depthCompare = wgpu::CompareFunction::Always};
        const wgpu::FragmentState fragment{.module = shader, .entryPoint = "fragment"};
        const wgpu::RenderPipelineDescriptor pipeline{.label = "Replay depth upload", .layout = pipelineLayout,
            .vertex = {.module = shader, .entryPoint = "vertex"}, .depthStencil = &depth, .fragment = &fragment};
        uploadDepth = gpu.CreateRenderPipeline(&pipeline);
    }
    Fsr31::Load loader() {
        return [this](const char* stem) {
            const auto path = std::string("/upscaling/") + stem + ".wgsl";
            std::ifstream input(path);
            if (!input) throw std::runtime_error("Missing staged shader " + path);
            const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            return module(gpu, text, stem);
        };
    }
    const Sequence& sequence() const { return sequences[kind]; }
    const char* tierName() const { return tiers[tierIndex] == UpscaleFormatTier::wide ? "wide" : "narrow"; }
    void startCase() {
        deadline = emscripten_get_now() + 55000;
        kind = cases[caseIndex].first; tierIndex = cases[caseIndex].second;
        frame = 0; replay = false; bound = false;
        baseline.assign(sequence().frames, {});
        quality = {};
        current = fixture(sequence(), frame);
        graph = std::make_unique<Fsr31>(allocator, loader(), tiers[tierIndex]);
        trace = replay_dump_passes() ? std::make_unique<ReplayTrace>(allocator, current.renderSize) : nullptr;
        if (trace) graph->setTrace([this](const wgpu::CommandEncoder& encoder, fsr31::Pass pass, std::span<const Fsr31::TraceResource> resources) {
            trace->encode(encoder, pass, resources);
        });
        graph->prepare(current.renderSize, current.outputSize);
        const auto image = [&](unsigned i, const char* label, Extent size, wgpu::TextureFormat format, unsigned bpp, wgpu::TextureUsage usage) {
            images[i] = allocator->allocate({.label = label, .size = size, .format = format, .textureUsage = usage,
                .bytes = std::uint64_t(size.width) * size.height * bpp});
        };
        const auto sampleUpload = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst;
        image(0, "Replay color", current.renderSize, wgpu::TextureFormat::RGBA16Float, 8, sampleUpload);
        image(1, "Replay depth", current.sceneSize, wgpu::TextureFormat::Depth32Float, 4, wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::RenderAttachment);
        image(2, "Replay motion", current.sceneSize, wgpu::TextureFormat::RGBA16Float, 8, sampleUpload);
        image(3, "Replay masks", current.sceneSize, wgpu::TextureFormat::RG8Unorm, 2, sampleUpload);
        image(4, "Replay result", current.outputSize, wgpu::TextureFormat::RGBA16Float, 8,
            wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::StorageBinding | wgpu::TextureUsage::CopySrc);
        image(5, "Replay exposure", {1, 1}, wgpu::TextureFormat::R32Float, 4, sampleUpload);
        image(6, "Replay depth source", current.sceneSize, wgpu::TextureFormat::R32Float, 4, sampleUpload);
        rowBytes = ((current.outputSize.width * 8 + 255) / 256) * 256;
        images[7] = allocator->allocate({.kind = ResourceRequest::Kind::buffer, .label = "Replay readback",
            .bufferUsage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead, .bytes = std::uint64_t(rowBytes) * current.outputSize.height});
        depthView = images[1].texture.CreateView();
        const wgpu::BindGroupEntry entry{.binding = 0, .textureView = images[6].texture.CreateView()};
        const wgpu::BindGroupDescriptor desc{.layout = uploadLayout, .entryCount = 1, .entries = &entry};
        uploadGroup = gpu.CreateBindGroup(&desc);
        tickLater();
    }
    Fsr31::Inputs inputs() const {
        return {images[0].texture, images[1].texture, images[2].texture, images[3].texture, images[4].texture,
            sequence().scene == Scene::flat ? wgpu::Texture{} : images[5].texture}; // Flat case exercises owned exposure=1.
    }
    static void tickCallback(void* p) {
        try { static_cast<Replay*>(p)->tick(); }
        catch (const std::exception& e) { std::fprintf(stderr, "Replay failed: %s\n", e.what()); emscripten_force_exit(1); }
    }
    void tickLater() { emscripten_async_call(tickCallback, this, 1); }
    void tick() {
        if (emscripten_get_now() > deadline) throw std::runtime_error("Replay sequence exceeded55 seconds");
        const auto state = graph->preparation();
        if (state.state == Fsr31::Preparation::State::failed) throw std::runtime_error(state.detail);
        if (state.state != Fsr31::Preparation::State::ready) { tickLater(); return; }
        if (!bound) { graph->bindInputs(inputs()); bound = true; tickLater(); return; }
        runFrame();
    }
    void upload(unsigned index, const void* data, std::size_t bytes, unsigned bpp) {
        const auto texture = images[index].texture;
        const wgpu::TexelCopyTextureInfo to{.texture = texture};
        const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = texture.GetWidth() * bpp, .rowsPerImage = texture.GetHeight()};
        const wgpu::Extent3D size{texture.GetWidth(), texture.GetHeight(), 1};
        gpu.GetQueue().WriteTexture(&to, data, bytes, &layout, &size);
    }
    void runFrame() {
        checkContext = std::string(tiers[tierIndex] == UpscaleFormatTier::wide ? "wide" : "narrow") + " sequence=" + sequence().name +
            " frame=" + std::to_string(frame + 1) + (replay ? " recorded" : " direct");
        current = fixture(sequence(), frame);
        if (replay) current = decodeRecorded(encodeRecorded(current));
        upload(0, current.color.data(), current.color.size() * 2, 8);
        upload(2, current.motion.data(), current.motion.size() * 2, 8);
        upload(3, current.masks.data(), current.masks.size(), 2);
        upload(5, &current.exposure, sizeof(current.exposure), 4);
        upload(6, current.depth.data(), current.depth.size() * 4, 4);
        if (!replay && frame == 0) {
            const auto before = graph->bytes();
            refuse = true;
            try { graph->prepare({128, 128}, {192, 192}); expect(false, "injected allocator refusal"); }
            catch (const std::bad_alloc&) {}
            expect(graph->bytes() == before, "refused replacement keeps old history allocation");
            auto wrong = inputs(); wrong.result = wrong.motion;
            rejects([&] { graph->bindInputs(wrong); }, "result");
        }
        const auto count = allocations;
        if (!replay && frame == 1) {
            const auto abandoned = gpu.CreateCommandEncoder();
            auto cut = constants(current); cut.reset = 1; cut.deltaPreExposure = 2;
            const auto ticket = graph->encode(abandoned, cut);
            graph->discarded(ticket); // No Submit: prior histories and parity must survive.
            rejects([&] { graph->submitted(ticket); }, "stale");
        }
        const auto encoder = gpu.CreateCommandEncoder();
        const wgpu::RenderPassDepthStencilAttachment target{.view = depthView, .depthLoadOp = wgpu::LoadOp::Clear,
            .depthStoreOp = wgpu::StoreOp::Store, .depthClearValue = 1};
        const wgpu::RenderPassDescriptor depthPass{.label = "Replay depth upload", .depthStencilAttachment = &target};
        auto draw = encoder.BeginRenderPass(&depthPass);
        draw.SetPipeline(uploadDepth); draw.SetBindGroup(0, uploadGroup); draw.Draw(3); draw.End();
        const auto ticket = graph->encode(encoder, constants(current));
        expect(allocations == count + (trace && !replay && frame == 0 ? 1u : 0u), "encode allocates no GPU images/buffers except the first opt-in trace readback");
        std::uint64_t payload = graph->bytes() + (trace ? trace->readback.bytes : 0);
        for (const auto& image : images) payload += image.bytes;
        expect(payload < 16 * mib, "active replay GPU payload is below 16 MiB including trace");
        const wgpu::TexelCopyTextureInfo from{.texture = images[4].texture};
        const wgpu::TexelCopyBufferInfo to{.layout = {.bytesPerRow = rowBytes, .rowsPerImage = current.outputSize.height}, .buffer = images[7].buffer};
        const wgpu::Extent3D extent{current.outputSize.width, current.outputSize.height, 1};
        encoder.CopyTextureToBuffer(&from, &to, &extent);
        const auto command = encoder.Finish();
        gpu.GetQueue().Submit(1, &command); graph->submitted(ticket);
        const auto buffer = images[7].buffer;
        buffer.MapAsync(wgpu::MapMode::Read, 0, images[7].bytes, wgpu::CallbackMode::AllowSpontaneous,
            [this, buffer](wgpu::MapAsyncStatus status, wgpu::StringView why) {
                if (status != wgpu::MapAsyncStatus::Success) {
                    std::fprintf(stderr, "Replay readback failed: %s\n", std::string(std::string_view(why)).c_str()); emscripten_force_exit(1); return;
                }
                try { received(buffer); }
                catch (const std::exception& e) { std::fprintf(stderr, "Replay comparison failed: %s\n", e.what()); emscripten_force_exit(1); }
            });
    }
    void received(const wgpu::Buffer& buffer) {
        const auto* data = static_cast<const std::byte*>(buffer.GetConstMappedRange());
        std::vector<std::uint16_t> result(std::size_t(current.outputSize.width) * current.outputSize.height * 4);
        for (unsigned y = 0; y != current.outputSize.height; ++y)
            std::memcpy(result.data() + std::size_t(y) * current.outputSize.width * 4, data + std::size_t(y) * rowBytes, current.outputSize.width * 8);
        buffer.Unmap();
        if (trace && !replay) trace->receive(tierName(), sequence().name, frame + 1,
            [this, result = std::move(result)]() mutable { completeFrame(std::move(result)); });
        else completeFrame(std::move(result));
    }
    void completeFrame(std::vector<std::uint16_t> result) {
        if (replay) expect(result == baseline[frame], "serialized replay equals direct inputs, including discarded reset");
        else baseline[frame] = result;
        bool finite = true, alphaCorrect = true, empty = true;
        for (unsigned y = 0; y != current.outputSize.height; ++y) for (unsigned x = 0; x != current.outputSize.width; ++x) {
            const auto p = (std::size_t(y) * current.outputSize.width + x) * 4;
            for (unsigned c = 0; c != 4; ++c) finite &= std::isfinite(fromHalf(result[p + c]));
            for (unsigned c = 0; c != 3; ++c) empty &= std::abs(fromHalf(result[p + c])) < 1e-5f;
            const auto qx = std::clamp(int(std::floor((x + .5f) * current.renderSize.width / current.outputSize.width + current.jitter[0])), 0, int(current.renderSize.width) - 1);
            const auto qy = std::clamp(int(std::floor((y + .5f) * current.renderSize.height / current.outputSize.height + current.jitter[1])), 0, int(current.renderSize.height) - 1);
            const auto z = current.depth[std::size_t(qy) * current.sceneSize.width + qx];
            const auto expected = z == 1 ? 0.f : std::min(65504.f, std::abs(current.deviceToViewDepth[1] / (z - current.deviceToViewDepth[0])));
            alphaCorrect &= std::abs(fromHalf(result[p + 3]) - expected) <= std::max(.001f, expected * .001f);
        }
        expect(finite, "result has no NaN/infinity");
        expect(alphaCorrect, "result alpha carries engine-unit depth even at .01 metre scale");
        if (sequence().scene == Scene::empty) expect(empty, "empty input stays black");
        if (!replay) {
            static_assert(std::endian::native == std::endian::little);
            const auto reference = exactReference(sequence(), frame);
            const auto recorded = encodeRecorded(current);
            const auto exportBytes = [&](const char* extension, const void* bytes, std::size_t count) {
                replay_export(tierName(), sequence().name, frame + 1, sequence().frames, extension,
                    current.renderSize.width, current.renderSize.height, current.outputSize.width, current.outputSize.height, bytes, unsigned(count));
            };
            exportBytes("rsup", recorded.data(), recorded.size());
            exportBytes("rgba16f", result.data(), result.size() * sizeof(std::uint16_t));
            exportBytes("reference.rgb32f", reference.data(), reference.size() * sizeof(float));
            quality.add(result, current, sequence(), reference, tierName(), frame);
        }
        if (++frame != sequence().frames) { tickLater(); return; }
        if (!replay) {
            quality.finish(tierName(), sequence());
            // A replay starts at the same first-execution state, not an ordinary camera
            // cut (AMD deliberately retains previous luma across a cut).
            replay = true; frame = 0; bound = false;
            graph = std::make_unique<Fsr31>(allocator, loader(), tiers[tierIndex]);
            graph->prepare(current.renderSize, current.outputSize);
            tickLater(); return;
        }
        std::printf("CHECK PASS: %s %s sequence completed in %.3f seconds\n", tierName(), sequence().name, (emscripten_get_now() - (deadline - 55000)) / 1000);
        if (++caseIndex != cases.size()) { startCase(); return; }
        // Check the outer test scopes after readback. Nonnull handles and an empty
        // picture alone cannot turn an asynchronous validation error into a pass.
        for (unsigned i = 0; i != 3; ++i)
            gpu.PopErrorScope(wgpu::CallbackMode::AllowSpontaneous,
                [this](wgpu::PopErrorScopeStatus status, wgpu::ErrorType type, wgpu::StringView why) {
                    if (status != wgpu::PopErrorScopeStatus::Success || type != wgpu::ErrorType::NoError) {
                        ++failures; std::fprintf(stderr, "Replay GPU scope failed: %s\n", std::string(std::string_view(why)).c_str());
                    }
                    if (--finalScopes == 0) emscripten_async_call([](void*) {
                        expect(!replay_gpu_failed(), "no device loss or uncaptured WebGPU error");
                        std::puts(failures ? "Replay failed." : "Replay functional checks passed; exit 0 means the port runs correctly, not picture quality. Waiting for the AMD reference.");
                        emscripten_force_exit(failures ? 1 : 0);
                    }, nullptr, 0);
                });
    }
};
std::unique_ptr<Replay> runner;
} // namespace

int main() {
    try {
        codecChecks();
        auto device = wgpu::Device::Acquire(emscripten_webgpu_get_device());
        if (!device) throw std::runtime_error("Replay needs a host-provided WebGPU device");
        replay_watch_device();
        for (auto filter : {wgpu::ErrorFilter::Internal, wgpu::ErrorFilter::OutOfMemory, wgpu::ErrorFilter::Validation}) device.PushErrorScope(filter);
        runner = std::make_unique<Replay>(std::move(device));
        runner->startCase();
        emscripten_exit_with_live_runtime();
    } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
}
