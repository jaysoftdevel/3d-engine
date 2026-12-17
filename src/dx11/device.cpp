#include "device.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace rf::gfx::dx11 {
namespace {
constexpr std::array levels{D3D_FEATURE_LEVEL_11_1,D3D_FEATURE_LEVEL_11_0};

class AdapterList {
public:
    AdapterList() {
        require(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())),"Create DXGI factory");
        factory.As(&preference);
    }

    HRESULT next(unsigned index,ComPtr<IDXGIAdapter1>& adapter) const {
        if (preference)
            return preference->EnumAdapterByGpuPreference(index,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(adapter.GetAddressOf()));
        return factory->EnumAdapters1(index,adapter.GetAddressOf());
    }

    ComPtr<IDXGIFactory2> factory;
    ComPtr<IDXGIFactory6> preference;
};

GraphicsAdapter describe(IDXGIAdapter1& adapter) {
    DXGI_ADAPTER_DESC1 desc{};
    require(adapter.GetDesc1(&desc),"Read DXGI adapter");
    GraphicsAdapter info;
    std::array<char,512> name{};
    if (WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name.data(),int(name.size()),nullptr,nullptr)>0)
        info.name=name.data();
    else info.name="DXGI hardware adapter";
    info.vendorId=desc.VendorId;
    info.deviceId=desc.DeviceId;
    info.dedicatedBytes=desc.DedicatedVideoMemory;
    info.software=(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
    info.nativeId=(std::uint64_t(std::uint32_t(desc.AdapterLuid.HighPart))<<32u)|desc.AdapterLuid.LowPart;
    return info;
}

HRESULT createDevice(IDXGIAdapter1* adapter,D3D_FEATURE_LEVEL& level,
                     ID3D11Device** device=nullptr,ID3D11DeviceContext** context=nullptr) {
    constexpr unsigned flags=D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    auto result=D3D11CreateDevice(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,flags,levels.data(),UINT(levels.size()),
        D3D11_SDK_VERSION,device,&level,context);
    if (result==E_INVALIDARG)
        result=D3D11CreateDevice(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,flags,&levels.back(),1,
            D3D11_SDK_VERSION,device,&level,context);
    return result;
}
}

void require(HRESULT result,const char* operation) {
    if (FAILED(result))
        throw std::runtime_error(std::string(operation)+" failed (HRESULT "+std::to_string(std::uint32_t(result))+")");
}

std::vector<GraphicsAdapter> adapters(const GraphicsAdapter* active) {
    const AdapterList list;
    std::vector<GraphicsAdapter> output;
    for (unsigned index=0;;++index) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(list.next(index,adapter))) break;
        auto info=describe(*adapter.Get());
        if (active && info.nativeId==active->nativeId) info=*active;
        else if (!info.software) {
            D3D_FEATURE_LEVEL level{};
            if (SUCCEEDED(createDevice(adapter.Get(),level))) info.d3d11FeatureLevel=unsigned(level);
        }
        output.push_back(std::move(info));
    }
    return output;
}

Device::Device(HWND window,int width,int height,bool headless) {
    const AdapterList list;
    for (unsigned index=0;;++index) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(list.next(index,adapter))) break;
        auto info=describe(*adapter.Get());
        if (info.software) continue;
        D3D_FEATURE_LEVEL level{};
        if (FAILED(createDevice(adapter.Get(),level,device_.ReleaseAndGetAddressOf(),
                context_.ReleaseAndGetAddressOf()))) continue;
        info.d3d11FeatureLevel=unsigned(level);
        info.current=true;
        info_=std::move(info);
        adapter.As(&memory_);
        break;
    }
    if (!device_)
        throw std::runtime_error("No hardware Direct3D 11 adapter at feature level 11_0 or higher was found");
    if (!headless) {
        ComPtr<IDXGIFactory5> presentFeatures;
        BOOL allowTearing=FALSE;
        if (SUCCEEDED(list.factory.As(&presentFeatures)))
            presentFeatures->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&allowTearing,sizeof(allowTearing));
        tearing_=allowTearing!=FALSE;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width=UINT(width);
        desc.Height=UINT(height);
        desc.Format=outputFormat;
        desc.SampleDesc.Count=1;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount=2;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags=tearing_?UINT(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING):0u;
        require(list.factory->CreateSwapChainForHwnd(device_.Get(),window,&desc,nullptr,nullptr,swap_.GetAddressOf()),
            "Create Direct3D 11 swap chain");
        require(list.factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER),"Set DXGI window association");
    }
    beginOutput(width,height);
}

void Device::beginOutput(int width,int height) {
    if (width==width_ && height==height_ && output_) return;
    if (width<=0 || height<=0 || width>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw std::invalid_argument("Invalid Direct3D 11 output size");
    context().OMSetRenderTargets(0,nullptr,nullptr);
    if (swap_ && width_ && height_)
        require(swap_->ResizeBuffers(0,UINT(width),UINT(height),DXGI_FORMAT_UNKNOWN,
            tearing_?UINT(DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING):0u),"Resize Direct3D 11 swap chain");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=UINT(width);
    desc.Height=UINT(height);
    desc.MipLevels=desc.ArraySize=1;
    desc.Format=outputFormat;
    desc.SampleDesc.Count=1;
    desc.Usage=D3D11_USAGE_DEFAULT;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET;
    require(gpu().CreateTexture2D(&desc,nullptr,output_.ReleaseAndGetAddressOf()),"Create Direct3D 11 output");
    require(gpu().CreateRenderTargetView(output_.Get(),nullptr,target_.ReleaseAndGetAddressOf()),"Create Direct3D 11 output view");
    width_=width;
    height_=height;
}

void Device::present(bool vsync) {
    if (!swap_) return;
    context().OMSetRenderTargets(0,nullptr,nullptr);
    ComPtr<ID3D11Texture2D> back;
    require(swap_->GetBuffer(0,IID_PPV_ARGS(back.GetAddressOf())),"Read DXGI back buffer");
    context().CopyResource(back.Get(),output_.Get());
    back.Reset();
    require(swap_->Present(vsync?1u:0u,!vsync && tearing_?UINT(DXGI_PRESENT_ALLOW_TEARING):0u),"Present Direct3D 11 frame");
}

FramePixels Device::capture() {
    context().OMSetRenderTargets(0,nullptr,nullptr);
    D3D11_TEXTURE2D_DESC desc{};
    output_->GetDesc(&desc);
    desc.Usage=D3D11_USAGE_STAGING;
    desc.BindFlags=0;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    require(gpu().CreateTexture2D(&desc,nullptr,staging.GetAddressOf()),"Create Direct3D 11 readback");
    context().CopyResource(staging.Get(),output_.Get());
    const auto stride=std::size_t(width_)*4u;
    FramePixels pixels{width_,height_,std::vector<unsigned char>(stride*std::size_t(height_))};
    D3D11_MAPPED_SUBRESOURCE map{};
    require(context().Map(staging.Get(),0,D3D11_MAP_READ,0,&map),"Map Direct3D 11 readback");
    for (int row=0;row<height_;++row)
        std::memcpy(pixels.rgba.data()+std::size_t(row)*stride,
            static_cast<const unsigned char*>(map.pData)+std::size_t(row)*map.RowPitch,stride);
    context().Unmap(staging.Get(),0);
    return pixels;
}

void Device::check() { require(gpu().GetDeviceRemovedReason(),"Direct3D 11 device"); }

void Device::wait() {
    const D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT,0};
    ComPtr<ID3D11Query> fence;
    require(gpu().CreateQuery(&desc,fence.GetAddressOf()),"Create Direct3D 11 event query");
    context().End(fence.Get());
    context().Flush();
    const auto timeout=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for (;;) {
        const auto status=context().GetData(fence.Get(),nullptr,0,D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (status==S_OK) break;
        require(status,"Wait for Direct3D 11 query");
        check();
        if (std::chrono::steady_clock::now()>=timeout) throw std::runtime_error("Direct3D 11 GPU wait timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void Device::memoryStatistics(Statistics& stats) const {
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (memory_ && SUCCEEDED(memory_->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info))) {
        stats.gpuMemoryUsageBytes=info.CurrentUsage;
        stats.gpuMemoryBudgetBytes=info.Budget;
    }
}

ComPtr<ID3D11Buffer> Device::buffer(unsigned bytes,unsigned binding,D3D11_USAGE usage,const void* initial) const {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=bytes;
    desc.Usage=usage;
    desc.BindFlags=binding;
    desc.CPUAccessFlags=usage==D3D11_USAGE_DYNAMIC?D3D11_CPU_ACCESS_WRITE:0u;
    D3D11_SUBRESOURCE_DATA data{initial,0,0};
    ComPtr<ID3D11Buffer> result;
    require(gpu().CreateBuffer(&desc,initial?&data:nullptr,result.GetAddressOf()),"Allocate Direct3D 11 buffer");
    return result;
}
}
