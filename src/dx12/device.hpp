#pragma once

#include <frontier/renderer.hpp>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <memory>
#include <span>
#include <utility>

namespace rf::gfx::dx12 {
using Microsoft::WRL::ComPtr;
inline constexpr DXGI_FORMAT outputFormat=DXGI_FORMAT_R8G8B8A8_UNORM;
inline constexpr D3D_FEATURE_LEVEL minimumFeatureLevel=D3D_FEATURE_LEVEL_12_0;

struct Descriptor {
    unsigned index=~0u;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    explicit operator bool() const { return index!=~0u; }
};
struct Upload {
    ID3D12Resource* resource{};
    std::byte* cpu{};
    D3D12_GPU_VIRTUAL_ADDRESS gpu{};
    std::size_t offset{};
};
enum class TimingPoint : unsigned {
    Start, Shadows, Volumetrics, Geometry, Reflections, Transparency, Particles, Post, End, Count
};

void require(HRESULT result,const char* operation);
struct DrawBundles;

class Device {
public:
    Device(HWND window,int width,int height,bool offscreen);
    ~Device();
    Device(const Device&)=delete;
    Device& operator=(const Device&)=delete;
    ID3D12Device* device() const noexcept;
    ID3D12GraphicsCommandList* commands();
    DrawBundles& drawBundles();
    // Two optional overlaps per fenced frame. Dispatch submits the preceding
    // graphics work, then restores an empty direct list on the same allocator.
    bool supportsAsyncCompute() const noexcept;
    bool canOverlapScene() const noexcept;
    ID3D12GraphicsCommandList* beginCompute();
    void dispatchAsync();
    void joinCompute();
    ID3D12DescriptorHeap* srvHeap() const noexcept;
    GraphicsAdapter adapterInfo() const;
    bool hdr10() const noexcept;
    bool variableRefresh() const noexcept;
    bool supportsVrs() const noexcept;
    std::uint64_t nextSceneFrameId() noexcept;
    void resetQueueWait(bool enabled) noexcept;
    double queueWaitMilliseconds() const noexcept;
    bool recentQueueWait() const noexcept;
    void beginTiming(std::uint64_t frameId);
    void timestamp(TimingPoint point) noexcept;
    void endTiming() noexcept;
    void updateGpuStatistics(Statistics& stats);
    std::uint64_t updateMemoryStatistics(Statistics& stats);
    void beginOutput(int width,int height);
    ID3D12Resource* output() const noexcept;
    D3D12_CPU_DESCRIPTOR_HANDLE outputView() const noexcept;
    std::pair<int,int> outputSize() const noexcept;
    FramePixels capture();
    void submit(bool wait=false);
    void waitIdle();
    void present(bool vsync);
    void check() const;
    Descriptor allocateSrv();
    // Queue descriptor and resource retirement after preceding commands have completed.
    void retire(ComPtr<ID3D12Resource> resource,Descriptor descriptor={});
    Upload allocateUpload(std::size_t bytes,std::size_t alignment);
    ComPtr<ID3D12Resource> geometryPage(std::size_t bytes);
    void copyGeometry(ID3D12Resource* resource,unsigned offset,const Upload& upload,std::size_t bytes,bool fresh);
    void finishGeometryWrites();
    ComPtr<ID3D12Resource> uploadBuffer(std::span<const std::byte> bytes,D3D12_RESOURCE_STATES state,
                                       std::size_t capacity=0,std::span<const std::byte> tail={});
    void transition(ID3D12Resource* resource,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to,
                    unsigned subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
