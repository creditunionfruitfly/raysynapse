#pragma once

#include "own.hpp"
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <webgpu/webgpu_cpp.h>

namespace engine::webgpu {

// Asynchronous upscaling program compilation on the shared two-slot queue.
// Uses plain C handles and noexcept callbacks to keep Wasm growth minimal.
struct UpscaleAsync {
    struct Entry {
        Entry* next = nullptr;
        WGPUPipelineLayout layout = nullptr;
        WGPUShaderModule primary = nullptr, fragment = nullptr;
        const char* name = "";
        const char* entry = "main";
        wgpu::ComputePipeline* computeOut = nullptr;
        wgpu::RenderPipeline* renderOut = nullptr;
        wgpu::TextureFormat format = wgpu::TextureFormat::Undefined;
        bool maxBlend = false;
        wgpu::ColorWriteMask writes = wgpu::ColorWriteMask::All;
    };

    wgpu::Device gpu;
    std::shared_ptr<ProgramQueue> queue;
    Entry* head = nullptr;
    unsigned pending = 0;
    bool alive = true;
    std::string fault;

    explicit UpscaleAsync(const Device& device) : gpu(device), queue(device.programQueue()) {}
    ~UpscaleAsync() noexcept {
        while (head) {
            auto* e = std::exchange(head, head->next);
            wgpuPipelineLayoutRelease(e->layout);
            wgpuShaderModuleRelease(e->primary);
            if (e->fragment) wgpuShaderModuleRelease(e->fragment);
            delete e;
        }
    }

#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    static void finish(Entry* e, void* userdata2, bool ok, WGPUStringView message) noexcept {
        auto* holder = static_cast<std::shared_ptr<UpscaleAsync>*>(userdata2);
        auto& g = **holder;
        if (g.alive && !ok && g.fault.empty()) {
            g.fault.assign(e->name);
            g.fault.append(": ");
            if (message.data) {
                const auto len = message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length;
                if (len) g.fault.append(message.data, len);
            }
        }
        --g.pending;
        auto q = g.queue;
        delete holder;
        q->done();
    }

    static void onCompute(WGPUCreatePipelineAsyncStatus status, WGPUComputePipeline pipeline,
                          WGPUStringView message, void* userdata1, void* userdata2) noexcept {
        auto* e = static_cast<Entry*>(userdata1);
        const bool ok = status == WGPUCreatePipelineAsyncStatus_Success && pipeline;
        if (ok && (*static_cast<std::shared_ptr<UpscaleAsync>*>(userdata2))->alive)
            *e->computeOut = wgpu::ComputePipeline::Acquire(pipeline);
        else if (pipeline) wgpuComputePipelineRelease(pipeline);
        finish(e, userdata2, ok, message);
    }

    static void onRender(WGPUCreatePipelineAsyncStatus status, WGPURenderPipeline pipeline,
                         WGPUStringView message, void* userdata1, void* userdata2) noexcept {
        auto* e = static_cast<Entry*>(userdata1);
        const bool ok = status == WGPUCreatePipelineAsyncStatus_Success && pipeline;
        if (ok && (*static_cast<std::shared_ptr<UpscaleAsync>*>(userdata2))->alive)
            *e->renderOut = wgpu::RenderPipeline::Acquire(pipeline);
        else if (pipeline) wgpuRenderPipelineRelease(pipeline);
        finish(e, userdata2, ok, message);
    }

    static void start(const std::shared_ptr<UpscaleAsync>& self, Entry* e) noexcept {
        auto* holder = new std::shared_ptr<UpscaleAsync>(self);
        const WGPUStringView label{e->name, WGPU_STRLEN};
        const WGPUStringView entry{e->entry, WGPU_STRLEN};
        if (e->computeOut) {
            WGPUComputePipelineDescriptor desc{};
            desc.label = label;
            desc.layout = e->layout;
            desc.compute.module = e->primary;
            desc.compute.entryPoint = entry;
            WGPUCreateComputePipelineAsyncCallbackInfo cb{};
            cb.mode = WGPUCallbackMode_AllowSpontaneous;
            cb.callback = onCompute;
            cb.userdata1 = e;
            cb.userdata2 = holder;
            wgpuDeviceCreateComputePipelineAsync(self->gpu.Get(), &desc, cb);
        } else {
            const WGPUBlendComponent maximum{WGPUBlendOperation_Max, WGPUBlendFactor_One, WGPUBlendFactor_One};
            const WGPUBlendState blend{maximum, maximum};
            WGPUColorTargetState target{};
            target.format = static_cast<WGPUTextureFormat>(e->format);
            target.blend = e->maxBlend ? &blend : nullptr;
            target.writeMask = static_cast<WGPUColorWriteMask>(e->writes);
            WGPUFragmentState pixel{};
            pixel.module = e->fragment;
            pixel.entryPoint = entry;
            pixel.targetCount = 1;
            pixel.targets = &target;
            WGPURenderPipelineDescriptor desc{};
            desc.label = label;
            desc.layout = e->layout;
            desc.vertex.module = e->primary;
            desc.vertex.entryPoint = {"vsBridge", 8};
            desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
            desc.primitive.frontFace = WGPUFrontFace_CCW;
            desc.primitive.cullMode = WGPUCullMode_None;
            desc.multisample.count = 1;
            desc.multisample.mask = ~0u;
            desc.fragment = &pixel;
            WGPUCreateRenderPipelineAsyncCallbackInfo cb{};
            cb.mode = WGPUCallbackMode_AllowSpontaneous;
            cb.callback = onRender;
            cb.userdata1 = e;
            cb.userdata2 = holder;
            wgpuDeviceCreateRenderPipelineAsync(self->gpu.Get(), &desc, cb);
        }
    }

#if defined(__clang__) || defined(__GNUC__)
    __attribute__((noinline))
#endif
    static void push(const std::shared_ptr<UpscaleAsync>& self, Entry entry) {
        wgpuPipelineLayoutAddRef(entry.layout);
        wgpuShaderModuleAddRef(entry.primary);
        if (entry.fragment) wgpuShaderModuleAddRef(entry.fragment);
        auto* e = new Entry(entry);
        e->next = self->head;
        self->head = e;
        ++self->pending;
        self->queue->add([self, e] { start(self, e); }, true);
    }

    static void addCompute(const std::shared_ptr<UpscaleAsync>& self, wgpu::ComputePipeline& out,
                           const char* label, const wgpu::ShaderModule& code, const wgpu::PipelineLayout& layout,
                           const char* entry) {
        push(self, {.layout = layout.Get(), .primary = code.Get(), .name = label, .entry = entry, .computeOut = &out});
    }
    template <class Kind>
    static void addCompute(const std::shared_ptr<UpscaleAsync>& self, wgpu::ComputePipeline& out,
                           const char* label, const wgpu::ShaderModule& code, const Kind& of, const char* entry) {
        addCompute(self, out, label, code, of.pipeline, entry);
    }
    static void addRender(const std::shared_ptr<UpscaleAsync>& self, wgpu::RenderPipeline& out,
                          const wgpu::PipelineLayout& layout, const wgpu::ShaderModule& vertex,
                          const wgpu::ShaderModule& fragment, const char* stem, const char* ps,
                          const wgpu::ColorTargetState& target) {
        push(self, {.layout = layout.Get(), .primary = vertex.Get(), .fragment = fragment.Get(),
                    .name = stem, .entry = ps, .renderOut = &out,
                    .format = target.format, .maxBlend = target.blend != nullptr, .writes = target.writeMask});
    }
};

} // namespace engine::webgpu
