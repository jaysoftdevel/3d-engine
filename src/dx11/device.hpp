#pragma once

#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <frontier/platform.hpp>
#include <frontier/renderer.hpp>

namespace rf::gfx::dx11 {
using Microsoft::WRL::ComPtr;
inline constexpr DXGI_FORMAT outputFormat=DXGI_FORMAT_R8G8B8A8_UNORM;
void require(HRESULT result,const char* operation);
std::vector<GraphicsAdapter> adapters(const GraphicsAdapter* active);

class Device {
public:
    Device(HWND window,int width,int height,bool headless);
    ID3D11Device& gpu() const { return *device_.Get(); }
    ID3D11DeviceContext& context() const { return *context_.Get(); }
    const GraphicsAdapter& adapterInfo() const { return info_; }
    ID3D11RenderTargetView* outputView() const { return target_.Get(); }
    std::pair<int,int> outputSize() const { return {width_,height_}; }
    void beginOutput(int width,int height);
    void present(bool vsync);
    FramePixels capture();
    void wait();
    void check();
    void memoryStatistics(Statistics&) const;
    ComPtr<ID3D11Buffer> buffer(unsigned bytes,unsigned binding,D3D11_USAGE usage,const void* initial=nullptr) const;

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<IDXGIAdapter3> memory_;
    ComPtr<ID3D11Texture2D> output_;
    ComPtr<ID3D11RenderTargetView> target_;
    GraphicsAdapter info_;
    int width_{},height_{};
    bool tearing_{};
};
}
