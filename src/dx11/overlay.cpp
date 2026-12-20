#include "overlay.hpp"
#ifdef JSD_DX11_BYTECODE
#include "dx11_shaders.hpp"
#else
#include "shader_source.hpp"

#include <d3dcompiler.h>
#include <bit>
#include <cstring>
#include <mutex>
#include <unordered_map>
#endif
#include <stdexcept>

namespace rf::gfx::dx11 {

std::span<const unsigned char> shaderCode(const char* entry,const char* profile) {
#ifdef JSD_DX11_BYTECODE
    const auto result=cooked::lookup(entry,profile);
    if (result.empty()) throw std::runtime_error("Missing precompiled Direct3D 11 shader");
    return result;
#else
    const auto bytes=[](ID3DBlob* blob) {
        return std::span<const unsigned char>(static_cast<const unsigned char*>(blob->GetBufferPointer()),blob->GetBufferSize());
    };
    struct SystemCompiler {
        HMODULE module=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        ~SystemCompiler() { if (module) FreeLibrary(module); }
    };
    static const SystemCompiler compiler;
    if (!compiler.module) throw std::runtime_error("Windows system d3dcompiler_47.dll is unavailable");
    static const auto buildShader=std::bit_cast<decltype(&D3DCompile)>(GetProcAddress(compiler.module,"D3DCompile"));
    if (!buildShader) throw std::runtime_error("The Windows Shader Model 5 compiler is unavailable");
    // Shell, preview and game instances share compiled bytecode within the process.
    static std::mutex mutex;
    static std::unordered_map<std::string,ComPtr<ID3DBlob>> cache;
    const auto key=std::string(entry)+"/"+profile;
    const std::lock_guard lock(mutex);
    if (const auto found=cache.find(key);found!=cache.end()) return bytes(found->second.Get());
    ComPtr<ID3DBlob> code,errors;
    const auto hr=buildShader(shaderSource,sizeof(shaderSource)-1u,"JSD Direct3D 11",nullptr,nullptr,entry,profile,
        D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.GetAddressOf(),errors.GetAddressOf());
    if (FAILED(hr)) {
        auto error=std::string("Direct3D 11 shader ")+entry+" failed to compile";
        if (errors) error+="\n"+std::string(static_cast<const char*>(errors->GetBufferPointer()),errors->GetBufferSize());
        throw std::runtime_error(error);
    }
    cache.emplace(key,code);
    return bytes(code.Get());
#endif
}

void OverlayBitmap::update(int width,int height,DXGI_FORMAT format,std::span<const unsigned char> pixels) {
    const unsigned channels=format==DXGI_FORMAT_R8_UNORM?1u:4u;
    if (width<=0 || height<=0 || std::size_t(width)*std::size_t(height)*channels!=pixels.size())
        throw std::invalid_argument("Invalid Direct3D 11 overlay image");
    const auto pitch=UINT(width)*channels;
    if (width==width_ && height==height_ && format==format_ && texture_) {
        gpu_.context().UpdateSubresource(texture_.Get(),0,nullptr,pixels.data(),pitch,0);
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=UINT(width);
    desc.Height=UINT(height);
    desc.MipLevels=desc.ArraySize=1;
    desc.Format=format;
    desc.SampleDesc.Count=1;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{pixels.data(),pitch,0};
    require(gpu_.gpu().CreateTexture2D(&desc,&data,texture_.ReleaseAndGetAddressOf()),"Create overlay image");
    require(gpu_.gpu().CreateShaderResourceView(texture_.Get(),nullptr,view_.ReleaseAndGetAddressOf()),"Create overlay image view");
    width_=width;
    height_=height;
    format_=format;
}

Overlay::Overlay(Device& gpu):gpu_(gpu) {
    const auto vs=shaderCode("overlayVs","vs_5_0"),ps=shaderCode("overlayPs","ps_5_0");
    auto& device=gpu_.gpu();
    require(device.CreateVertexShader(vs.data(),vs.size(),nullptr,vs_.GetAddressOf()),
        "Create overlay vertex shader");
    require(device.CreatePixelShader(ps.data(),ps.size(),nullptr,ps_.GetAddressOf()),
        "Create overlay pixel shader");
    const D3D11_INPUT_ELEMENT_DESC layout[]{
        {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,16,D3D11_INPUT_PER_VERTEX_DATA,0}
    };
    static_assert(sizeof(OverlayVertex)==32u);
    require(device.CreateInputLayout(layout,UINT(std::size(layout)),vs.data(),
        vs.size(),layout_.GetAddressOf()),"Create overlay vertex layout");
    constants_=gpu_.buffer(16,D3D11_BIND_CONSTANT_BUFFER,D3D11_USAGE_DEFAULT);
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
    sampler.MaxLOD=D3D11_FLOAT32_MAX;
    require(device.CreateSamplerState(&sampler,sampler_.GetAddressOf()),"Create overlay sampler");
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode=D3D11_FILL_SOLID;
    raster.CullMode=D3D11_CULL_NONE;
    raster.DepthClipEnable=TRUE;
    require(device.CreateRasterizerState(&raster,raster_.GetAddressOf()),"Create overlay raster state");
    D3D11_BLEND_DESC blend{};
    auto& target=blend.RenderTarget[0];
    target.BlendEnable=TRUE;
    target.SrcBlend=D3D11_BLEND_SRC_ALPHA;
    target.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOp=D3D11_BLEND_OP_ADD;
    target.SrcBlendAlpha=D3D11_BLEND_ONE;
    target.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
    target.BlendOpAlpha=D3D11_BLEND_OP_ADD;
    target.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    require(device.CreateBlendState(&blend,blend_.GetAddressOf()),"Create overlay blend state");
}

void Overlay::begin(float width,float height,bool shell) {
    auto& context=gpu_.context();
    const float options[]{width,height,shell?1.f:0.f,0.f};
    context.UpdateSubresource(constants_.Get(),0,nullptr,options,0,0);
    auto* target=gpu_.outputView();
    context.OMSetRenderTargets(1,&target,nullptr);
    context.OMSetDepthStencilState(nullptr,0);
    context.OMSetBlendState(blend_.Get(),nullptr,~0u);
    context.RSSetState(raster_.Get());
    const auto [pixelWidth,pixelHeight]=gpu_.outputSize();
    const D3D11_VIEWPORT viewport{0,0,float(pixelWidth),float(pixelHeight),0,1};
    context.RSSetViewports(1,&viewport);
    context.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context.IASetInputLayout(layout_.Get());
    context.VSSetShader(vs_.Get(),nullptr,0);
    context.PSSetShader(ps_.Get(),nullptr,0);
    context.VSSetConstantBuffers(4,1,constants_.GetAddressOf());
    context.PSSetConstantBuffers(4,1,constants_.GetAddressOf());
    context.PSSetSamplers(1,1,sampler_.GetAddressOf());
}

ID3D11Buffer* Overlay::uploadVertices(std::span<const OverlayVertex> vertices) {
    if (vertices.empty()) return nullptr;
    if (vertices.size_bytes()>64u*1024u*1024u) throw std::length_error("Direct3D 11 overlay is too large");
    if (capacity_<vertices.size_bytes()) {
        capacity_=std::max(capacity_*2u,vertices.size_bytes());
        buffer_=gpu_.buffer(UINT(capacity_),D3D11_BIND_VERTEX_BUFFER,D3D11_USAGE_DYNAMIC);
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    auto& context=gpu_.context();
    require(context.Map(buffer_.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Map overlay vertices");
    std::memcpy(mapped.pData,vertices.data(),vertices.size_bytes());
    context.Unmap(buffer_.Get(),0);
    return buffer_.Get();
}

void Overlay::vertices(ID3D11Buffer* buffer,unsigned first,unsigned count,ID3D11ShaderResourceView* image,
                       ID3D11ShaderResourceView* film) {
    if (!count) return;
    auto& context=gpu_.context();
    constexpr UINT stride=sizeof(OverlayVertex),offset=0;
    context.IASetVertexBuffers(0,1,&buffer,&stride,&offset);
    ID3D11ShaderResourceView* textures[]{image,film};
    context.PSSetShaderResources(5,2,textures);
    context.Draw(count,first);
    ID3D11ShaderResourceView* empty[2]{};
    context.PSSetShaderResources(5,2,empty);
}
}
