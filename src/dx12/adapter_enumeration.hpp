#pragma once

#include "device.hpp"

namespace rf::gfx::dx12 {
class AdapterEnumeration {
public:
    explicit AdapterEnumeration(IDXGIFactory4& factory):factory_(factory) {
        factory_.QueryInterface(IID_PPV_ARGS(preferred_.GetAddressOf()));
    }

    HRESULT next(UINT index,ComPtr<IDXGIAdapter1>& adapter) {
        if (preferred_) {
            const auto status=preferred_->EnumAdapterByGpuPreference(index,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                IID_PPV_ARGS(adapter.ReleaseAndGetAddressOf()));
            if (index!=0 || (status!=E_NOINTERFACE && status!=E_NOTIMPL && status!=DXGI_ERROR_UNSUPPORTED))
                return status;
            preferred_.Reset();
        }
        return factory_.EnumAdapters1(index,adapter.ReleaseAndGetAddressOf());
    }

private:
    IDXGIFactory4& factory_;
    ComPtr<IDXGIFactory6> preferred_;
};
}
