#pragma once
// Test-only, opt-in post-pass copies. One reusable readback buffer, no shader edits.
struct ReplayTrace {
    struct Item {
        fsr31::Pass pass;
        fsr31::Resource resource;
        const char* stage;
        const char* name;
        unsigned channels;
        Extent size{};
        fsr31::Format format{};
        unsigned row = 0, bytesPerPixel = 0;
        std::uint64_t offset = 0, bytes = 0;
    };
    std::array<Item, 19> items{{
        {fsr31::Pass::prepareInputs, fsr31::Resource::dilatedDepth, "prepare-inputs", "dilated-depth", 1},
        {fsr31::Pass::prepareInputs, fsr31::Resource::dilatedMotion, "prepare-inputs", "dilated-motion", 2},
        {fsr31::Pass::prepareInputs, fsr31::Resource::currentLuma, "prepare-inputs", "current-luma", 1},
        {fsr31::Pass::prepareInputs, fsr31::Resource::farthestDepth, "prepare-inputs", "farthest-depth", 1},
        {fsr31::Pass::prepareInputs, fsr31::Resource::reconstructedDepth, "prepare-inputs", "reconstructed-depth", 1},
        {fsr31::Pass::lumaGlobal, fsr31::Resource::farthestDepthMip1, "luma-pyramid", "farthest-mip1", 1},
        {fsr31::Pass::lumaGlobal, fsr31::Resource::lumaSummary, "luma-pyramid", "luma-summary", 2},
        {fsr31::Pass::lumaGlobal, fsr31::Resource::frameInfo, "luma-pyramid", "frame-info", 4},
        {fsr31::Pass::shadingPyramid, fsr31::Resource::shadingMip0, "shading-pyramid", "shading-mip0", 2},
        {fsr31::Pass::shadingPyramid, fsr31::Resource::shadingMip1, "shading-pyramid", "shading-mip1", 2},
        {fsr31::Pass::shadingPyramid, fsr31::Resource::shadingMip2, "shading-pyramid", "shading-mip2", 2},
        {fsr31::Pass::shadingChange, fsr31::Resource::shadingChange, "shading-change", "shading-change", 1},
        {fsr31::Pass::prepareReactivity, fsr31::Resource::dilatedReactive, "prepare-reactivity", "dilated-reactive", 4},
        {fsr31::Pass::prepareReactivity, fsr31::Resource::newAccumulation, "prepare-reactivity", "accumulation", 1},
        {fsr31::Pass::prepareReactivity, fsr31::Resource::locks, "prepare-reactivity", "new-locks", 1},
        {fsr31::Pass::lumaInstability, fsr31::Resource::instability, "luma-instability", "instability", 1},
        {fsr31::Pass::lumaInstability, fsr31::Resource::newLumaHistory, "luma-instability", "luma-history", 4},
        {fsr31::Pass::accumulate, fsr31::Resource::newColorHistory, "accumulate", "color-history", 4},
        {fsr31::Pass::accumulate, fsr31::Resource::result, "accumulate", "result", 3},
    }};
    Allocation readback;
    std::shared_ptr<ResourceAllocator> allocator;
    bool lowMips = false;
    explicit ReplayTrace(std::shared_ptr<ResourceAllocator> memory, Extent render) : allocator(std::move(memory)), lowMips(reductionMipCount(render) <= 6) {}
    static unsigned bpp(fsr31::Format format) {
        using enum fsr31::Format;
        switch (format) {
        case r8Unorm: return 1;
        case rg8Unorm: case r16Float: return 2;
        case rgba8Unorm: case rg16Float: case r32Float: case depth32Float: case u32: return 4;
        case rgba16Float: return 8;
        case float4: return 16;
        }
        throw std::invalid_argument("Unknown trace format");
    }
    static const char* formatName(const Item& item) {
        if (item.resource == fsr31::Resource::locks) return "r8Unorm";
        if (item.resource == fsr31::Resource::reconstructedDepth) return "r32Float";
        using enum fsr31::Format;
        switch (item.format) {
        case r8Unorm: return "r8Unorm"; case rg8Unorm: return "rg8Unorm"; case rgba8Unorm: return "rgba8Unorm";
        case r16Float: return "r16Float"; case rg16Float: return "rg16Float"; case rgba16Float: return "rgba16Float";
        case r32Float: case depth32Float: return "r32Float";
        case float4: return "rgba32Float";
        case u32: break;
        }
        throw std::invalid_argument("Unknown canonical trace format");
    }
    void encode(const wgpu::CommandEncoder& encoder, fsr31::Pass pass, std::span<const Fsr31::TraceResource> resources) {
        const auto find = [&](fsr31::Resource name) -> const Fsr31::TraceResource& {
            for (const auto& resource : resources) if (resource.resource == name) return resource;
            throw std::invalid_argument("Missing graph trace resource");
        };
        if (!readback.buffer) {
            std::uint64_t bytes = 0;
            for (auto& item : items) {
                const auto& resource = find(item.resource);
                item.size = resource.size; item.format = resource.format; item.bytesPerPixel = bpp(resource.format);
                item.offset = (bytes + 255) & ~std::uint64_t(255);
                if (resource.buffer) {
                    item.row = item.size.width * (item.resource == fsr31::Resource::locks ? 1 : item.bytesPerPixel);
                    item.bytes = (std::uint64_t(item.row) * item.size.height + 3) & ~std::uint64_t(3);
                } else {
                    item.row = (item.size.width * item.bytesPerPixel + 255) & ~255u;
                    item.bytes = std::uint64_t(item.row) * item.size.height;
                }
                bytes = item.offset + item.bytes;
            }
            readback = allocator->allocate({.kind = ResourceRequest::Kind::buffer, .label = "Replay pass readback",
                .bufferUsage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead, .bytes = bytes});
        }
        for (const auto& item : items) {
            const auto actual = lowMips && item.pass == fsr31::Pass::lumaGlobal ? fsr31::Pass::lumaTile : item.pass;
            if (actual != pass) continue;
            const auto& resource = find(item.resource);
            if (resource.buffer) encoder.CopyBufferToBuffer(resource.buffer, 0, readback.buffer, item.offset, item.bytes);
            else {
                const wgpu::TexelCopyTextureInfo from{.texture = resource.texture, .mipLevel = resource.mipLevel};
                const wgpu::TexelCopyBufferInfo to{.layout = {.offset = item.offset, .bytesPerRow = item.row, .rowsPerImage = item.size.height}, .buffer = readback.buffer};
                const wgpu::Extent3D size{item.size.width, item.size.height, 1};
                encoder.CopyTextureToBuffer(&from, &to, &size);
            }
        }
    }
    void receive(const char* tier, const char* sequence, unsigned frame, std::function<void()> done) {
        readback.buffer.MapAsync(wgpu::MapMode::Read, 0, readback.bytes, wgpu::CallbackMode::AllowSpontaneous,
            [this, tier, sequence, frame, done = std::move(done)](wgpu::MapAsyncStatus status, wgpu::StringView why) {
                if (status != wgpu::MapAsyncStatus::Success) {
                    std::fprintf(stderr, "Replay pass readback failed: %s\n", std::string(std::string_view(why)).c_str()); emscripten_force_exit(1); return;
                }
                try {
                    const auto* data = static_cast<const std::byte*>(readback.buffer.GetConstMappedRange());
                    for (const auto& item : items) {
                        const unsigned row = item.size.width * (item.resource == fsr31::Resource::locks ? 1 : item.bytesPerPixel);
                        std::vector<std::byte> tight(std::size_t(row) * item.size.height);
                        for (unsigned y = 0; y != item.size.height; ++y) std::memcpy(tight.data() + std::size_t(y) * row, data + item.offset + std::size_t(y) * item.row, row);
                        replay_export_pass(tier, sequence, frame, item.stage, item.name, item.size.width, item.size.height,
                            formatName(item), item.channels, tight.data(), unsigned(tight.size()));
                    }
                    readback.buffer.Unmap(); done();
                } catch (const std::exception& e) { std::fprintf(stderr, "Replay pass export failed: %s\n", e.what()); emscripten_force_exit(1); }
            });
    }
};
