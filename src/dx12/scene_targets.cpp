#include "scene_state.hpp"

#include <algorithm>

namespace rf::gfx::dx12 {

ComPtr<ID3D12DescriptorHeap> viewHeap(Device& gpu,D3D12_DESCRIPTOR_HEAP_TYPE type) {
    const D3D12_DESCRIPTOR_HEAP_DESC desc{type,1,D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
    ComPtr<ID3D12DescriptorHeap> heap;
    require(gpu.device()->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&heap)),"Create scene view heap");
    return heap;
}
ComPtr<ID3D12Resource> target(Device& gpu,unsigned width,unsigned height,DXGI_FORMAT resourceFormat,
    DXGI_FORMAT clearFormat,D3D12_RESOURCE_FLAGS flags,D3D12_RESOURCE_STATES state,std::array<float,4> value) {
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT,D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
        D3D12_MEMORY_POOL_UNKNOWN,1,1};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width=width;
    desc.Height=height;
    desc.DepthOrArraySize=desc.MipLevels=1;
    desc.Format=resourceFormat;
    desc.SampleDesc.Count=1;
    desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags=flags;
    D3D12_CLEAR_VALUE clear{};
    clear.Format=clearFormat;
    if ((flags&D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)!=0) clear.DepthStencil.Depth=value[0];
    else std::copy(value.begin(),value.end(),clear.Color);
    ComPtr<ID3D12Resource> resource;
    require(gpu.device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,&clear,
        IID_PPV_ARGS(&resource)),"Create scene texture");
    return resource;
}

namespace {
void shaderView(Device& gpu,ID3D12Resource* resource,Descriptor handle,DXGI_FORMAT format) {
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format=format;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels=1;
    gpu.device()->CreateShaderResourceView(resource,&view,handle.cpu);
}
void depthView(Device& gpu,ID3D12Resource* resource,D3D12_CPU_DESCRIPTOR_HANDLE handle,bool readOnly=false) {
    D3D12_DEPTH_STENCIL_VIEW_DESC view{};
    view.Format=depthFormat;
    view.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
    if (readOnly) view.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;
    gpu.device()->CreateDepthStencilView(resource,&view,handle);
}
}

void SceneTargets::ensure(Device& gpu,unsigned w,unsigned h) {
    if (width==w && height==h) return;
    if (!rtv) rtv=viewHeap(gpu,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (!dsv) dsv=viewHeap(gpu,D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    if (!readDsv) readDsv=viewHeap(gpu,D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    auto newHdr=target(gpu,w,h,hdrFormat,hdrFormat,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,{0,0,0,1});
    auto newDepth=target(gpu,w,h,DXGI_FORMAT_R32_TYPELESS,depthFormat,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
        D3D12_RESOURCE_STATE_DEPTH_WRITE,{0,0,0,0});
    const auto newSrv=gpu.allocateSrv();
    const auto newDepthSrv=gpu.allocateSrv();
    if (hdr) gpu.retire(std::move(hdr),srv);
    if (depth) gpu.retire(std::move(depth),depthSrv);
    hdr=std::move(newHdr);
    depth=std::move(newDepth);
    srv=newSrv;
    depthSrv=newDepthSrv;
    width=w;
    height=h;
    gpu.device()->CreateRenderTargetView(hdr.Get(),nullptr,colorView());
    depthView(gpu,depth.Get(),depthViewHandle());
    depthView(gpu,depth.Get(),depthReadViewHandle(),true);
    shaderView(gpu,hdr.Get(),srv,hdrFormat);
    shaderView(gpu,depth.Get(),depthSrv,DXGI_FORMAT_R32_FLOAT);
}

void SceneTargets::release(Device& gpu) {
    if (hdr) gpu.retire(std::move(hdr),srv);
    if (depth) gpu.retire(std::move(depth),depthSrv);
}

void SunTarget::ensure(Device& gpu,unsigned size) {
    if (edge==size) return;
    if (!dsv) dsv=viewHeap(gpu,D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    auto newDepth=target(gpu,size,size,DXGI_FORMAT_R32_TYPELESS,depthFormat,
        D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,{1,0,0,0});
    const auto newSrv=gpu.allocateSrv();
    if (depth) gpu.retire(std::move(depth),srv);
    depth=std::move(newDepth);
    srv=newSrv;
    edge=size;
    depthView(gpu,depth.Get(),view());
    shaderView(gpu,depth.Get(),srv,DXGI_FORMAT_R32_FLOAT);
}

void SunTarget::release(Device& gpu) {
    if (depth) gpu.retire(std::move(depth),srv);
    edge=0;
    srv={};
}

void FroxelTarget::ensure(Device& gpu,unsigned w,unsigned h,unsigned depth) {
    if (volume && width==w && height==h && slices==depth) return;
    const auto device=gpu.device();
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT,D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
        D3D12_MEMORY_POOL_UNKNOWN,1,1};
    D3D12_RESOURCE_DESC description{};
    description.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    description.Width=w;
    description.Height=h;
    description.DepthOrArraySize=static_cast<UINT16>(depth);
    description.MipLevels=1;
    description.Format=hdrFormat;
    description.SampleDesc.Count=1;
    description.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> next;
    require(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&description,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&next)),"Create integrated fog volume");
    const auto nextSrv=gpu.allocateSrv();
    Descriptor nextUav;
    try {
        nextUav=gpu.allocateSrv();
    } catch (...) {
        gpu.retire({},nextSrv);
        throw;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC reading{};
    reading.Format=hdrFormat;
    reading.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE3D;
    reading.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    reading.Texture3D.MipLevels=1;
    device->CreateShaderResourceView(next.Get(),&reading,nextSrv.cpu);
    D3D12_UNORDERED_ACCESS_VIEW_DESC writing{};
    writing.Format=hdrFormat;
    writing.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE3D;
    writing.Texture3D.WSize=depth;
    device->CreateUnorderedAccessView(next.Get(),nullptr,&writing,nextUav.cpu);
    release(gpu);
    volume=std::move(next);
    srv=nextSrv;
    uav=nextUav;
    width=w;
    height=h;
    slices=depth;
}

void FroxelTarget::release(Device& gpu) {
    if (!volume) return;
    gpu.retire({},uav);
    gpu.retire(std::move(volume),srv);
    srv=uav={};
}

void ColorTarget::ensure(Device& gpu,unsigned w,unsigned h,DXGI_FORMAT format,bool writable) {
    if (width==w && height==h && bool(uav)==writable) return;
    if (!rtv) rtv=viewHeap(gpu,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    auto flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (writable) flags|=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    auto next=target(gpu,w,h,format,format,flags,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,{0,0,0,0});
    const auto newSrv=gpu.allocateSrv();
    Descriptor newUav{};
    if (writable) {
        try {
            newUav=gpu.allocateSrv();
        } catch (...) {
            gpu.retire({},newSrv);
            throw;
        }
        gpu.device()->CreateUnorderedAccessView(next.Get(),nullptr,nullptr,newUav.cpu);
    }
    release(gpu);
    color=std::move(next);
    srv=newSrv;
    uav=newUav;
    width=w;
    height=h;
    gpu.device()->CreateRenderTargetView(color.Get(),nullptr,view());
    shaderView(gpu,color.Get(),srv,format);
}

void ColorTarget::release(Device& gpu) {
    if (uav) gpu.retire({},uav);
    uav={};
    if (color) gpu.retire(std::move(color),srv);
    width=height=0;
    srv={};
}

} // namespace rf::gfx::dx12
