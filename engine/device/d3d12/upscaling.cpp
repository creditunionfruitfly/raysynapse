#include "upscaling.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace engine::gpu::d3d12 {
namespace {
namespace sr = upscaling;
namespace fsr = sr::fsr31;
using R = fsr::Resource;
using F = fsr::Format;
using K = fsr::ExtentKind;
using P = fsr::Pass;
using State = Fsr31::Preparation::State;
constexpr std::size_t passCount = std::size(fsr::passes);
constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto write = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr UINT frameStride = 1536; // CBVs at 0/256, reset data 512, texture row 1024.
constexpr UINT maxOwned = 24;
[[noreturn]] void bad(const std::string& field) { throw std::invalid_argument("FSR D3D12: " + field); }
unsigned divUp(unsigned a, unsigned b) { return (a + b - 1) / b; }
std::array<std::int32_t, 2> ints(sr::Extent e) { return {std::int32_t(e.width), std::int32_t(e.height)}; }
DXGI_FORMAT format(F f) {
    switch (f) {
    case F::r8Unorm: return DXGI_FORMAT_R8_UNORM;
    case F::rg8Unorm: return DXGI_FORMAT_R8G8_UNORM;
    case F::rgba8Unorm: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case F::r16Float: return DXGI_FORMAT_R16_FLOAT;
    case F::rg16Float: return DXGI_FORMAT_R16G16_FLOAT;
    case F::rgba16Float: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case F::r32Float: case F::depth32Float: return DXGI_FORMAT_R32_FLOAT;
    default: bad("buffer has no texture format");
    }
}
sr::Extent extent(K k, sr::Extent r, sr::Extent d) {
    unsigned divisor = 1;
    switch (k) {
    case K::render: return r;
    case K::output: return d;
    case K::half: divisor = 2; break;
    case K::quarter: divisor = 4; break;
    case K::eighth: divisor = 8; break;
    case K::sixtyFourth: divisor = 64; break;
    case K::one: return {1, 1};
    default: bad("buffer has no texture extent");
    }
    return {std::max(1u, r.width / divisor), std::max(1u, r.height / divisor)};
}
void finite(float value, const char* field, bool positive = false) {
    if (!std::isfinite(value) || (positive && value <= 0)) bad(field);
}
void validate(const fsr::Constants& c) {
    for (float v : c.deviceToViewDepth) finite(v, "deviceToViewDepth");
    if (c.deviceToViewDepth[1] == 0 || c.deviceToViewDepth[2] == 0 || c.deviceToViewDepth[3] == 0) bad("degenerate deviceToViewDepth");
    for (float v : c.jitter) { finite(v, "jitter"); if (std::abs(v) > 1) bad("jitter range"); }
    for (float v : c.previousJitter) { finite(v, "previousJitter"); if (std::abs(v) > 1) bad("previousJitter range"); }
    for (float v : c.motionVectorScale) if (v != 1) bad("motionVectorScale must be UV (1,1)");
    for (float v : c.motionVectorJitterCancellation) if (v != 0) bad("motion must exclude jitter");
    finite(c.tanHalfFov, "tanHalfFov", true); finite(c.jitterPhaseCount, "jitterPhaseCount", true);
    finite(c.deltaTime, "deltaTime"); if (c.deltaTime < 0 || c.deltaTime > 1) bad("deltaTime range");
    finite(c.deltaPreExposure, "deltaPreExposure", true); finite(c.viewSpaceToMeters, "viewSpaceToMeters", true);
    finite(c.frameIndex, "frameIndex"); if (c.frameIndex < 0) bad("frameIndex range");
    finite(c.velocityFactor, "velocityFactor"); finite(c.reactivenessScale, "reactivenessScale");
    finite(c.shadingChangeScale, "shadingChangeScale"); finite(c.accumulationAddedPerFrame, "accumulationAddedPerFrame");
    finite(c.minDisocclusionAccumulation, "minDisocclusionAccumulation");
    if (c.invertedDepth > 1 || c.reset > 1) bad("depth/reset flags");
}
bool same(const Fsr31::Inputs& a, const Fsr31::Inputs& b) {
    return a.color.Get() == b.color.Get() && a.depth.Get() == b.depth.Get() && a.motion.Get() == b.motion.Get() &&
           a.masks.Get() == b.masks.Get() && a.result.Get() == b.result.Get() && a.exposure.Get() == b.exposure.Get();
}
void uavBarrier(List& list, ID3D12Resource& resource) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = &resource;
    list.ResourceBarrier(1, &barrier);
}
struct Refused : std::runtime_error { using std::runtime_error::runtime_error; };
} // namespace

struct Fsr31::Programs {
    struct Program {
        ComPtr<ID3D12RootSignature> root;
        Pipeline pipeline;
        UINT first = 0;
    };
    Context& context;
    std::array<Program, passCount> programs;
    UINT descriptorsPerParity = 0;
    Preparation status;
    Programs(Context& c, const std::filesystem::path& directory) : context(c) {
        try {
            // All typed writes need only STORE support: the port never reads a UAV.
            for (const F f : {F::r8Unorm, F::r16Float, F::rg16Float, F::rgba8Unorm, F::rgba16Float, F::r32Float}) {
                D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format(f)};
                const auto checked = context.gpu->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support));
                constexpr auto needed = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_LOAD |
                                        D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW;
                if (FAILED(checked) || (support.Support1 & needed) != needed ||
                    (f != F::r32Float && !(support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE)) ||
                    !(support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE)) {
                    status = {State::failed, "FSR narrow texture format is unsupported: " + std::to_string(unsigned(format(f))),
                              UpscaleReason::hardwareUnsupported};
                    return;
                }
            }
            for (const auto& info : fsr::passes) {
                const auto path = directory / (std::string(info.shaderStem) + "-narrow.dxil");
                if (!std::filesystem::is_regular_file(path)) {
                    status = {State::failed, "FSR program missing: " + path.filename().string(), UpscaleReason::programMissing};
                    return;
                }
            }
            for (const auto& info : fsr::passes) {
                auto& p = programs[unsigned(info.pass)];
                p.first = descriptorsPerParity;
                descriptorsPerParity += UINT(info.bindings.size());
                std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
                ranges.reserve(info.bindings.size());
                std::vector<D3D12_ROOT_PARAMETER> parameters{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0)};
                if (info.reductionConstants) parameters.push_back(descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 1));
                for (const auto& b : info.bindings) {
                    const bool srv = b.kind == fsr::BindingKind::sampled || b.kind == fsr::BindingKind::readBuffer;
                    ranges.push_back({srv ? D3D12_DESCRIPTOR_RANGE_TYPE_SRV : D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
                                      1, b.binding, b.group, 0});
                    parameters.push_back(table(ranges.back()));
                }
                const auto linear = sampler(0, D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
                p.root = signature(*context.gpu.Get(), parameters,
                                   info.linearSampler ? std::span(&linear, 1) : std::span<const D3D12_STATIC_SAMPLER_DESC>{});
                const Shader code(directory / (std::string(info.shaderStem) + "-narrow.dxil"));
                D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
                desc.pRootSignature = p.root.Get(); desc.CS = code.code();
                p.pipeline = build(context, desc, "Create FSR 3.1 compute pass");
            }
            status = {State::ready, {}};
        } catch (const DeviceLost&) { throw; }
          catch (const std::bad_alloc&) { status = {State::failed, "FSR program preparation has no CPU memory", UpscaleReason::memoryRefused}; }
          catch (const std::exception& e) { status = {State::failed, e.what(), UpscaleReason::evaluationFailed}; }
    }
};

struct Fsr31::Impl {
    struct Request {
        R resource;
        unsigned copy;
        std::string label;
        D3D12_RESOURCE_DESC desc;
        D3D12_HEAP_TYPE heap = D3D12_HEAP_TYPE_DEFAULT;
        UINT64 bytes = 0;
    };
    struct Owned {
        R resource;
        unsigned copy;
        Resource image;
        UINT firstRtv = 0;
    };
    struct Bindings {
        Inputs inputs;
        sr::Extent scene;
        Descriptors heap;
        UINT64 serial = 0;
    };
    struct Set {
        sr::Extent render, output;
        std::vector<Owned> owned;
        Resource upload, exposure;
        Descriptors rtvs;
        UINT64 bytes = 0, serial = 0;
        std::unique_ptr<Bindings> bindings;
    };
    std::shared_ptr<const Programs> shared;
    Context& context;
    const std::array<Programs::Program, passCount>& programs;
    const UINT descriptorsPerParity;
    std::unique_ptr<Set> set;
    std::vector<std::unique_ptr<Set>> retiring;
    std::vector<std::unique_ptr<Bindings>> oldBindings;
    Preparation status;
    const bool programsReady;
    bool hadFrame = false, resetPending = true;
    bool exposureInitialized = false, pendingDefaultExposure = false;
    unsigned previous = 0;
    float frameAge = 0, pendingAge = 0;
    std::uint64_t serial = 0, pending = 0;
    UINT64 lastSubmission = 0;

    explicit Impl(std::shared_ptr<const Programs> prepared)
        : shared(std::move(prepared)), context(shared->context), programs(shared->programs),
          descriptorsPerParity(shared->descriptorsPerParity), programsReady(shared->status.state == State::ready) {
        if (!programsReady) status = shared->status;
    }
    ~Impl() {
        // The enclosing transport normally drains first. Standalone users may
        // destroy a graph after submission; teardown is the sole blocking path.
        try { if (lastSubmission) context.wait(lastSubmission); } catch (...) {}
    }
    void collect() {
        std::erase_if(retiring, [&](const auto& old) { return !old->serial || context.finished(old->serial); });
        std::erase_if(oldBindings, [&](const auto& old) { return !old->serial || context.finished(old->serial); });
    }
    std::uint64_t bytes() const {
        UINT64 result = set ? set->bytes : 0;
        for (const auto& old : retiring) result += old->bytes;
        return result;
    }
    void retire() {
        if (set) retiring.push_back(std::move(set));
        previous = 0; frameAge = 0; hadFrame = false; resetPending = true; exposureInitialized = false;
        collect();
    }
    std::vector<Request> requests(sr::Extent render, sr::Extent output) const {
        std::vector<Request> result;
        for (const auto& info : fsr::resourceInfos) {
            if (info.resource == R::result || info.resource == R::shadingMip1 || info.resource == R::shadingMip2) continue;
            for (unsigned copy = 0; copy != info.copies; ++copy) {
                const auto f = info.narrow;
                D3D12_RESOURCE_DESC desc{};
                if (f == F::u32 || f == F::float4) {
                    const UINT64 bytes = info.extent == K::lockWords ? 4 * ((UINT64(output.width) * output.height + 3) / 4) :
                        info.extent == K::renderWords ? 4ull * render.width * render.height : 16;
                    desc = bufferDesc(bytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
                } else {
                    const auto size = extent(info.extent, render, output);
                    desc = imageDesc(size.width, size.height, format(f),
                                     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                     info.resource == R::shadingMip0 ? 3 : 1);
                }
                result.push_back({info.resource, copy, "FSR " + std::string(info.name) + " " + std::to_string(copy), desc});
            }
        }
        result.push_back({R::color, 0, "FSR frame constants", bufferDesc(frameStride * FRAME_COUNT + context.reach(D3D12_HEAP_TYPE_UPLOAD),
                          D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_UPLOAD});
        result.push_back({R::exposure, 0, "FSR default exposure", imageDesc(1, 1, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE)});
        for (auto& request : result) request.bytes = context.gpu->GetResourceAllocationInfo(0, 1, &request.desc).SizeInBytes;
        return result;
    }
    bool prepare(sr::Extent render, sr::Extent output, std::uint64_t budget) {
        if (pending) bad("prepare while a ticket is pending");
        if (!sr::fsrSize(render, output)) bad("render/output size");
        collect();
        if (!programsReady) return false;
        budget = std::min(budget, sr::viewBudget);
        if (set && set->render == render && set->output == output) {
            if (bytes() > budget) {
                status = {State::failed, sr::budgetDetail("FSR live and retiring graph", bytes(), budget), UpscaleReason::memoryBudget};
                return false;
            }
            status = {State::ready, {}};
            return true;
        }
        const auto planned = requests(render, output);
        UINT64 required = 0;
        for (const auto& request : planned) {
            if (request.bytes == std::numeric_limits<UINT64>::max()) {
                status = {State::failed, "FSR resource exceeds device limits: " + request.label, UpscaleReason::limits};
                return false;
            }
            required += request.bytes;
        }
        if (required > budget) {
            status = {State::failed, sr::budgetDetail("FSR aligned graph", required, budget), UpscaleReason::memoryBudget};
            return false;
        }
        if (bytes() > budget - required) {
            // A replacement may fit by itself without fitting beside the old
            // graph. Retire it while the caller retains its completed picture.
            retire();
            if (bytes() > budget - required) {
                status = {State::pending, "FSR waits for the preceding view's memory to retire", UpscaleReason::none};
                return false;
            }
        }
        try {
            auto next = std::make_unique<Set>();
            next->render = render; next->output = output;
            next->owned.reserve(maxOwned);
            UINT rtvCount = 0;
            for (const auto& request : planned) {
                const std::wstring name(request.label.begin(), request.label.end());
                Resource resource;
                if (request.desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
                    resource = context.tryBuffer(request.desc.Width - context.reach(request.heap),
                        request.heap == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON,
                        request.heap, name, request.desc.Flags);
                } else {
                    D3D12_CLEAR_VALUE clear{};
                    clear.Format = request.desc.Format;
                    resource = context.tryCreate(request.desc, D3D12_RESOURCE_STATE_COMMON, request.heap, name,
                        request.desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET ? &clear : nullptr);
                }
                if (!resource) throw Refused("FSR allocation refused: " + request.label);
                next->bytes += request.bytes;
                if (request.resource == R::color) next->upload = std::move(resource);
                else if (request.resource == R::exposure) next->exposure = std::move(resource);
                else {
                    next->owned.push_back({request.resource, request.copy, std::move(resource), rtvCount});
                    if (request.desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D) rtvCount += request.desc.MipLevels;
                }
            }
            if (next->owned.size() > maxOwned) throw std::logic_error("FSR resource state capacity");
            next->rtvs.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, rtvCount);
            for (const auto& owned : next->owned) {
                const auto desc = owned.image->GetDesc();
                if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) continue;
                for (UINT mip = 0; mip != desc.MipLevels; ++mip) {
                    D3D12_RENDER_TARGET_VIEW_DESC view{};
                    view.Format = desc.Format; view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                    view.Texture2D.MipSlice = mip;
                    context.gpu->CreateRenderTargetView(owned.image.Get(), &view, next->rtvs.cpu(owned.firstRtv + mip));
                }
            }
            retire();
            set = std::move(next);
            status = {State::ready, {}};
            return true;
        } catch (const Refused& error) {
            status = {State::failed, error.what(), UpscaleReason::memoryRefused};
        } catch (const std::bad_alloc&) {
            status = {State::failed, "FSR setup has no CPU memory for its resource descriptors", UpscaleReason::memoryRefused};
        }
        return false;
    }
    std::size_t index(R resource, unsigned parity) const {
        unsigned copy = 0;
        switch (resource) {
        case R::previousAccumulation: case R::previousLuma: case R::previousColorHistory: case R::previousLumaHistory: copy = parity; break;
        case R::newAccumulation: resource = R::previousAccumulation; copy = parity ^ 1; break;
        case R::currentLuma: resource = R::previousLuma; copy = parity ^ 1; break;
        case R::newColorHistory: resource = R::previousColorHistory; copy = parity ^ 1; break;
        case R::newLumaHistory: resource = R::previousLumaHistory; copy = parity ^ 1; break;
        case R::instability: resource = R::farthestDepth; break;
        case R::shadingPyramid: case R::shadingMip1: case R::shadingMip2: resource = R::shadingMip0; break;
        default: break;
        }
        for (std::size_t i = 0; i != set->owned.size(); ++i)
            if (set->owned[i].resource == resource && set->owned[i].copy == copy) return i;
        bad("unbound internal resource");
    }
    ID3D12Resource* resource(const Inputs& inputs, R r, unsigned parity) const {
        switch (r) {
        case R::color: return inputs.color.Get();
        case R::depth: return inputs.depth.Get();
        case R::motion: return inputs.motion.Get();
        case R::masks: return inputs.masks.Get();
        case R::exposure: return inputs.exposure ? inputs.exposure.Get() : set->exposure.Get();
        case R::result: return inputs.result.Get();
        default: return set->owned[index(r, parity)].image.Get();
        }
    }
    void bindInputs(const Inputs& inputs) {
        if (pending) bad("bindInputs while a ticket is pending");
        collect();
        if (!set || !programsReady) bad("bindInputs before preparation");
        if (set->bindings && same(set->bindings->inputs, inputs)) return;
        if (!inputs.depth) bad("depth");
        const auto depthDesc = inputs.depth->GetDesc();
        const sr::Extent scene{unsigned(depthDesc.Width), depthDesc.Height};
        if (scene.width < set->render.width || scene.height < set->render.height) bad("scene render rectangle");
        const auto checkImage = [](const Resource& image, sr::Extent size, DXGI_FORMAT fmt, const char* field, bool uav = false) {
            if (!image) bad(field);
            const auto d = image->GetDesc();
            if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.Width != size.width || d.Height != size.height ||
                d.DepthOrArraySize != 1 || d.SampleDesc.Count != 1 || d.Format != fmt ||
                (d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) ||
                (uav && !(d.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))) bad(field);
        };
        checkImage(inputs.color, set->render, HDR_FORMAT, "color");
        // A typed D32 allocation cannot legally expose an R32_FLOAT SRV.
        if (depthDesc.Format != DXGI_FORMAT_R32_TYPELESS && depthDesc.Format != DXGI_FORMAT_R32_FLOAT) bad("depth requires R32_TYPELESS");
        checkImage(inputs.depth, scene, depthDesc.Format, "depth");
        checkImage(inputs.motion, scene, HDR_FORMAT, "motion");
        checkImage(inputs.masks, scene, DXGI_FORMAT_R8G8_UNORM, "masks");
        checkImage(inputs.result, set->output, HDR_FORMAT, "result", true);
        if (inputs.exposure) checkImage(inputs.exposure, {1, 1}, DXGI_FORMAT_R32_FLOAT, "exposure");
        for (auto* image : {inputs.color.Get(), inputs.depth.Get(), inputs.motion.Get(), inputs.masks.Get(), inputs.exposure.Get()})
            if (image == inputs.result.Get()) bad("result must not alias an input");
        auto next = std::make_unique<Bindings>();
        next->inputs = inputs; next->scene = scene;
        next->heap.create(*context.gpu.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * descriptorsPerParity);
        for (unsigned parity = 0; parity != 2; ++parity) {
            for (const auto& info : fsr::passes) {
                UINT slot = parity * descriptorsPerParity + programs[unsigned(info.pass)].first;
                for (const auto& b : info.bindings) {
                    auto* image = resource(inputs, b.resource, parity);
                    const auto desc = image->GetDesc();
                    const bool buffer = desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER;
                    const UINT stride = b.resource == R::frameInfo ? 16 : 4;
                    const bool sampled = b.kind == fsr::BindingKind::sampled || b.kind == fsr::BindingKind::readBuffer;
                    if (sampled) {
                        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
                        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                        if (buffer) {
                            view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                            view.Buffer.NumElements = UINT(desc.Width / stride); view.Buffer.StructureByteStride = stride;
                        } else {
                            view.Format = b.resource == R::depth ? DXGI_FORMAT_R32_FLOAT : desc.Format;
                            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                            view.Texture2D.MipLevels = b.resource == R::shadingPyramid ? 3 : 1;
                        }
                        context.gpu->CreateShaderResourceView(image, &view, next->heap.cpu(slot));
                    } else {
                        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
                        if (buffer) {
                            view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                            view.Buffer.NumElements = UINT(desc.Width / stride); view.Buffer.StructureByteStride = stride;
                        } else {
                            view.Format = desc.Format; view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                            if (b.resource >= R::shadingMip0 && b.resource <= R::shadingMip2)
                                view.Texture2D.MipSlice = unsigned(b.resource) - unsigned(R::shadingMip0);
                        }
                        context.gpu->CreateUnorderedAccessView(image, nullptr, &view, next->heap.cpu(slot));
                    }
                    ++slot;
                }
            }
        }
        if (set->bindings) oldBindings.push_back(std::move(set->bindings));
        set->bindings = std::move(next);
    }
    Ticket encode(List& list, fsr::Constants c, UINT flight) {
        if (!set || !set->bindings || !programsReady) bad("inputs are not ready");
        if (pending || flight >= FRAME_COUNT) bad("flight/pending ticket");
        validate(c);
        const bool resetting = resetPending || !hadFrame || c.reset;
        c.renderSize = c.previousRenderSize = c.maxRenderSize = ints(set->render);
        c.upscaleSize = c.previousUpscaleSize = c.maxUpscaleSize = ints(set->output);
        c.sceneAttachmentSize = ints(set->bindings->scene);
        c.downscaleFactor = {float(set->render.width) / float(set->output.width), float(set->render.height) / float(set->output.height)};
        c.reset = unsigned(resetting);
        c.frameIndex = pendingAge = resetting ? 0 : frameAge + 1;
        if (!hadFrame) c.deltaPreExposure = 1;
        const fsr::ReductionConstants reduction{.mipCount = sr::reductionMipCount(set->render),
            .numWorkGroups = divUp(set->render.width, 64) * divUp(set->render.height, 64),
            .renderSize = {set->render.width, set->render.height}};
        const UINT64 base = UINT64(flight) * frameStride;
        {
            const Mapping mapped(*set->upload.Get());
            auto* data = mapped.data() + base;
            std::memset(data, 0, frameStride);
            std::memcpy(data, &c, sizeof(c));
            std::memcpy(data + 256, &reduction, sizeof(reduction));
            std::memcpy(data + 512, fsr::resetFrameInfo.data(), sizeof(fsr::resetFrameInfo));
            constexpr float one = 1;
            std::memcpy(data + 1024, &one, sizeof(one));
        }
        // States are local to the unsent list. Every owned image/buffer starts
        // and ends COMMON, so a discarded list has no CPU state to roll back.
        std::array<D3D12_RESOURCE_STATES, maxOwned> states{};
        const auto change = [&](std::size_t i, D3D12_RESOURCE_STATES after) {
            if (states[i] != after) transition(list, *set->owned[i].image.Get(), states[i], after);
            states[i] = after;
        };
        if (resetting) {
            const float zero[4]{};
            for (std::size_t i = 0; i != set->owned.size(); ++i) {
                const auto& owned = set->owned[i];
                const auto desc = owned.image->GetDesc();
                if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) continue;
                if (hadFrame && !(owned.resource == R::previousAccumulation && owned.copy == previous) && owned.resource != R::lumaSummary) continue;
                change(i, D3D12_RESOURCE_STATE_RENDER_TARGET);
                for (UINT mip = 0; mip != desc.MipLevels; ++mip)
                    list.ClearRenderTargetView(set->rtvs.cpu(owned.firstRtv + mip), zero, 0, nullptr);
            }
            const auto frame = index(R::frameInfo, previous);
            change(frame, D3D12_RESOURCE_STATE_COPY_DEST);
            list.CopyBufferRegion(set->owned[frame].image.Get(), 0, set->upload.Get(), base + 512, sizeof(fsr::resetFrameInfo));
        }
        pendingDefaultExposure = !set->bindings->inputs.exposure;
        if (pendingDefaultExposure) {
            if (!exposureInitialized) {
                transition(list, *set->exposure.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                from.pResource = set->upload.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                from.PlacedFootprint = {base + 1024, {DXGI_FORMAT_R32_FLOAT, 1, 1, 1, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT}};
                to.pResource = set->exposure.Get(); to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                list.CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                transition(list, *set->exposure.Get(), D3D12_RESOURCE_STATE_COPY_DEST, read);
            } else transition(list, *set->exposure.Get(), D3D12_RESOURCE_STATE_COMMON, read);
        }
        auto& bindings = *set->bindings;
        ID3D12DescriptorHeap* heaps[]{bindings.heap.get()};
        list.SetDescriptorHeaps(1, heaps);
        for (const auto& info : fsr::passes) {
            if (info.pass == P::lumaGlobal && reduction.mipCount <= 6) continue;
            const auto& program = programs[unsigned(info.pass)];
            const TimedPass timed(list, info.shaderStem.data());
            // All three shading mip UAVs are one resource. A whole-resource
            // transition is enough, and no pass samples it while it is written.
            for (const auto& b : info.bindings) {
                if (b.resource <= R::exposure || b.resource == R::result) continue;
                change(index(b.resource, previous),
                       b.kind == fsr::BindingKind::sampled || b.kind == fsr::BindingKind::readBuffer ? read : write);
            }
            list.SetComputeRootSignature(program.root.Get());
            list.SetPipelineState(program.pipeline.Get());
            list.SetComputeRootConstantBufferView(0, set->upload->GetGPUVirtualAddress() + base);
            UINT root = 1;
            if (info.reductionConstants) list.SetComputeRootConstantBufferView(root++, set->upload->GetGPUVirtualAddress() + base + 256);
            UINT slot = previous * descriptorsPerParity + program.first;
            for (std::size_t i = 0; i != info.bindings.size(); ++i) list.SetComputeRootDescriptorTable(root++, bindings.heap.gpu(slot++));
            unsigned x = 1, y = 1;
            if (info.pass == P::clear) {
                const auto groups = divUp(std::max(set->render.width * set->render.height,
                    divUp(set->output.width * set->output.height, 4)), 256);
                x = std::min(256u, groups); y = divUp(groups, 256);
            } else if (info.pass == P::lumaTile || info.pass == P::shadingPyramid) {
                x = divUp(set->render.width, 64); y = divUp(set->render.height, 64);
            } else if (info.pass != P::lumaGlobal) {
                const auto size = info.pass == P::accumulate ? set->output :
                    info.pass == P::shadingChange ? extent(K::half, set->render, set->output) : set->render;
                x = divUp(size.width, 8); y = divUp(size.height, 8);
            }
            list.Dispatch(x, y, 1);
            std::array<bool, maxOwned> ordered{};
            for (const auto& b : info.bindings) {
                if (b.kind == fsr::BindingKind::sampled || b.kind == fsr::BindingKind::readBuffer) continue;
                if (b.resource == R::result) { uavBarrier(list, *bindings.inputs.result.Get()); continue; }
                const auto i = index(b.resource, previous);
                if (!std::exchange(ordered[i], true)) uavBarrier(list, *set->owned[i].image.Get());
            }
        }
        for (std::size_t i = 0; i != set->owned.size(); ++i) change(i, D3D12_RESOURCE_STATE_COMMON);
        if (!bindings.inputs.exposure) transition(list, *set->exposure.Get(), read, D3D12_RESOURCE_STATE_COMMON);
        transition(list, *bindings.inputs.result.Get(), write, read);
        pending = ++serial;
        return {pending};
    }
};

std::shared_ptr<const Fsr31::Programs> Fsr31::preparePrograms(Context& context, const std::filesystem::path& directory) {
    return std::make_shared<const Programs>(context, directory);
}
Fsr31::Preparation Fsr31::programState(const Programs& programs) { return programs.status; }
Fsr31::Fsr31(std::shared_ptr<const Programs> programs) {
    if (!programs) bad("prepared programs");
    impl = std::make_unique<Impl>(std::move(programs));
}
Fsr31::~Fsr31() = default;
bool Fsr31::prepare(Extent render, Extent output, std::uint64_t budget) { return impl->prepare(render, output, budget); }
Fsr31::Preparation Fsr31::preparation() { impl->collect(); return impl->status; }
void Fsr31::bindInputs(const Inputs& inputs) { impl->bindInputs(inputs); }
Fsr31::Ticket Fsr31::encode(List& list, upscaling::fsr31::Constants constants, UINT flight) { return impl->encode(list, constants, flight); }
void Fsr31::submitted(Ticket ticket, UINT64 serial) {
    if (!ticket.value || ticket.value != impl->pending || !serial) bad("stale submitted ticket");
    impl->pending = 0; impl->previous ^= 1; impl->frameAge = impl->pendingAge;
    impl->hadFrame = true; impl->resetPending = false;
    if (impl->pendingDefaultExposure) impl->exposureInitialized = true;
    impl->set->serial = impl->set->bindings->serial = impl->lastSubmission = serial;
}
void Fsr31::discarded(Ticket ticket) {
    if (!ticket.value || ticket.value != impl->pending) bad("stale discarded ticket");
    impl->pending = 0;
}
void Fsr31::reset() { if (impl->pending) bad("reset while a ticket is pending"); impl->resetPending = true; }
void Fsr31::release() {
    if (impl->pending) bad("release while a ticket is pending");
    if (!impl->set) {
        if (impl->programsReady && impl->status.state != State::empty) impl->status = {};
        return;
    }
    impl->retire();
    if (impl->programsReady) impl->status = {};
}
std::uint64_t Fsr31::bytes() const { impl->collect(); return impl->bytes(); }

} // namespace engine::gpu::d3d12
