#pragma once

#include "device.hpp"
#include <span>

namespace rf::gfx::dx11 {
std::span<const unsigned char> shaderCode(const char* entry,const char* profile);

struct OverlayVertex { float x,y,u,v; Color tint; };

class OverlayBitmap {
public:
    explicit OverlayBitmap(Device& gpu):gpu_(gpu) {}
    void update(int width,int height,DXGI_FORMAT format,std::span<const unsigned char> pixels);
    ID3D11ShaderResourceView* descriptor() const { return view_.Get(); }

private:
    Device& gpu_;
    ComPtr<ID3D11Texture2D> texture_;
    ComPtr<ID3D11ShaderResourceView> view_;
    int width_{},height_{};
    DXGI_FORMAT format_{};
};

class Overlay {
public:
    explicit Overlay(Device&);
    void begin(float logicalWidth,float logicalHeight,bool shell);
    ID3D11Buffer* uploadVertices(std::span<const OverlayVertex>);
    void vertices(ID3D11Buffer*,unsigned first,unsigned count,ID3D11ShaderResourceView* image=nullptr,
                  ID3D11ShaderResourceView* film=nullptr);

private:
    Device& gpu_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11Buffer> constants_,buffer_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11BlendState> blend_;
    ComPtr<ID3D11RasterizerState> raster_;
    std::size_t capacity_{};
};
}
