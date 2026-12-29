// SPDX-License-Identifier: MIT
#pragma once

#include "../path-policy.hpp"
#include "../transport.hpp"
#include "ray-shadows.hpp"
#include <glm/gtc/matrix_inverse.hpp>
#include <cstring>

namespace engine::gpu::d3d12 {

// All resources are optional. The existing raster view is complete even
// when the programs, ray trees or space for a photograph are unavailable.
class PathCamera {
    struct Frame {
        glm::mat4 inverse;
        glm::uvec4 size, options;
        glm::vec4 absolute, forward, lights;
    };
    struct Material {
        glm::vec4 coat, glass, tint, scatter, sheen, specular;
    };
    static_assert(sizeof(Frame) == 9 * 16 && sizeof(Material) == 6 * 16);
    static constexpr UINT64 BLOCK = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    static constexpr UINT64 PIXEL = 3 * sizeof(glm::vec4);
    static constexpr auto COMPUTE = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    static constexpr auto READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto WRITE = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

    Pipeline guide, trace, filter;
    ComPtr<ID3D12RootSignature> first, rays, finish;
    Descriptors images;
    std::array<Resource, FRAME_COUNT> upload;
    std::array<Resource, 2> film;
    detail::PathHistory history;
    detail::PathView pending;
    unsigned previous = 0;
    UINT64 usingFilm = 0;
    std::string failure;
    unsigned shaders = 0;
    bool requested = false, capable = false, oldTrace = false, physical = false, pictures = false;

    void programs(Context& context, const std::filesystem::path& directory) {
        const auto constant = [](UINT n) { return descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, n); };
        const auto srv = [](UINT n) { return descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, n); };
        const auto output = descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0);
        const D3D12_DESCRIPTOR_RANGE raster{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        const D3D12_DESCRIPTOR_RANGE sky{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 8, 0, 0};
        const D3D12_DESCRIPTOR_RANGE image0{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 4, 0};
        const D3D12_DESCRIPTOR_RANGE image1{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 4, 0};
        const D3D12_DESCRIPTOR_RANGE maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 10, 0, 0};
        auto air = srv(8);
        air.Descriptor.RegisterSpace = 1;
        auto& gpu = *context.gpu.Get();
        const std::array copy{constant(1), table(raster), output};
        first = signature(gpu, copy, {});
        const std::array bindings{constant(0), constant(1), srv(0), srv(1), srv(2), srv(3), srv(4), srv(5),
                                  srv(6), srv(7), table(sky), table(image1), table(maps), air, output, table(image0)};
        const std::array wrap{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
        rays = signature(gpu, bindings, wrap);
        const std::array view{constant(0), constant(1), srv(0)};
        finish = signature(gpu, view, {});
        images.create(gpu, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2 * FRAME_COUNT);
        const auto make = [&](ID3D12RootSignature* root, const char* name) {
            const Shader code(directory / name);
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root;
            desc.CS = code.code();
            return build(context, desc, "Create path tracer");
        };
        guide = make(first.Get(), "path-guide.dxil");
        trace = make(rays.Get(), "path-shade.dxil");
        const Shader vertex(directory / "path-vertex.dxil"), pixel(directory / "path-filter.dxil");
        auto desc = graphics(finish.Get(), vertex, pixel.code(), true, true);
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = HDR_FORMAT;
        desc.DepthStencilState.DepthEnable = TRUE;
        desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        desc.DSVFormat = DEPTH_FORMAT;
        filter = build(context, desc);
    }

  public:
    void create(Context& context, const std::filesystem::path& directory, const Quality& quality) {
        requested = quality.pathTracing;
        capable = context.raytracing;
        physical = quality.photometric;
        oldTrace = quality.tracing != Tracing::raster;
        shaders = unsigned(quality.shaders.size());
        pictures = !quality.hostPictures.empty();
        if (requested && capable && physical && !oldTrace) {
            try {
                programs(context, directory);
            } catch (const DeviceLost&) {
                throw;
            } catch (const std::runtime_error& e) {
                failure = "The path programs did not load. Run engine_stage_path_tracing. ";
                failure += e.what();
            }
        }
    }
    [[nodiscard]] bool created() const { return filter != nullptr && failure.empty(); }
    [[nodiscard]] PathTracingState status(const PathTracing& ask, unsigned samples, bool scaling, bool inspecting, bool jitter = false) const {
        const detail::PathSupport support{.dxr11 = capable, .reserved = requested, .photometric = physical,
                                         .oldTrace = oldTrace, .upscaling = scaling, .jitter = jitter,
                                         .inspecting = inspecting, .samples = samples};
        auto state = support.state(ask);
        state.prepared = created();
        if (!failure.empty()) {
            state.available = false;
            state.reason = failure;
        } else if (state.available && ask.mediumShader != UINT32_MAX && ask.mediumShader >= shaders) {
            state.available = false;
            state.reason = "The requested medium shader slot is missing";
        }
        state.bytes = bytes();
        return state;
    }
    [[nodiscard]] UINT64 bytes() const {
        UINT64 total = 0;
        for (const auto& b : upload)
            if (b) total += b->GetDesc().Width;
        for (const auto& b : film)
            if (b) total += b->GetDesc().Width;
        return total;
    }

    // Only the window adds samples. Auxiliary views use the same trees but
    // cannot advance the sample index, change the jitter or reset history.
    void prepare(Context& context, UINT flight, UINT64 fence, const render::Scene& scene,
                 const detail::PathView& view, bool cut, const auto& headroom) {
        const UINT64 bytes = UINT64(view.size.x) * view.size.y * PIXEL;
        if (!film[0] || film[0]->GetDesc().Width < bytes) {
            // Both old records remain valid until the new pair is complete.
            // Reject the request before creating either on a tight budget.
            constexpr UINT64 page = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
            const auto required = 2 * ((bytes + page - 1) / page * page);
            if (const auto free = headroom(); free && *free < required)
                throw std::runtime_error("Not enough local memory. Try a smaller window");
            if (usingFilm) context.wait(usingFilm);
            std::array<Resource, 2> next;
            for (auto& image : next)
                image = context.buffer(bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_HEAP_TYPE_DEFAULT,
                                       L"Linear diffuse, reflection and depth", D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            film = std::move(next);
            history.reset();
        }
        const UINT64 size = BLOCK + std::max<std::size_t>(1, scene.draws.size()) * sizeof(Material);
        if (!upload[flight] || upload[flight]->GetDesc().Width < size) {
            if (fence) context.wait(fence);
            upload[flight] = context.buffer(size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD,
                                            L"Window photograph and surface parameters");
        }
        pending = view;
        previous = history.before(view, cut);
    }

    struct Inputs {
        UINT slot, atlas, pictureBase;
        GpuAddress frame, instances, air;
        ID3D12Resource& depth;
        ID3D12Resource& motion;
        ID3D12Resource& lights;
        D3D12_CPU_DESCRIPTOR_HANDLE hdr, z;
        bool reverse;
    };

    void record(Context& context, List& list, const Inputs& in, const Geometry& geometry, const Descriptors& maps,
                const RayScene& scene, const render::Scene& source, const detail::Constants& frame,
                const render::Perspective& camera, std::span<const render::Instance> objects) {
        const auto& style = pending.style;
        const auto size = pending.size;
        const auto& target = upload[in.slot];
        const auto constants = target->GetGPUVirtualAddress();
        const float sun = frame.filter.x > 0 ? frame.filter.w / frame.filter.x : 0.f;
        const float pixel = (camera.orthographic() ? -camera.orthoHeight : 2.f * std::tan(camera.fovY * .5f)) / float(size.y);
        const Frame data{glm::inverse(frame.vp), {size, previous, style.bounces},
                         {style.seed, unsigned(camera.orthographic()), unsigned(style.denoise), unsigned(in.reverse)},
                         {style.origin, frame.eyeTime.w}, {camera.forward, camera.farClip},
                         {sun, pixel, in.air ? 1.f : 0.f, 0}};
        {
            const Mapping mapped(*target.Get());
            std::memcpy(mapped.data(), &data, sizeof(data));
            std::size_t i = 0;
            for (const auto& draw : source.draws) {
                const auto& m = source.materials[draw.material];
                const auto& l = m.lobes;
                const float slot = detail::pathMediumSlot(style, m) ? float(m.shader) : -1.f;
                const float thickness = slot < 0 ? l.thickness : render::displacementPadding(m, objects[i].world);
                const auto mask = geometry.stride == Geometry::LOBED_STRIDE ? detail::pathMaps(l) : 0u;
                const Material surface{{l.coatNormalScale, l.coatRoughness, l.specular, l.ior},
                                       {l.transmission, thickness, l.attenuationDistance, slot},
                                       {l.attenuationColour, l.sheenRoughness}, {l.scatterDistance, l.scatter},
                                       {l.sheenColour, l.hair}, {l.specularColour, float(mask)}};
                std::memcpy(mapped.data() + BLOCK + i++ * sizeof(surface), &surface, sizeof(surface));
            }
        }

        const UINT at = in.slot * 2u;
        D3D12_SHADER_RESOURCE_VIEW_DESC depth{};
        depth.Format = DXGI_FORMAT_R32_FLOAT;
        depth.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        depth.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        depth.Texture2D.MipLevels = 1;
        context.gpu->CreateShaderResourceView(&in.depth, &depth, images.cpu(at));
        context.gpu->CreateShaderResourceView(&in.motion, nullptr, images.cpu(at+1));
        auto& current = *film[history.write].Get();
        auto& before = *film[1u-history.write].Get();
        const auto address = current.GetGPUVirtualAddress();
        const auto dispatch = [&] { list.Dispatch((size.x + 7u)/8u, (size.y + 7u)/8u, 1); };
        // Buffers decay to common at the end of every submission.
        list.OMSetRenderTargets(0, nullptr, FALSE, nullptr);
        transition(list, current, D3D12_RESOURCE_STATE_COMMON, WRITE);
        transition(list, before, D3D12_RESOURCE_STATE_COMMON, COMPUTE);
        transition(list, in.depth, D3D12_RESOURCE_STATE_DEPTH_WRITE, COMPUTE);
        transition(list, in.motion, D3D12_RESOURCE_STATE_RENDER_TARGET, COMPUTE);
        ID3D12DescriptorHeap* heap = images.get();
        list.SetDescriptorHeaps(1, &heap);
        list.SetComputeRootSignature(first.Get());
        list.SetPipelineState(guide.Get());
        list.SetComputeRootConstantBufferView(0, constants);
        list.SetComputeRootDescriptorTable(1, images.gpu(at));
        list.SetComputeRootUnorderedAccessView(2, address);
        dispatch();
        D3D12_RESOURCE_BARRIER ordered{};
        ordered.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        ordered.UAV.pResource = &current;
        list.ResourceBarrier(1, &ordered);
        transition(list, in.depth, COMPUTE, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        transition(list, in.motion, COMPUTE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        transition(list, in.lights, READ, COMPUTE);

        heap = maps.get();
        list.SetDescriptorHeaps(1, &heap);
        list.SetComputeRootSignature(rays.Get());
        list.SetPipelineState(trace.Get());
        list.SetComputeRootConstantBufferView(0, in.frame);
        list.SetComputeRootConstantBufferView(1, constants);
        list.SetComputeRootShaderResourceView(2, scene.address());
        list.SetComputeRootShaderResourceView(3, geometry.vbv.BufferLocation);
        list.SetComputeRootShaderResourceView(4, geometry.ibv.BufferLocation);
        list.SetComputeRootShaderResourceView(5, scene.cutAddress());
        list.SetComputeRootShaderResourceView(6, in.instances);
        list.SetComputeRootShaderResourceView(7, constants + BLOCK);
        list.SetComputeRootShaderResourceView(8, in.lights.GetGPUVirtualAddress());
        list.SetComputeRootShaderResourceView(9, before.GetGPUVirtualAddress());
        list.SetComputeRootDescriptorTable(10, maps.gpu(in.atlas));
        list.SetComputeRootDescriptorTable(11, maps.gpu(pictures ? in.pictureBase+1u : in.atlas));
        list.SetComputeRootDescriptorTable(12, maps.gpu(0));
        list.SetComputeRootShaderResourceView(13, in.air ? in.air : constants);
        list.SetComputeRootDescriptorTable(15, maps.gpu(pictures ? in.pictureBase : in.atlas));
        list.SetComputeRootUnorderedAccessView(14, address);
        dispatch();
        transition(list, in.lights, COMPUTE, READ);
        transition(list, current, WRITE, READ);

        list.SetGraphicsRootSignature(finish.Get());
        list.SetGraphicsRootConstantBufferView(0, in.frame);
        list.SetGraphicsRootConstantBufferView(1, constants);
        list.SetGraphicsRootShaderResourceView(2, address);
        list.SetPipelineState(filter.Get());
        list.OMSetRenderTargets(1, &in.hdr, FALSE, &in.z);
        list.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list.DrawInstanced(3, 1, 0, 0);
    }

    void submitted(const Context& context, PathTracingState& state, UINT64 serial) {
        if (!state.drawn) {
            history.reset();
            // Let the outstanding window finish. Returning to play never
            // waits for the still, or keeps its two screen-sized buffers.
            if (film[0] && (!usingFilm || context.finished(usingFilm))) {
                film = {};
                upload = {};
                usingFilm = 0;
                state.bytes = 0;
            }
            return;
        }
        usingFilm = serial;
        history.submitted(pending, previous);
        state.technique = "DXR 1.1 path tracing";
        state.samples = history.samples;
        state.bounces = pending.style.bounces;
        state.bytes = bytes();
        state.reason.clear();
    }
};
} // namespace engine::gpu::d3d12
