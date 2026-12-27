#pragma once
// Isolated FSR graph. Pipeline integration and refusal-aware policy are separate work.
#include "own.hpp"
#include "../upscaling/fsr31.hpp"
#include "../upscaling/plan.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace engine::gpu::upscaling {

struct ResourceRequest {
    enum class Kind { texture, buffer } kind = Kind::texture;
    std::string label;
    Extent size{};
    wgpu::TextureFormat format = wgpu::TextureFormat::Undefined;
    wgpu::TextureUsage textureUsage = wgpu::TextureUsage::None;
    unsigned mipLevels = 1;
    wgpu::BufferUsage bufferUsage = wgpu::BufferUsage::None;
    std::uint64_t bytes = 0; // Logical payload, including every mip, or buffer size.
};
struct Allocation {
    wgpu::Texture texture;
    wgpu::Buffer buffer;
    std::uint64_t bytes = 0; // Allocator-accounted bytes; default is logical payload.
    std::shared_ptr<void> lifetime; // Last owner retires the allocation after submitted work.
};

// Every graph/test image and buffer passes through allocate(). An injected function
// may throw a refusal before making a resource; no partial candidate is published.
// A custom lifetime may retire a custom allocation; absent one, Device::retire is used.
// This adapter is deliberately separate from future memory-refused result/policy types.
class ResourceAllocator {
  public:
    using Make = std::function<Allocation(const ResourceRequest&)>;
    explicit ResourceAllocator(engine::webgpu::Device device, Make make = {});
    [[nodiscard]] Allocation allocate(const ResourceRequest&) const;
    [[nodiscard]] const engine::webgpu::Device& device() const { return gpu; }
  private:
    engine::webgpu::Device gpu;
    Make make;
};

// One instance per view; never share histories across windows or render targets.
class Fsr31 {
  public:
    struct Programs; // Immutable device programs/layouts; no view resources.
    using SharedPrograms = std::shared_ptr<const Programs>;
    // Load staged WGSL by stem, e.g. fsr31-accumulate-wide (without extension).
    using Load = std::function<wgpu::ShaderModule(const char*)>;
    struct Inputs {
        wgpu::Texture color, depth, motion, masks, result;
        wgpu::Texture exposure; // Optional R32F 1x1; absent means 1.
    };
    struct Ticket { std::uint64_t value = 0; };
    struct Preparation {
        enum class State { empty, pending, ready, failed } state = State::empty;
        std::string detail;
        UpscaleReason reason = UpscaleReason::none;
    };
    struct TraceResource {
        fsr31::Resource resource;
        wgpu::Texture texture;
        wgpu::Buffer buffer;
        Extent size;
        fsr31::Format format;
        unsigned mipLevel = 0;
    };
    using Trace = std::function<void(const wgpu::CommandEncoder&, fsr31::Pass,
                                    std::span<const TraceResource>)>;
    Fsr31(std::shared_ptr<ResourceAllocator>, const Load&, UpscaleFormatTier);
    // Reuse device programs without recompiling; allocator/history remain private.
    Fsr31(std::shared_ptr<ResourceAllocator>, SharedPrograms);
    // Prepare immutable device programs asynchronously without view images or histories.
    [[nodiscard]] static SharedPrograms preparePrograms(engine::webgpu::Device, const Load&, UpscaleFormatTier);
    [[nodiscard]] static Preparation programState(const Programs&);
    [[nodiscard]] SharedPrograms sharedPrograms() const;
    ~Fsr31();
    Fsr31(const Fsr31&) = delete;
    Fsr31& operator=(const Fsr31&) = delete;
    // Optional diagnostic observer; set before prepare(). Enables CopySrc on owned
    // resources. Called after each compute pass; the span is borrowed for this call.
    // Observer may encode copies only, must not mutate graph/input resources, and owns
    // its readback allocations (through ResourceAllocator) and completion handling.
    // No observer means no copy usage, callbacks, copies or readback allocation.
    void setTrace(Trace);
    // Setup/edit boundary only. Exact same extent is a no-op. Allocate a complete
    // replacement before swapping; failure leaves the old view usable. Overlap bytes
    // must be admitted by the caller's allocator. No silent budget policy here.
    void prepare(Extent render, Extent output);
    // Error scopes complete asynchronously. This promotes a fully checked candidate;
    // ready means WebGPU accepted setup, not that a future allocation cannot fail.
    // While pending/failed, an older prepared set remains usable. Poll from the host
    // loop; never block waiting on this method. A nonnull handle is not proof of success.
    // Accepts a replacement as soon as it is ready. A caller that has images of its own to change with it
    // passes false until those are ready: the accepted size goes on drawing until then.
    [[nodiscard]] Preparation preparation(bool accept = true);
    // Setup/edit boundary after preparation is ready. Caches views and bind groups for
    // both history parities; repeated identical input handles are a no-op. Wait for
    // preparation() again to validate those groups before encoding. A failed change
    // retains the preceding accepted bindings of the same prepared extent.
    void bindInputs(const Inputs&);
    // Single-sample colour R and existing physical scene depth/motion/masks are borrowed
    // until this command buffer completes. Result D is RGBA16F storage+sampled. Alpha
    // carries physical axial depth for later stock readers; history alpha stays locks.
    // Constants are validated then sizes/previous sizes/downscale/reset/frameIndex are
    // normalized. Frame age advances only on submission and restarts at a reset.
    // No image/buffer allocation happens here. Caller submits before another encode.
    [[nodiscard]] Ticket encode(const wgpu::CommandEncoder&, fsr31::Constants);
    // Call only after queue.Submit containing this ticket. It advances history once.
    void submitted(Ticket);
    // Call only if its encoder/command buffer is discarded without submission.
    void discarded(Ticket);
    void reset(); // Next encode resets accumulation/frame info; prior luma/color remain as in AMD. No allocation.
    void release(); // Drop histories/bindings and pending preparation, retaining compiled programs. No pending ticket.
    [[nodiscard]] std::uint64_t bytes() const; // Accepted owned allocations, using allocator accounting; borrowed bridges excluded.
    [[nodiscard]] UpscaleFormatTier formatTier() const;
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace engine::gpu::upscaling
