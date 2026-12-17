#include "frontier/platform.hpp"

#ifdef JSD_NATIVE_D3D11
#include "dx11/device.hpp"
#elif defined(_WIN32)
#include "dx12/adapter_enumeration.hpp"
#endif

namespace rf {
#if defined(_WIN32) && !defined(JSD_NATIVE_D3D11)
namespace {
std::string adapterName(const wchar_t* name) {
    const int size=WideCharToMultiByte(CP_UTF8,0,name,-1,nullptr,0,nullptr,nullptr);
    if (size<=1) return {};
    std::string result(static_cast<std::size_t>(size),'\0');
    if (!WideCharToMultiByte(CP_UTF8,0,name,-1,result.data(),size,nullptr,nullptr)) return {};
    result.pop_back();
    return result;
}

std::uint64_t adapterId(const LUID& luid) {
    return (std::uint64_t(std::uint32_t(luid.HighPart))<<32) | luid.LowPart;
}

}
#endif

std::vector<GraphicsAdapter> Platform::graphicsAdapters(const Platform* current) {
#ifdef JSD_NATIVE_D3D11
    try {
        return gfx::dx11::adapters(current?&current->direct3DDevice().adapterInfo():nullptr);
    } catch (const std::runtime_error&) {
        return {};
    }
#else
    std::vector<GraphicsAdapter> result;
#ifdef _WIN32
    namespace dx12=gfx::dx12;
    dx12::ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory2(0,IID_PPV_ARGS(factory.GetAddressOf())))) return result;
    dx12::AdapterEnumeration adapters(*factory.Get());
    const auto active=current?current->direct3DDevice().adapterInfo():GraphicsAdapter{};
    for (UINT index=0;;++index) {
        dx12::ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(adapters.next(index,adapter))) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc))) continue;
        const auto nativeId=adapterId(desc.AdapterLuid);
        if (current && nativeId==active.nativeId) {
            result.push_back(active);
            continue;
        }

        auto& info=result.emplace_back();
        info.name=adapterName(desc.Description);
        info.vendorId=desc.VendorId;
        info.deviceId=desc.DeviceId;
        info.dedicatedBytes=desc.DedicatedVideoMemory;
        info.nativeId=nativeId;
        info.software=(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        dx12::ComPtr<ID3D12Device> device;
        if (!info.software && SUCCEEDED(D3D12CreateDevice(adapter.Get(),dx12::minimumFeatureLevel,
            IID_PPV_ARGS(device.GetAddressOf())))) dx12::inspectAdapterFeatures(*device.Get(),info);
    }
#else
    (void)current;
#endif
    return result;
#endif
}
}
