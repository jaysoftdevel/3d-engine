#pragma once

#include "device.hpp"
#include <array>

namespace rf::gfx::dx12 {

struct OverlayVertex {
    float x{},y{},u=-1.f,v=-1.f;
    Color color;
};

struct OverlayImage {
    std::array<float,4> rectangle;
    ImageRegion region;
    Color tint;
};

// Draws display-space UI onto the current output without clearing or presenting it.
class Overlay {
public:
    explicit Overlay(Device&);
    ~Overlay();
    Overlay(const Overlay&)=delete;
    Overlay& operator=(const Overlay&)=delete;
    void begin(float logicalWidth,float logicalHeight,bool shell=false);
    D3D12_VERTEX_BUFFER_VIEW uploadVertices(std::span<const OverlayVertex>);
    void vertices(const D3D12_VERTEX_BUFFER_VIEW&,unsigned first,unsigned count,
                  Descriptor source={},Descriptor splash={});
    void images(std::span<const OverlayImage>,Descriptor);

private:
    ID3D12GraphicsCommandList* bind(ID3D12PipelineState*,Descriptor source,Descriptor splash);
    Device& gpu_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> vertexPipeline_,imagePipeline_;
    Descriptor empty_;
    float logicalWidth_=1280.f,logicalHeight_=720.f;
    bool shell_{};
};

class OverlayBitmap {
public:
    explicit OverlayBitmap(Device& gpu):gpu_(gpu) {}
    ~OverlayBitmap();
    OverlayBitmap(const OverlayBitmap&)=delete;
    OverlayBitmap& operator=(const OverlayBitmap&)=delete;
    void update(int width,int height,DXGI_FORMAT,std::span<const unsigned char> pixels);
    Descriptor descriptor() const { return view_; }

private:
    Device& gpu_;
    ComPtr<ID3D12Resource> texture_;
    Descriptor view_;
    int width_{},height_{};
    DXGI_FORMAT format_=DXGI_FORMAT_UNKNOWN;
};

} // namespace rf::gfx::dx12
