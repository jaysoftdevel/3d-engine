#include "device.hpp"
#include "adapter_enumeration.hpp"
#include "async_schedule.hpp"
#include "upload_page_cache.hpp"
#include "geometry_writes.hpp"
#include "draw_bundles.hpp"
#include "windows_version.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace rf::gfx::dx12 {
namespace {
constexpr unsigned frameCount=3;
constexpr unsigned descriptorCount=32768;
constexpr auto timingPointCount=static_cast<unsigned>(TimingPoint::Count);
using TimingTicks=std::array<std::uint64_t,timingPointCount>;
constexpr std::size_t uploadBatchBudget=48u*1024u*1024u;

struct CloseEvent {
    void operator()(HANDLE handle) const noexcept {
        if (handle) CloseHandle(handle);
    }
};
using Event=std::unique_ptr<std::remove_pointer_t<HANDLE>,CloseEvent>;

D3D12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE type) {
    return {type,D3D12_CPU_PAGE_PROPERTY_UNKNOWN,D3D12_MEMORY_POOL_UNKNOWN,1,1};
}

D3D12_RESOURCE_DESC buffer(std::size_t bytes) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=bytes;
    desc.Height=1;
    desc.DepthOrArraySize=1;
    desc.MipLevels=1;
    desc.SampleDesc.Count=1;
    desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}

ComPtr<ID3D12Resource> createBuffer(ID3D12Device& device,std::size_t bytes,D3D12_HEAP_TYPE type,
                                   D3D12_RESOURCE_STATES state) {
    const auto properties=heap(type);
    const auto desc=buffer(bytes);
    ComPtr<ID3D12Resource> resource;
    require(device.CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
        IID_PPV_ARGS(resource.GetAddressOf())),"Allocate Direct3D 12 buffer");
    return resource;
}

std::string adapterName(const wchar_t* name) {
    const int size=WideCharToMultiByte(CP_UTF8,0,name,-1,nullptr,0,nullptr,nullptr);
    if (size<=1) return "Direct3D 12 hardware";
    std::string result(static_cast<std::size_t>(size),'\0');
    if (!WideCharToMultiByte(CP_UTF8,0,name,-1,result.data(),size,nullptr,nullptr))
        return "Direct3D 12 hardware";
    result.pop_back();
    return result;
}

// A stale, invalid or unsupported LUID falls back to automatic selection.
std::uint64_t requestedAdapter() {
    char value[32]{};
    const auto length=GetEnvironmentVariableA("JSD_D3D12_ADAPTER_LUID",value,sizeof(value));
    if (!length || length>=sizeof(value)) return 0;
    const bool hex=length>2 && value[0]=='0' && (value[1]=='x' || value[1]=='X');
    std::uint64_t id{};
    const auto parsed=std::from_chars(value+(hex?2:0),value+length,id,hex?16:10);
    return parsed.ec==std::errc{} && parsed.ptr==value+length?id:0;
}

unsigned requestedFrameLatency() {
    char value[2]{};
    if (GetEnvironmentVariableA("JSD_D3D12_FRAME_LATENCY",value,sizeof(value))==1 &&
        value[0]>='0' && value[0]<='2') return static_cast<unsigned>(value[0]-'0');
    return 1;
}

enum class Preference { Unsupported, Integrated, IntegratedDxr, Discrete, DiscreteDxr, NvidiaDxr, Requested };

Preference preference(const GraphicsAdapter& info,std::uint64_t requested) {
    if (info.software || !info.supportsD3D12) return Preference::Unsupported;
    if (requested && requested==info.nativeId) return Preference::Requested;
    if (info.d3d12UnifiedMemory)
        return info.d3d12HardwareRayTracing?Preference::IntegratedDxr:Preference::Integrated;
    if (!info.d3d12HardwareRayTracing) return Preference::Discrete;
    return info.vendorId==0x10deu?Preference::NvidiaDxr:Preference::DiscreteDxr;
}

unsigned shaderModel(ID3D12Device& device) {
    // Older runtimes can reject an unknown enum even when older shader models work.
    for (unsigned model=0x6a;model>=0x60;--model) {
        D3D12_FEATURE_DATA_SHADER_MODEL shaders{static_cast<D3D_SHADER_MODEL>(model)};
        const auto status=device.CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL,&shaders,sizeof(shaders));
        if (SUCCEEDED(status)) return static_cast<unsigned>(shaders.HighestShaderModel);
        if (status!=E_INVALIDARG) break;
    }
    return 0;
}

void inspectAdapterFeatures(ID3D12Device& device,GraphicsAdapter& info) {
    const auto supports=[&](D3D12_FEATURE feature,auto& data) {
        return SUCCEEDED(device.CheckFeatureSupport(feature,&data,sizeof(data)));
    };
    constexpr std::array supported{D3D_FEATURE_LEVEL_12_2,D3D_FEATURE_LEVEL_12_1,minimumFeatureLevel};
    D3D12_FEATURE_DATA_FEATURE_LEVELS levels{static_cast<UINT>(supported.size()),supported.data(),minimumFeatureLevel};
    info.d3d12FeatureLevel=supports(D3D12_FEATURE_FEATURE_LEVELS,levels)
        ?static_cast<unsigned>(levels.MaxSupportedFeatureLevel):static_cast<unsigned>(minimumFeatureLevel);
    info.d3d12ShaderModel=shaderModel(device);

    D3D12_FEATURE_DATA_D3D12_OPTIONS binding{};
    info.d3d12ResourceBindingTier=supports(D3D12_FEATURE_D3D12_OPTIONS,binding)
        ?static_cast<unsigned>(binding.ResourceBindingTier):0u;
    D3D12_FEATURE_DATA_D3D12_OPTIONS12 modern{};
    info.d3d12EnhancedBarriers=supports(D3D12_FEATURE_D3D12_OPTIONS12,modern) && modern.EnhancedBarriersSupported;
    info.supportsD3D12=!info.software && info.d3d12FeatureLevel>=minimumFeatureLevel &&
        info.d3d12ShaderModel>=0x66 && info.d3d12ResourceBindingTier>=D3D12_RESOURCE_BINDING_TIER_3;

    D3D12_FEATURE_DATA_ARCHITECTURE1 arch{};
    info.d3d12UnifiedMemory=supports(D3D12_FEATURE_ARCHITECTURE1,arch) && arch.UMA;
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 waves{};
    info.d3d12WaveOps=supports(D3D12_FEATURE_D3D12_OPTIONS1,waves) && waves.WaveOps;
    D3D12_FEATURE_DATA_D3D12_OPTIONS4 fp16{};
    info.d3d12NativeFloat16=supports(D3D12_FEATURE_D3D12_OPTIONS4,fp16) && fp16.Native16BitShaderOpsSupported;
    D3D12_FEATURE_DATA_D3D12_OPTIONS7 meshes{};
    info.d3d12MeshShaders=info.d3d12ShaderModel>=0x65 && supports(D3D12_FEATURE_D3D12_OPTIONS7,meshes) &&
        meshes.MeshShaderTier>=D3D12_MESH_SHADER_TIER_1;

    // Keep the advertised tier separate from eligibility for our inline RayQuery shaders.
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 ray{};
    info.d3d12RayTracingTier=0;
    if (supports(D3D12_FEATURE_D3D12_OPTIONS5,ray)) {
        if (ray.RaytracingTier>=D3D12_RAYTRACING_TIER_1_1) info.d3d12RayTracingTier=11;
        else if (ray.RaytracingTier>=D3D12_RAYTRACING_TIER_1_0) info.d3d12RayTracingTier=10;
    }
    ComPtr<ID3D12Device5> dxr;
    info.d3d12HardwareRayTracing=info.supportsD3D12 && info.d3d12RayTracingTier>=11 &&
        SUCCEEDED(device.QueryInterface(IID_PPV_ARGS(dxr.GetAddressOf())));
    info.d3d12ShaderExecutionReordering=false;
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 619 && D3D12_SDK_VERSION < 700
    // SM 6.9 accepts SER instructions even on devices where reordering is a no-op.
    D3D12_FEATURE_DATA_D3D12_OPTIONS22 ser{};
    info.d3d12ShaderExecutionReordering=info.d3d12HardwareRayTracing && info.d3d12ShaderModel>=0x69 &&
        supports(D3D12_FEATURE_D3D12_OPTIONS22,ser) && ser.ShaderExecutionReorderingActuallyReorders;
#endif
}

std::size_t alignUp(std::size_t size,std::size_t alignment) {
    if (!alignment || (alignment&(alignment-1u))!=0)
        throw std::invalid_argument("Invalid Direct3D 12 upload alignment");
    if (size>std::numeric_limits<std::size_t>::max()-(alignment-1u))
        throw std::overflow_error("Direct3D 12 upload size overflow");
    return (size+alignment-1u)&~(alignment-1u);
}

struct BarrierState {
    D3D12_BARRIER_SYNC sync;
    D3D12_BARRIER_ACCESS access;
    D3D12_BARRIER_LAYOUT layout;
};
BarrierState outputBarrierState(D3D12_RESOURCE_STATES state) {
    switch (state) {
    case D3D12_RESOURCE_STATE_RENDER_TARGET:
        return {D3D12_BARRIER_SYNC_RENDER_TARGET,D3D12_BARRIER_ACCESS_RENDER_TARGET,D3D12_BARRIER_LAYOUT_RENDER_TARGET};
    case D3D12_RESOURCE_STATE_COPY_SOURCE:
        return {D3D12_BARRIER_SYNC_COPY,D3D12_BARRIER_ACCESS_COPY_SOURCE,D3D12_BARRIER_LAYOUT_COPY_SOURCE};
    case D3D12_RESOURCE_STATE_PRESENT:
        return {D3D12_BARRIER_SYNC_NONE,D3D12_BARRIER_ACCESS_NO_ACCESS,D3D12_BARRIER_LAYOUT_PRESENT};
    default:
        throw std::logic_error("Invalid Direct3D 12 output state");
    }
}
}

void require(HRESULT result,const char* operation) {
    if (SUCCEEDED(result)) return;
    std::ostringstream error;
    error<<operation<<" failed (HRESULT 0x"<<std::hex<<static_cast<std::uint32_t>(result)<<')';
    throw std::runtime_error(error.str());
}

ComPtr<ID3D12Device> probeAdapter(const ComPtr<IDXGIAdapter1>& adapter,const DXGI_ADAPTER_DESC1& desc,
                                 GraphicsAdapter& info) {
    info={};
    info.name=adapterName(desc.Description);
    info.vendorId=desc.VendorId;
    info.deviceId=desc.DeviceId;
    info.dedicatedBytes=desc.DedicatedVideoMemory;
    info.nativeId=adapterId(desc.AdapterLuid);
    info.software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
    ComPtr<ID3D12Device> candidate;
    if (info.software || FAILED(D3D12CreateDevice(adapter.Get(),minimumFeatureLevel,
        IID_PPV_ARGS(candidate.GetAddressOf())))) return {};

    inspectAdapterFeatures(*candidate.Get(),info);
    ComPtr<IDXGIAdapter3> budgetAdapter;
    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    if (SUCCEEDED(adapter.As(&budgetAdapter)) &&
        SUCCEEDED(budgetAdapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&local)))
        info.localVideoMemoryBudgetBytes=local.Budget;
    return candidate;
}

struct Device::Impl {
    struct UploadPage {
        ComPtr<ID3D12Resource> resource;
        std::byte* mapped{};
        std::size_t size{},used{};
        D3D12_GPU_VIRTUAL_ADDRESS address{};
        std::chrono::steady_clock::time_point lastUsed{};
    };
    struct Batch {
        struct ComputeSlot {
            ComPtr<ID3D12CommandAllocator> allocator;
            ComPtr<ID3D12GraphicsCommandList> list;
        };
        std::array<ComputeSlot,2> compute;
        unsigned computeCount{};
        ComPtr<ID3D12CommandAllocator> allocator;
        std::vector<UploadPage> uploadPages;
        std::vector<ComPtr<ID3D12Resource>> retired;
        std::vector<unsigned> retiredDescriptors;
        DrawBundles drawBundles;
        std::uint64_t fence{};
        std::uint64_t timingFrame{};
        unsigned timingPoints{};
    };

    Impl(HWND window,int width,int height,bool offscreen);
    void check() const;
    void wait(std::uint64_t value);
    void waitForFrameSlot();
    void collect();
    bool prepareTiming();
    void collectTiming();
    void sampleMemory();
    void beginCommands();
    bool prepareCompute();
    void splitGraphics();
    void waitCompute(std::uint64_t value);
    GeometryWrites<ID3D12Resource*> geometryWrites;
    void publishGeometry(std::span<ID3D12Resource* const> pages);
    void finishGeometryWrites();
    void submit(bool wait);
    void createOutputs(int width,int height);
    void transitionOutput(D3D12_RESOURCE_STATES state);
    D3D12_CPU_DESCRIPTOR_HANDLE rtv(unsigned index) const noexcept;

    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIAdapter3> memoryAdapter;
    ComPtr<ID3D12Device> gpu;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandQueue> computeQueue;
    ComPtr<ID3D12Fence> graphicsReady,computeReady;
    ComputeTimeline timeline;
    ComPtr<IDXGISwapChain3> swap;
    ComPtr<ID3D12DescriptorHeap> shaderHeap,renderTargets;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12GraphicsCommandList7> enhanced;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12QueryHeap> timingQueries;
    ComPtr<ID3D12Resource> timingResults;
    UINT64 timestampFrequency{};
    bool timingAttempted{};
    std::uint64_t sceneFrame{},completedTimingFrame{};
    TimingTicks completedTicks{};
    DXGI_QUERY_VIDEO_MEMORY_INFO localMemory{};
    std::chrono::steady_clock::time_point memorySampled{};
    std::uint64_t memorySampleId{};
    double queueWaitMilliseconds{};
    std::chrono::steady_clock::time_point lastQueueWait{};
    bool trackQueueWait{};
    Event event,frameSlot;
    std::array<Batch,frameCount> batches;
    std::array<ComPtr<ID3D12Resource>,frameCount> outputs;
    std::array<D3D12_RESOURCE_STATES,frameCount> outputStates{};
    std::vector<unsigned> freeDescriptors;
    unsigned nextDescriptor{},srvStride{},rtvStride{},batchIndex{},targetIndex{};
    std::size_t pendingUploadBytes{},uploadPageIndex{};
    std::uint64_t fenceValue{};
    GraphicsAdapter info;
    int width{},height{};
    unsigned swapFlags{};
    bool hdr10{};
    bool recording{},outputActive{},vrs{};
};

Device::Impl::Impl(HWND window,int initialWidth,int initialHeight,bool offscreen) {
    if (initialWidth<=0 || initialHeight<=0 || (!offscreen && !window))
        throw std::invalid_argument("Invalid Direct3D 12 window or render size");

    const auto windows=windowsVersion();
    if (windows.build && !supportsWindowsD3D12(windows)) {
        auto version=std::to_string(windows.build);
        if (windows.revision) version+='.'+std::to_string(*windows.revision);
        throw std::runtime_error("Windows build "+version+
            " needs an update for Direct3D 12. Use Windows 10 build 18363.1350 or later "
            "(19041 and 19042 need revision 789 or later), or Windows 11.");
    }

    UINT factoryFlags=0;
#if defined(_DEBUG)
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(debug.GetAddressOf())))) {
        debug->EnableDebugLayer();
        factoryFlags=DXGI_CREATE_FACTORY_DEBUG;
    }
#endif
    auto factoryStatus=CreateDXGIFactory2(factoryFlags,IID_PPV_ARGS(factory.GetAddressOf()));
    if (factoryFlags && factoryStatus==DXGI_ERROR_SDK_COMPONENT_MISSING)
        factoryStatus=CreateDXGIFactory2(0,IID_PPV_ARGS(factory.GetAddressOf()));
    require(factoryStatus,"Create DXGI factory");
    AdapterEnumeration adapters(*factory.Get());
    const auto requested=requestedAdapter();
    auto best=Preference::Unsupported;
    for (UINT index=0;;++index) {
        ComPtr<IDXGIAdapter1> candidate;
        const auto status=adapters.next(index,candidate);
        if (status==DXGI_ERROR_NOT_FOUND || (FAILED(status) && gpu)) break;
        require(status,"Enumerate DXGI adapters");
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc)) || (desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0) continue;
        GraphicsAdapter properties;
        auto selected=probeAdapter(candidate,desc,properties);
        const auto rank=preference(properties,requested);
        // DXGI's high-performance ordering breaks ties. Keep the first viable fallback.
        if (rank<=best) continue;
        best=rank;
        adapter=std::move(candidate);
        gpu=std::move(selected);
        info=std::move(properties);
        info.current=true;
        if (best==Preference::Requested || (!requested && best==Preference::NvidiaDxr)) break;
    }
    if (!gpu) throw std::runtime_error(
        "No hardware Direct3D 12 adapter with Feature Level 12_0, Shader Model 6.6, and Resource Binding Tier 3");
    adapter.As(&memoryAdapter);

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    require(gpu->CreateCommandQueue(&queueDesc,IID_PPV_ARGS(queue.GetAddressOf())),"Create Direct3D 12 command queue");
    require(gpu->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(fence.GetAddressOf())),"Create Direct3D 12 fence");
    event.reset(CreateEventW(nullptr,FALSE,FALSE,nullptr));
    if (!event) require(HRESULT_FROM_WIN32(GetLastError()),"Create Direct3D 12 fence event");
    for (auto& batch:batches)
        require(gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(batch.allocator.GetAddressOf())),
            "Create Direct3D 12 command allocator");
    require(gpu->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,batches.front().allocator.Get(),nullptr,
        IID_PPV_ARGS(list.GetAddressOf())),"Create Direct3D 12 command list");
    require(list->Close(),"Close initial Direct3D 12 command list");

    if (!prepareCompute()) {
        for (auto& batch:batches) batch.compute={};
        computeQueue.Reset();
        graphicsReady.Reset();
        computeReady.Reset();
    }

    info.d3d12EnhancedBarriers=info.d3d12EnhancedBarriers && SUCCEEDED(list.As(&enhanced));
    ComPtr<ID3D12GraphicsCommandList4> rayList;
    info.d3d12HardwareRayTracing=info.d3d12HardwareRayTracing && SUCCEEDED(list.As(&rayList));
    info.d3d12ShaderExecutionReordering&=info.d3d12HardwareRayTracing;
    ComPtr<ID3D12GraphicsCommandList6> meshList;
    info.d3d12MeshShaders=info.d3d12MeshShaders && SUCCEEDED(list.As(&meshList));
    D3D12_FEATURE_DATA_D3D12_OPTIONS6 shadingRate{};
    ComPtr<ID3D12GraphicsCommandList5> vrsList;
    vrs=SUCCEEDED(gpu->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6,&shadingRate,sizeof(shadingRate))) &&
        shadingRate.VariableShadingRateTier>=D3D12_VARIABLE_SHADING_RATE_TIER_1 && SUCCEEDED(list.As(&vrsList));

    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors=descriptorCount;
    srvDesc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    require(gpu->CreateDescriptorHeap(&srvDesc,IID_PPV_ARGS(shaderHeap.GetAddressOf())),
        "Create Direct3D 12 shader descriptor heap");
    srvStride=gpu->GetDescriptorHandleIncrementSize(srvDesc.Type);
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors=frameCount;
    require(gpu->CreateDescriptorHeap(&rtvDesc,IID_PPV_ARGS(renderTargets.GetAddressOf())),
        "Create Direct3D 12 output descriptor heap");
    rtvStride=gpu->GetDescriptorHandleIncrementSize(rtvDesc.Type);
    freeDescriptors.reserve(descriptorCount);

    if (!offscreen) {
        BOOL tearing=FALSE;
        ComPtr<IDXGIFactory5> presentFeatures;
        if (SUCCEEDED(factory.As(&presentFeatures)) &&
            SUCCEEDED(presentFeatures->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof(tearing))) && tearing)
            swapFlags=DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=static_cast<UINT>(initialWidth);
        desc.Height=static_cast<UINT>(initialHeight);
        desc.Format=outputFormat;
        desc.SampleDesc.Count=1;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=frameCount;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        const auto latency=requestedFrameLatency();
        if (latency) swapFlags|=DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        ComPtr<IDXGISwapChain1> created;
        const auto createSwap=[&] {
            desc.Flags=swapFlags;
            return factory->CreateSwapChainForHwnd(queue.Get(),window,&desc,nullptr,nullptr,
                created.ReleaseAndGetAddressOf());
        };
        auto result=createSwap();
        // Some DXGI implementations reject waitable flip chains or tearing. Preserve
        // the successful flags across ResizeBuffers and never wait on a normal chain.
        if (FAILED(result) && latency) {
            swapFlags&=~static_cast<unsigned>(DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
            result=createSwap();
        }
        if (FAILED(result) && swapFlags) {
            swapFlags=0;
            result=createSwap();
        }
        require(result,"Create Direct3D 12 flip-model swap chain");
        require(created.As(&swap),"Get Direct3D 12 swap-chain interface");
        // Choose the output once, before taking buffer references or building PSOs.
        // On an SDR desktop DXGI can still advertise PQ conversion support.
        ComPtr<IDXGIOutput> monitor;
        ComPtr<IDXGIOutput6> advanced;
        DXGI_OUTPUT_DESC1 monitorInfo{};
        constexpr auto pq=DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
        wchar_t forceSdr[2]{};
        const bool sdr=GetEnvironmentVariableW(L"JSD_SDR",forceSdr,2)==1 && forceSdr[0]==L'1';
        if (!sdr && SUCCEEDED(swap->GetContainingOutput(&monitor)) && SUCCEEDED(monitor.As(&advanced)) &&
            SUCCEEDED(advanced->GetDesc1(&monitorInfo)) && monitorInfo.ColorSpace==pq &&
            SUCCEEDED(swap->ResizeBuffers(frameCount,desc.Width,desc.Height,DXGI_FORMAT_R10G10B10A2_UNORM,swapFlags))) {
            UINT support{};
            hdr10=SUCCEEDED(swap->CheckColorSpaceSupport(pq,&support)) &&
                (support&DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)!=0 && SUCCEEDED(swap->SetColorSpace1(pq));
            if (!hdr10)
                require(swap->ResizeBuffers(frameCount,desc.Width,desc.Height,outputFormat,swapFlags),
                    "Restore Direct3D 12 SDR swap chain");
        }
        if ((swapFlags&DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) &&
            SUCCEEDED(swap->SetMaximumFrameLatency(latency))) {
            const auto handle=swap->GetFrameLatencyWaitableObject();
            if (handle && handle!=INVALID_HANDLE_VALUE) {
                frameSlot.reset(handle);
                info.d3d12MaximumFrameLatency=latency;
                waitForFrameSlot();
            }
        }
        require(factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER),"Set Direct3D 12 window association");
    }
    createOutputs(initialWidth,initialHeight);
}

void Device::Impl::check() const {
    require(gpu->GetDeviceRemovedReason(),"Direct3D 12 device");
}

void Device::Impl::waitForFrameSlot() {
    // Pace *before* polling input for the next frame. Bound the wait so a display
    // mode change or a suspended window cannot strand the event loop. This is
    // distinct from fence contention tracked by the upload scheduler.
    if (!frameSlot) return;
    const auto status=WaitForSingleObject(frameSlot.get(),50);
    if (status==WAIT_TIMEOUT) check();
    else if (status!=WAIT_OBJECT_0) {
        frameSlot.reset();
        info.d3d12MaximumFrameLatency=0;
    }
}

void Device::Impl::wait(std::uint64_t value) {
    check();
    if (fence->GetCompletedValue()>=value) return;
    const auto began=trackQueueWait?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    require(fence->SetEventOnCompletion(value,event.get()),"Register Direct3D 12 fence wait");
    const auto status=WaitForSingleObject(event.get(),INFINITE);
    if (status==WAIT_FAILED) require(HRESULT_FROM_WIN32(GetLastError()),"Wait for Direct3D 12 fence");
    if (status!=WAIT_OBJECT_0) throw std::runtime_error("Unexpected Direct3D 12 fence wait status");
    check();
    lastQueueWait=std::chrono::steady_clock::now();
    if (trackQueueWait)
        queueWaitMilliseconds+=std::chrono::duration<double,std::milli>(lastQueueWait-began).count();
}

void Device::Impl::collect() {
    const auto completed=fence->GetCompletedValue();
    for (unsigned i=0;i<frameCount;++i) {
        auto& batch=batches[i];
        if ((recording && i==batchIndex) || batch.fence>completed) continue;
        batch.retired.clear();
        freeDescriptors.insert(freeDescriptors.end(),batch.retiredDescriptors.begin(),batch.retiredDescriptors.end());
        batch.retiredDescriptors.clear();
    }
}

bool Device::Impl::prepareTiming() {
    if (timingAttempted) return bool(timingResults);
    timingAttempted=true;
    if (FAILED(queue->GetTimestampFrequency(&timestampFrequency)) || !timestampFrequency) return false;
    const D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_TIMESTAMP,frameCount*timingPointCount,0};
    if (FAILED(gpu->CreateQueryHeap(&queries,IID_PPV_ARGS(timingQueries.GetAddressOf())))) return false;
    const auto properties=heap(D3D12_HEAP_TYPE_READBACK);
    const auto desc=buffer(frameCount*sizeof(TimingTicks));
    if (FAILED(gpu->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,IID_PPV_ARGS(timingResults.GetAddressOf())))) {
        timingQueries.Reset();
        return false;
    }
    return true;
}

void Device::Impl::collectTiming() {
    if (!timingResults) return;
    const auto completed=fence->GetCompletedValue();
    if (completed==std::numeric_limits<std::uint64_t>::max()) return;
    for (unsigned i=0;i<frameCount;++i) {
        auto& batch=batches[i];
        if ((recording && i==batchIndex) || batch.fence>completed || batch.timingPoints!=timingPointCount) continue;
        batch.timingPoints=0;
        if (batch.timingFrame<=completedTimingFrame) continue;
        const auto offset=i*sizeof(TimingTicks);
        const D3D12_RANGE read{offset,offset+sizeof(TimingTicks)};
        void* mapped=nullptr;
        if (FAILED(timingResults->Map(0,&read,&mapped))) continue;
        TimingTicks ticks;
        std::memcpy(ticks.data(),static_cast<const std::byte*>(mapped)+offset,sizeof(ticks));
        const D3D12_RANGE noWrites{0,0};
        timingResults->Unmap(0,&noWrites);
        if (ticks.front()>=ticks.back() || !std::is_sorted(ticks.begin(),ticks.end())) continue;
        completedTimingFrame=batch.timingFrame;
        completedTicks=ticks;
    }
}

void Device::Impl::sampleMemory() {
    if (!memoryAdapter) return;
    const auto now=std::chrono::steady_clock::now();
    if (memorySampled!=std::chrono::steady_clock::time_point{} &&
        now-memorySampled<std::chrono::milliseconds(250)) return;
    memorySampled=now;
    ++memorySampleId;
    DXGI_QUERY_VIDEO_MEMORY_INFO memoryInfo{};
    if (SUCCEEDED(memoryAdapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&memoryInfo)))
        localMemory=memoryInfo;
    else localMemory={};
}

bool Device::Impl::prepareCompute() {
    char option[2]{};
    const bool configured=GetEnvironmentVariableA("JSD_D3D12_ASYNC_COMPUTE",option,2)==1;
    if (configured && option[0]=='0') return false;
    D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
    if ((!configured || option[0]!='1') &&
        (FAILED(gpu->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE,&architecture,sizeof(architecture))) ||
         architecture.UMA)) return false;
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type=D3D12_COMMAND_LIST_TYPE_COMPUTE;
    if (FAILED(gpu->CreateCommandQueue(&desc,IID_PPV_ARGS(computeQueue.GetAddressOf()))) ||
        FAILED(gpu->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(graphicsReady.GetAddressOf()))) ||
        FAILED(gpu->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(computeReady.GetAddressOf())))) return false;
    for (auto& batch:batches) for (auto& slot:batch.compute) {
        if (FAILED(gpu->CreateCommandAllocator(desc.Type,IID_PPV_ARGS(slot.allocator.GetAddressOf()))) ||
            FAILED(gpu->CreateCommandList(0,desc.Type,slot.allocator.Get(),nullptr,
                IID_PPV_ARGS(slot.list.GetAddressOf()))) || FAILED(slot.list->Close())) return false;
    }
    return true;
}

void Device::Impl::beginCommands() {
    if (recording) return;
    auto& batch=batches[batchIndex];
    wait(batch.fence);
    batch.drawBundles.reclaim();
    batch.computeCount=0;
    // Collect results before resetting a command slot that owns their query range.
    if (batch.timingPoints==timingPointCount) collectTiming();
    batch.timingFrame=0;
    batch.timingPoints=0;
    collect();
    if (!batch.uploadPages.empty())
        recycleUploadPages(batch.uploadPages,std::chrono::steady_clock::now());
    uploadPageIndex=0;
    pendingUploadBytes=0;
    require(batch.allocator->Reset(),"Reset Direct3D 12 command allocator");
    require(list->Reset(batch.allocator.Get(),nullptr),"Reset Direct3D 12 command list");
    recording=true;
}

// A cut between dependent phases keeps the direct allocator, uploads,
// timestamp range, bundles and deferred releases in their original frame.
void Device::Impl::splitGraphics() {
    finishGeometryWrites();
    require(list->Close(),"Close Direct3D 12 scene phase");
    ID3D12CommandList* lists[]{list.Get()};
    queue->ExecuteCommandLists(1,lists);
    require(list->Reset(batches[batchIndex].allocator.Get(),nullptr),"Continue Direct3D 12 scene");
}

void Device::Impl::waitCompute(std::uint64_t value) {
    require(queue->Wait(computeReady.Get(),value),"Order graphics after compute");
}

bool Device::supportsAsyncCompute() const noexcept { return impl->computeQueue.Get()!=nullptr; }
bool Device::canOverlapScene() const noexcept {
    return supportsAsyncCompute() && impl->recording && impl->outputActive &&
        !impl->batches[impl->batchIndex].computeCount;
}
ID3D12GraphicsCommandList* Device::beginCompute() {
    auto& batch=impl->batches[impl->batchIndex];
    if (!supportsAsyncCompute() || !impl->recording || batch.computeCount>=batch.compute.size())
        throw std::logic_error("No free Direct3D 12 compute slot in this frame");
    auto& slot=batch.compute[batch.computeCount++];
    // beginCommands retired this frame slot through the final direct fence.
    require(slot.allocator->Reset(),"Reset Direct3D 12 compute allocator");
    require(slot.list->Reset(slot.allocator.Get(),nullptr),"Reset Direct3D 12 compute list");
    return slot.list.Get();
}

void Device::dispatchAsync() {
    auto& state=*impl;
    auto& batch=state.batches[state.batchIndex];
    auto* list=batch.compute.at(batch.computeCount-1u).list.Get();
    require(list->Close(),"Close Direct3D 12 compute phase");
    state.splitGraphics();
    state.timeline.launch([&](std::uint64_t serial) {
        require(state.queue->Signal(state.graphicsReady.Get(),serial),"Publish compute inputs");
        require(state.computeQueue->Wait(state.graphicsReady.Get(),serial),"Order compute after graphics");
        ID3D12CommandList* lists[]{list};
        state.computeQueue->ExecuteCommandLists(1,lists);
        require(state.computeQueue->Signal(state.computeReady.Get(),serial),"Publish compute output");
    },[&](std::uint64_t prior) { state.waitCompute(prior); });
}

void Device::joinCompute() {
    if (!impl->timeline.pending()) return;
    impl->splitGraphics();
    impl->timeline.join([this](std::uint64_t value) { impl->waitCompute(value); });
}

void Device::Impl::submit(bool waitForGpu) {
    if (recording) {
        // Also cover an interrupted render before recycling frame storage.
        timeline.join([this](std::uint64_t value) { waitCompute(value); });
        finishGeometryWrites();
        require(list->Close(),"Close Direct3D 12 command list");
        ID3D12CommandList* lists[]{list.Get()};
        queue->ExecuteCommandLists(1,lists);
        recording=false;
        require(queue->Signal(fence.Get(),fenceValue+1u),"Submit Direct3D 12 fence");
        batches[batchIndex].fence=++fenceValue;
        batchIndex=(batchIndex+1u)%frameCount;
    }
    if (waitForGpu) wait(fenceValue);
    collect();
}

D3D12_CPU_DESCRIPTOR_HANDLE Device::Impl::rtv(unsigned index) const noexcept {
    auto handle=renderTargets->GetCPUDescriptorHandleForHeapStart();
    handle.ptr+=std::size_t(index)*rtvStride;
    return handle;
}

void Device::Impl::createOutputs(int newWidth,int newHeight) {
    if (newWidth<=0 || newHeight<=0 || newWidth>D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        newHeight>D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw std::invalid_argument("Invalid Direct3D 12 render size");
    if (width==newWidth && height==newHeight) return;
    const bool replacing=width>0;
    if (replacing) {
        submit(true);
        // A queue signal after Present also sequences any outstanding swap-chain work.
        require(queue->Signal(fence.Get(),fenceValue+1u),"Synchronize Direct3D 12 output resize");
        wait(++fenceValue);
        for (auto& output:outputs) output.Reset();
    }
    outputActive=false;
    if (swap) {
        if (replacing)
            require(swap->ResizeBuffers(frameCount,static_cast<UINT>(newWidth),static_cast<UINT>(newHeight),
                hdr10?DXGI_FORMAT_R10G10B10A2_UNORM:outputFormat,swapFlags),"Resize Direct3D 12 swap-chain buffers");
        if (replacing && hdr10)
            require(swap->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020),"Restore HDR10 color space");
        for (unsigned i=0;i<frameCount;++i) {
            require(swap->GetBuffer(i,IID_PPV_ARGS(outputs[i].GetAddressOf())),"Get Direct3D 12 backbuffer");
            gpu->CreateRenderTargetView(outputs[i].Get(),nullptr,rtv(i));
        }
        outputStates.fill(D3D12_RESOURCE_STATE_PRESENT);
        targetIndex=swap->GetCurrentBackBufferIndex();
    } else {
        const auto properties=heap(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=static_cast<UINT>(newWidth);
        desc.Height=static_cast<UINT>(newHeight);
        desc.DepthOrArraySize=1;
        desc.MipLevels=1;
        desc.Format=outputFormat;
        desc.SampleDesc.Count=1;
        desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        require(gpu->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET,nullptr,IID_PPV_ARGS(outputs[0].GetAddressOf())),
            "Create offscreen Direct3D 12 render target");
        gpu->CreateRenderTargetView(outputs[0].Get(),nullptr,rtv(0));
        outputStates[0]=D3D12_RESOURCE_STATE_RENDER_TARGET;
        targetIndex=0;
    }
    width=newWidth;
    height=newHeight;
}

void Device::Impl::transitionOutput(D3D12_RESOURCE_STATES state) {
    auto& current=outputStates[targetIndex];
    if (current==state) return;
    beginCommands();
    const auto resource=outputs[targetIndex].Get();
    if (enhanced) {
        const auto before=outputBarrierState(current),after=outputBarrierState(state);
        D3D12_TEXTURE_BARRIER barrier{};
        barrier.SyncBefore=before.sync;
        barrier.SyncAfter=after.sync;
        barrier.AccessBefore=before.access;
        barrier.AccessAfter=after.access;
        barrier.LayoutBefore=before.layout;
        barrier.LayoutAfter=after.layout;
        barrier.pResource=resource;
        barrier.Subresources.IndexOrFirstMipLevel=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        D3D12_BARRIER_GROUP group{};
        group.Type=D3D12_BARRIER_TYPE_TEXTURE;
        group.NumBarriers=1;
        group.pTextureBarriers=&barrier;
        enhanced->Barrier(1,&group);
    } else {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,current,state};
        list->ResourceBarrier(1,&barrier);
    }
    current=state;
}

Device::Device(HWND window,int width,int height,bool offscreen):impl(std::make_unique<Impl>(window,width,height,offscreen)) {}
Device::~Device() {
    try { impl->submit(true); } catch (...) { /* A removed device cannot complete its fence. */ }
}

ID3D12Device* Device::device() const noexcept { return impl->gpu.Get(); }
ID3D12GraphicsCommandList* Device::commands() {
    impl->beginCommands();
    return impl->list.Get();
}
ID3D12DescriptorHeap* Device::srvHeap() const noexcept { return impl->shaderHeap.Get(); }
GraphicsAdapter Device::adapterInfo() const { return impl->info; }
bool Device::hdr10() const noexcept { return impl->hdr10; }
bool Device::variableRefresh() const noexcept {
    return impl->swap && (impl->swapFlags&DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)!=0;
}
bool Device::supportsVrs() const noexcept { return impl->vrs; }
std::uint64_t Device::nextSceneFrameId() noexcept { return ++impl->sceneFrame; }
void Device::resetQueueWait(bool enabled) noexcept {
    impl->trackQueueWait=enabled;
    impl->queueWaitMilliseconds=0;
}
double Device::queueWaitMilliseconds() const noexcept { return impl->queueWaitMilliseconds; }
bool Device::recentQueueWait() const noexcept {
    return std::chrono::steady_clock::now()-impl->lastQueueWait < std::chrono::milliseconds(20);
}

void Device::beginTiming(std::uint64_t frameId) {
    auto& state=*impl;
    auto& batch=state.batches[state.batchIndex];
    if (!state.recording || batch.timingFrame || !state.prepareTiming()) return;
    batch.timingFrame=frameId;
    timestamp(TimingPoint::Start);
}

void Device::timestamp(TimingPoint point) noexcept {
    auto& state=*impl;
    auto& batch=state.batches[state.batchIndex];
    const auto index=static_cast<unsigned>(point);
    if (!state.recording || !batch.timingFrame || index!=batch.timingPoints) return;
    state.list->EndQuery(state.timingQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,state.batchIndex*timingPointCount+index);
    ++batch.timingPoints;
}

void Device::endTiming() noexcept {
    auto& state=*impl;
    const auto& batch=state.batches[state.batchIndex];
    if (!state.recording || batch.timingPoints!=static_cast<unsigned>(TimingPoint::End)) return;
    timestamp(TimingPoint::End);
    state.list->ResolveQueryData(state.timingQueries.Get(),D3D12_QUERY_TYPE_TIMESTAMP,
        state.batchIndex*timingPointCount,timingPointCount,state.timingResults.Get(),state.batchIndex*sizeof(TimingTicks));
}

std::uint64_t Device::updateMemoryStatistics(Statistics& stats) {
    auto& state=*impl;
    state.sampleMemory();
    stats.gpuMemoryUsageBytes=state.localMemory.CurrentUsage;
    stats.gpuMemoryBudgetBytes=state.localMemory.Budget;
    return state.memorySampleId;
}

void Device::updateGpuStatistics(Statistics& stats) {
    auto& state=*impl;
    state.collectTiming();
    updateMemoryStatistics(stats);
    if (!state.completedTimingFrame || !stats.frameId) return;
    stats.gpuTimingFrameId=state.completedTimingFrame;
    const auto elapsed=[&](TimingPoint begin,TimingPoint end) {
        const auto first=state.completedTicks[static_cast<unsigned>(begin)];
        const auto last=state.completedTicks[static_cast<unsigned>(end)];
        return double(last-first)*1000.0/double(state.timestampFrequency);
    };
    stats.gpuMilliseconds=elapsed(TimingPoint::Start,TimingPoint::End);
    stats.gpuUploadMilliseconds=elapsed(TimingPoint::Start,TimingPoint::Shadows);
    stats.shadowMilliseconds=elapsed(TimingPoint::Shadows,TimingPoint::Volumetrics);
    stats.volumetricMilliseconds=elapsed(TimingPoint::Volumetrics,TimingPoint::Geometry);
    stats.geometryMilliseconds=elapsed(TimingPoint::Geometry,TimingPoint::Reflections);
    stats.reflectionMilliseconds=elapsed(TimingPoint::Reflections,TimingPoint::Transparency);
    stats.transparentMilliseconds=elapsed(TimingPoint::Transparency,TimingPoint::Post);
    stats.particleMilliseconds=elapsed(TimingPoint::Particles,TimingPoint::Post);
    stats.postMilliseconds=elapsed(TimingPoint::Post,TimingPoint::End);
}

void Device::beginOutput(int width,int height) {
    auto& state=*impl;
    state.createOutputs(width,height);
    state.outputActive=true;
    state.transitionOutput(D3D12_RESOURCE_STATE_RENDER_TARGET);
    state.beginCommands();
}
ID3D12Resource* Device::output() const noexcept { return impl->outputs[impl->targetIndex].Get(); }
D3D12_CPU_DESCRIPTOR_HANDLE Device::outputView() const noexcept { return impl->rtv(impl->targetIndex); }
std::pair<int,int> Device::outputSize() const noexcept { return {impl->width,impl->height}; }

FramePixels Device::capture() {
    auto& state=*impl;
    if (!state.outputActive && state.swap)
        throw std::logic_error("Capture the rendered frame before presenting the Direct3D 12 swap chain");
    const auto desc=output()->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 bytes=0;
    state.gpu->GetCopyableFootprints(&desc,0,1,0,&footprint,nullptr,nullptr,&bytes);
    auto readback=createBuffer(*state.gpu.Get(),static_cast<std::size_t>(bytes),
        D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
    const auto previous=state.outputStates[state.targetIndex];
    state.transitionOutput(D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION destination{},source{};
    destination.pResource=readback.Get();
    destination.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint=footprint;
    source.pResource=output();
    source.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    commands()->CopyTextureRegion(&destination,0,0,0,&source,nullptr);
    state.transitionOutput(previous);
    state.submit(true);
    const auto rowBytes=std::size_t(state.width)*4u;
    FramePixels pixels{state.width,state.height,std::vector<unsigned char>(rowBytes*std::size_t(state.height))};
    void* data=nullptr;
    const D3D12_RANGE read{0,static_cast<SIZE_T>(bytes)};
    require(readback->Map(0,&read,&data),"Map Direct3D 12 display readback");
    const auto* start=static_cast<const std::byte*>(data)+footprint.Offset;
    for (int row=0;row<state.height;++row)
        std::memcpy(pixels.rgba.data()+std::size_t(row)*rowBytes,
            start+std::size_t(row)*footprint.Footprint.RowPitch,rowBytes);
    const D3D12_RANGE written{0,0};
    readback->Unmap(0,&written);
    if (state.hdr10) {
        // Screenshot consumers always receive 8-bit sRGB, including in PQ mode.
        static const auto linear=[] {
            std::array<float,1024> lut{};
            for (unsigned i=0;i<lut.size();++i) {
                const float y=std::pow(float(i)/1023.f,1.f/78.84375f);
                lut[i]=std::pow(std::max(0.f,y-.8359375f)/(18.8515625f-18.6875f*y),
                    1.f/.1593017578125f)*(10000.f/203.f);
            }
            return lut;
        }();
        const auto srgb=[](float v) {
            v=std::clamp(v,0.f,1.f);
            const float s=v<.0031308f?12.92f*v:1.055f*std::pow(v,1.f/2.4f)-.055f;
            return static_cast<unsigned char>(s*255.f+.5f);
        };
        for (std::size_t i=0;i<pixels.rgba.size();i+=4) {
            auto* c=&pixels.rgba[i];
            std::uint32_t bits{};
            std::memcpy(&bits,c,sizeof(bits));
            const float r=linear[bits&1023u],g=linear[(bits>>10)&1023u],b=linear[(bits>>20)&1023u];
            c[0]=srgb(1.66049f*r-.58764f*g-.07285f*b);
            c[1]=srgb(-.12455f*r+1.1329f*g-.00835f*b);
            c[2]=srgb(-.01815f*r-.10058f*g+1.11873f*b);
            c[3]=255;
        }
    }
    return pixels;
}

void Device::submit(bool wait) { impl->submit(wait); }
void Device::waitIdle() { impl->submit(true); }
void Device::present(bool vsync) {
    auto& state=*impl;
    const bool flip=bool(state.swap) && state.outputActive;
    if (flip) state.transitionOutput(D3D12_RESOURCE_STATE_PRESENT);
    state.submit(false);
    if (flip) {
        const UINT flags=!vsync && (state.swapFlags&DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)?DXGI_PRESENT_ALLOW_TEARING:0;
        const auto status=state.swap->Present(vsync?1u:0u,flags);
        require(status,"Present Direct3D 12 frame");
        state.targetIndex=state.swap->GetCurrentBackBufferIndex();
        if (status!=DXGI_STATUS_OCCLUDED) state.waitForFrameSlot();
    }
    state.outputActive=false;
}
void Device::check() const { impl->check(); }

Descriptor Device::allocateSrv() {
    auto& state=*impl;
    state.collect();
    unsigned index;
    if (!state.freeDescriptors.empty()) {
        index=state.freeDescriptors.back();
        state.freeDescriptors.pop_back();
    } else {
        if (state.nextDescriptor>=descriptorCount)
            throw std::runtime_error("Direct3D 12 shader descriptor heap is full");
        index=state.nextDescriptor++;
    }
    auto cpu=state.shaderHeap->GetCPUDescriptorHandleForHeapStart();
    auto gpu=state.shaderHeap->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr+=std::size_t(index)*state.srvStride;
    gpu.ptr+=std::uint64_t(index)*state.srvStride;
    return {index,cpu,gpu};
}
void Device::retire(ComPtr<ID3D12Resource> resource,Descriptor descriptor) {
    auto& state=*impl;
    if (!state.recording && state.fence->GetCompletedValue()>=state.fenceValue) {
        if (descriptor) state.freeDescriptors.push_back(descriptor.index);
        return;
    }
    const unsigned slot=state.recording?state.batchIndex:(state.batchIndex+frameCount-1u)%frameCount;
    auto& batch=state.batches[slot];
    if (resource) batch.retired.push_back(std::move(resource));
    if (descriptor) batch.retiredDescriptors.push_back(descriptor.index);
}

DrawBundles& Device::drawBundles() {
    impl->beginCommands();
    return impl->batches[impl->batchIndex].drawBundles;
}

Upload Device::allocateUpload(std::size_t bytes,std::size_t alignment) {
    auto& state=*impl;
    if (!bytes) throw std::invalid_argument("Empty Direct3D 12 upload allocation");
    const auto alignedBytes=alignUp(bytes,alignment);
    if (!state.outputActive && state.pendingUploadBytes &&
        alignedBytes>uploadBatchBudget-std::min(uploadBatchBudget,state.pendingUploadBytes))
        state.submit(false);
    state.beginCommands();
    auto& pages=state.batches[state.batchIndex].uploadPages;
    const bool bulk=alignedBytes>uploadPageSize;
    for (std::size_t i=bulk?0u:state.uploadPageIndex;i<pages.size();++i) {
        auto& page=pages[i];
        if (!matchingUploadPage(page.size,alignedBytes)) continue;
        const auto offset=alignUp(page.used,alignment);
        if (offset>page.size || bytes>page.size-offset) continue;
        page.used=offset+bytes;
        if (!bulk) state.uploadPageIndex=i;
        state.pendingUploadBytes+=alignedBytes;
        return {page.resource.Get(),page.mapped+offset,page.address+offset,offset};
    }
    const auto size=alignUp(std::max(uploadPageSize,alignedBytes),D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
    auto resource=createBuffer(*state.gpu.Get(),size,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped=nullptr;
    const D3D12_RANGE noRead{0,0};
    require(resource->Map(0,&noRead,&mapped),"Map Direct3D 12 upload page");
    const auto address=resource->GetGPUVirtualAddress();
    auto& page=pages.emplace_back(Impl::UploadPage{std::move(resource),static_cast<std::byte*>(mapped),size,bytes,address});
    state.pendingUploadBytes+=alignedBytes;
    // Smaller previous pages may still serve future allocations this frame.
    return {page.resource.Get(),page.mapped,page.address,0};
}

ComPtr<ID3D12Resource> Device::geometryPage(std::size_t bytes) {
    return createBuffer(*device(),bytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
}

void Device::Impl::publishGeometry(std::span<ID3D12Resource* const> pages) {
    std::array<D3D12_RESOURCE_BARRIER,GeometryWrites<ID3D12Resource*>::capacity> barriers{};
    const auto read=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER;
    for (std::size_t i=0;i<pages.size();++i) {
        barriers[i].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[i].Transition={pages[i],D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COPY_DEST,read};
    }
    list->ResourceBarrier(static_cast<UINT>(pages.size()),barriers.data());
}

void Device::Impl::finishGeometryWrites() {
    geometryWrites.flush([this](auto pages) { publishGeometry(pages); });
}

void Device::finishGeometryWrites() { impl->finishGeometryWrites(); }

void Device::copyGeometry(ID3D12Resource* resource,unsigned offset,const Upload& upload,std::size_t bytes,bool fresh) {
    auto* list=commands();
    // The slot pool owns the page while in use. If the last slot is
    // released before flushing, retire() holds it through this list's fence.
    const bool first=impl->geometryWrites.begin(resource,[this](auto pages) { impl->publishGeometry(pages); });
    if (first && !fresh) {
        const auto read=D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER;
        transition(resource,read,D3D12_RESOURCE_STATE_COPY_DEST);
    }
    list->CopyBufferRegion(resource,offset,upload.resource,upload.offset,bytes);
}

ComPtr<ID3D12Resource> Device::uploadBuffer(std::span<const std::byte> bytes,D3D12_RESOURCE_STATES state,
                                           std::size_t capacity,std::span<const std::byte> tail) {
    if (bytes.empty()) throw std::invalid_argument("Empty Direct3D 12 buffer upload");
    if (tail.size()>std::numeric_limits<std::size_t>::max()-bytes.size())
        throw std::overflow_error("Direct3D 12 buffer upload size overflow");
    const auto size=bytes.size()+tail.size();
    const auto upload=allocateUpload(size,16);
    std::memcpy(upload.cpu,bytes.data(),bytes.size());
    if (!tail.empty()) std::memcpy(upload.cpu+bytes.size(),tail.data(),tail.size());
    auto resource=createBuffer(*device(),std::max(capacity,size),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
    commands()->CopyBufferRegion(resource.Get(),0,upload.resource,upload.offset,size);
    transition(resource.Get(),D3D12_RESOURCE_STATE_COPY_DEST,state);
    return resource;
}

void Device::transition(ID3D12Resource* resource,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to,
                        unsigned subresource) {
    if (from==to) return;
    auto& state=*impl;
    if (resource==state.outputs[state.targetIndex].Get()) {
        if (from!=state.outputStates[state.targetIndex] ||
            (subresource!=0 && subresource!=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES))
            throw std::logic_error("Inconsistent Direct3D 12 output transition");
        state.transitionOutput(to);
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition={resource,subresource,from,to};
    commands()->ResourceBarrier(1,&barrier);
}
}
