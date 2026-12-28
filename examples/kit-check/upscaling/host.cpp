#include "host.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace upscale_reference {
void check(HRESULT result, const char* operation) {
    if (FAILED(result)) {
        std::ostringstream text;
        text << operation << ": HRESULT 0x" << std::hex << static_cast<unsigned long>(result);
        throw std::runtime_error(text.str());
    }
}
std::vector<std::byte> readBytes(const std::filesystem::path& path, std::uint64_t limit) {
    const auto count = std::filesystem::file_size(path);
    if (count > limit) throw std::runtime_error("file exceeds host byte limit: " + path.filename().string());
    std::vector<std::byte> bytes(static_cast<std::size_t>(count));
    std::ifstream file(path, std::ios::binary);
    if (!file || !file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("cannot read: " + path.filename().string());
    return bytes;
}
void writeBytes(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file || !file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        throw std::runtime_error("cannot write: " + path.filename().string());
}
Device::Device(bool software, bool debug) : softwareAdapter(software) {
    if (debug) {
        ComPtr<ID3D12Debug> layer;
        check(D3D12GetDebugInterface(IID_PPV_ARGS(&layer)), "debug layer");
        layer->EnableDebugLayer();
    }
    ComPtr<IDXGIFactory6> factory;
    check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    for (UINT index = 0; index < 32; ++index) {
        ComPtr<IDXGIAdapter1> candidate;
        const auto hr = !software ? factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate))
                        : index ? DXGI_ERROR_NOT_FOUND : factory->EnumWarpAdapter(IID_PPV_ARGS(&candidate));
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        check(hr, "EnumAdapterByGpuPreference");
        DXGI_ADAPTER_DESC1 desc{};
        check(candidate->GetDesc1(&desc), "GetDesc1");
        if (!software && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        if (SUCCEEDED(D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) {
            adapterInfo = desc;
            check(candidate.As(&adapter), "IDXGIAdapter3");
            const auto length=WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,nullptr,0,nullptr,nullptr);
            if(length<=0)throw std::runtime_error("adapter label conversion failed");
            std::string label(static_cast<std::size_t>(length),'\0');
            WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,label.data(),length,nullptr,nullptr);
            label.pop_back();adapterLabel=std::move(label);
            std::cout << "ADAPTER " << adapterLabel << " API Direct3D12\n";
            break;
        }
    }
    if (!device) throw std::runtime_error(software ? "no software Direct3D12 device" : "no hardware Direct3D12 device");
    if (debug) check(device.As(&info), "messages of the debug layer");
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (software) desc.Flags = D3D12_COMMAND_QUEUE_FLAG_DISABLE_GPU_TIMEOUT; // The first use of a program takes the processor seconds.
    check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "CreateCommandQueue");
    check(device->CreateCommandAllocator(desc.Type, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
    check(device->CreateCommandList(0, desc.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "CreateCommandList");
    check(list->Close(), "initial Close");
    check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "CreateFence");
    checkMemory();
    event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) throw std::runtime_error("CreateEvent failed");
}
Device::~Device() { if (event) CloseHandle(event); }
void Device::begin() {
    check(allocator->Reset(), "allocator Reset");
    check(list->Reset(allocator.Get(), nullptr), "command list Reset");
}
void Device::messages() {
    if (!info) return;
    std::string failure;
    for (UINT64 i = 0; i < info->GetNumStoredMessages(); ++i) {
        SIZE_T size = 0;
        check(info->GetMessage(i, nullptr, &size), "debug message size");
        std::vector<std::byte> bytes(size);
        auto* message = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
        check(info->GetMessage(i, message, &size), "debug message");
        if (message->Severity > D3D12_MESSAGE_SEVERITY_WARNING) continue;
        std::cout << "MESSAGE " << message->pDescription << '\n';
        if (failure.empty()) failure = message->pDescription;
    }
    info->ClearStoredMessages();
    if (!failure.empty()) throw std::runtime_error("debug layer: " + failure);
}
void Device::submitAndWait(Deadline deadline) {
    check(list->Close(), "command list Close");
    messages();
    ID3D12CommandList* lists[]{list.Get()};
    queue->ExecuteCommandLists(1, lists);
    check(queue->Signal(fence.Get(), ++fenceValue), "queue Signal");
    if (fence->GetCompletedValue() < fenceValue) {
        check(fence->SetEventOnCompletion(fenceValue, event), "SetEventOnCompletion");
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) throw std::runtime_error("sequence deadline reached before fence wait");
        const auto waited = WaitForSingleObject(event, static_cast<DWORD>(std::min<std::int64_t>(left, softwareAdapter ? 60000 : 5000)));
        if (waited != WAIT_OBJECT_0) throw std::runtime_error("GPU fence failed or exceeded its limit");
    }
    check(device->GetDeviceRemovedReason(), "device status");
    messages();
    checkMemory();
}
void Device::reserve(std::uint64_t bytes) {
    std::lock_guard lock(memoryMutex);
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "QueryVideoMemoryInfo");
    observedPeak=std::max(observedPeak,info.CurrentUsage);
    const auto accounted = std::max(used, info.CurrentUsage);
    if (bytes > memoryLimit || accounted > memoryLimit - bytes)
        throw std::runtime_error("512 MiB reference-host memory limit");
    used += bytes;
    peak = std::max(peak, used);
}
void Device::release(std::uint64_t bytes) noexcept {
    std::lock_guard lock(memoryMutex);
    used = bytes <= used ? used - bytes : 0;
}
std::uint64_t Device::memoryBytes() const { std::lock_guard lock(memoryMutex); return used; }
std::uint64_t Device::peakBytes() const { std::lock_guard lock(memoryMutex); return peak; }
std::uint64_t Device::observedPeakBytes() const { std::lock_guard lock(memoryMutex); return observedPeak; }
void Device::resetStats() {
    { std::lock_guard lock(memoryMutex); peak=used; observedPeak=0; }
    checkMemory();
}
void Device::checkMemory() const {
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    check(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info), "QueryVideoMemoryInfo");
    { std::lock_guard lock(memoryMutex); observedPeak=std::max(observedPeak,info.CurrentUsage); }
    if (info.CurrentUsage > memoryLimit) throw std::runtime_error("reported local video memory exceeds 512 MiB");
}
} // namespace upscale_reference
