#include "frontier/platform.hpp"

#ifdef JSD_NATIVE_D3D11
#include "dx11/device.hpp"
#elif defined(_WIN32)
#include "dx12/adapter_enumeration.hpp"
#endif

namespace rf {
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
        if (current && dx12::adapterId(desc.AdapterLuid)==active.nativeId) {
            result.push_back(active);
            continue;
        }

        dx12::probeAdapter(adapter,desc,result.emplace_back());
    }
#else
    (void)current;
#endif
    return result;
#endif
}
}
