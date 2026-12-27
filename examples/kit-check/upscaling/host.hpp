#pragma once
// Opt-in Windows reference host only. No renderer or vendor implementation is linked.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <vector>

namespace upscale_reference {
template<class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
using Deadline = std::chrono::steady_clock::time_point;
inline constexpr std::uint64_t memoryLimit = 512ull * 1024 * 1024;
void check(HRESULT result, const char* operation);
std::vector<std::byte> readBytes(const std::filesystem::path&, std::uint64_t limit = memoryLimit);
void writeBytes(const std::filesystem::path&, std::span<const std::byte>);

struct Device {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12GraphicsCommandList> list;
    // software: the processor of Windows (WARP). Its pictures count, its times do not. debug: the messages of the debug layer.
    explicit Device(bool software = false, bool debug = false);
    ~Device();
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    void begin();
    void submitAndWait(Deadline);
    void reserve(std::uint64_t bytes);
    void release(std::uint64_t bytes) noexcept;
    std::uint64_t memoryBytes() const;
    std::uint64_t peakBytes() const;
    std::uint64_t observedPeakBytes() const;
    const std::string& adapterName() const { return adapterLabel; }
    const DXGI_ADAPTER_DESC1& adapterDescription() const { return adapterInfo; }
    void resetStats();
    void checkMemory() const;
    // Bytes to leave behind a buffer of constants. WARP reads register 4095 of a root view, wherever the block ends.
    std::uint64_t reach() const { return softwareAdapter ? 65536 : 0; }
    std::chrono::seconds slower(std::chrono::seconds limit) const { return softwareAdapter ? 5 * limit : limit; }
  private:
    void messages();
    bool softwareAdapter = false;
    ComPtr<ID3D12InfoQueue> info;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12Fence> fence;
    HANDLE event = nullptr;
    std::uint64_t fenceValue = 0, used = 0, peak = 0;
    mutable std::uint64_t observedPeak = 0;
    std::string adapterLabel;
    DXGI_ADAPTER_DESC1 adapterInfo{};
    mutable std::mutex memoryMutex;
};
} // namespace upscale_reference
