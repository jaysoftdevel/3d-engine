#include "dxr_city.hpp"
#include "dxr_layout.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace rf::gfx::dx12 {
namespace {
using Inputs=D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS;
using Prebuild=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO;
constexpr auto asState=D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE;

ComPtr<ID3D12Resource> storage(Device& gpu,UINT64 bytes,D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask=heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width=bytes;
    desc.Height=desc.DepthOrArraySize=desc.MipLevels=1;
    desc.SampleDesc.Count=1;
    desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> result;
    require(gpu.device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,state,nullptr,
        IID_PPV_ARGS(result.GetAddressOf())),"Allocate city DXR buffer");
    return result;
}

void barrier(ID3D12GraphicsCommandList4& list,ID3D12Resource* resource) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource=resource;
    list.ResourceBarrier(1,&b);
}

Prebuild sizes(ID3D12Device5& device,const Inputs& inputs) {
    Prebuild info{};
    device.GetRaytracingAccelerationStructurePrebuildInfo(&inputs,&info);
    constexpr UINT64 ceiling=256ull<<20;
    if (!info.ResultDataMaxSizeInBytes || info.ResultDataMaxSizeInBytes>ceiling ||
        info.ScratchDataSizeInBytes>ceiling)
        throw std::runtime_error("Invalid or oversized acceleration structure");
    return info;
}
}

void DxrCity::discard(Device& gpu) {
    if (city_ || cityView_) gpu.retire(std::move(city_),cityView_);
    if (surfaces_ || surfaceView_) gpu.retire(std::move(surfaces_),surfaceView_);
    if (cube_) gpu.retire(std::move(cube_));
    cityView_={};
    surfaceView_={};
    bytes_=0;
}

void DxrCity::replace(Device& gpu,std::span<const ReflectionBox> geometry) {
    discard(gpu);
    failed_=false;
    std::vector<ReflectionBox>().swap(source_);
    if (geometry.size()>ray_layout::limit) {
        std::fputs("DXR city exceeds the acceleration structure budget. Using probe lighting.\n",stderr);
        return;
    }
    if (!geometry.empty()) source_.assign(geometry.begin(),geometry.end());
}

void DxrCity::suspend(Device& gpu) {
    if (city_) discard(gpu);
}

bool DxrCity::ensure(Device& gpu) {
    if (city_) return true;
    if (source_.empty() || failed_) return false;
    try {
        build(gpu);
        return true;
    } catch (const std::exception& e) {
        discard(gpu);
        failed_=true;
        if (FAILED(gpu.device()->GetDeviceRemovedReason())) throw;
        std::fprintf(stderr,"City DXR disabled for this load. %s\n",e.what());
        return false;
    }
}

void DxrCity::build(Device& gpu) {
    ComPtr<ID3D12Device5> device;
    require(gpu.device()->QueryInterface(IID_PPV_ARGS(device.GetAddressOf())),"Query DXR device");
    const auto count=static_cast<UINT>(source_.size());
    const auto vertices=gpu.allocateUpload(sizeof(ray_layout::cube),16);
    const auto indices=gpu.allocateUpload(sizeof(ray_layout::triangles),16);
    std::memcpy(vertices.cpu,ray_layout::cube.data(),sizeof(ray_layout::cube));
    std::memcpy(indices.cpu,ray_layout::triangles.data(),sizeof(ray_layout::triangles));
    D3D12_RAYTRACING_GEOMETRY_DESC shape{};
    shape.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    shape.Flags=D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    shape.Triangles.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT;
    shape.Triangles.VertexCount=8;
    shape.Triangles.VertexBuffer={vertices.gpu,3u*sizeof(float)};
    shape.Triangles.IndexFormat=DXGI_FORMAT_R16_UINT;
    shape.Triangles.IndexCount=static_cast<UINT>(ray_layout::triangles.size());
    shape.Triangles.IndexBuffer=indices.gpu;
    Inputs bottom{};
    bottom.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    bottom.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
    bottom.NumDescs=1;
    bottom.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    bottom.pGeometryDescs=&shape;
    Inputs top{};
    top.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    top.Flags=bottom.Flags;
    top.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    top.NumDescs=count;
    const auto bs=sizes(*device.Get(),bottom),ts=sizes(*device.Get(),top);
    const UINT64 temporary=std::max<UINT64>({bs.ScratchDataSizeInBytes,ts.ScratchDataSizeInBytes,256u});
    bytes_=bs.ResultDataMaxSizeInBytes+ts.ResultDataMaxSizeInBytes+source_.size()*sizeof(ray_layout::Material);
    if (bytes_+temporary>(256ull<<20)) throw std::runtime_error("DXR city allocation limit");
    cube_=storage(gpu,bs.ResultDataMaxSizeInBytes,asState);
    city_=storage(gpu,ts.ResultDataMaxSizeInBytes,asState);
    auto scratch=storage(gpu,temporary,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const auto entries=gpu.allocateUpload(source_.size()*sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
        D3D12_RAYTRACING_INSTANCE_DESCS_BYTE_ALIGNMENT);
    top.InstanceDescs=entries.gpu;
    std::vector<ray_layout::Material> materials;
    materials.reserve(count);
    for (unsigned i=0;i<count;++i) {
        const auto& box=source_[i];
        D3D12_RAYTRACING_INSTANCE_DESC instance{};
        ray_layout::transform(instance.Transform,box);
        instance.InstanceID=i;
        instance.InstanceMask=ray_layout::mask(box);
        instance.Flags=D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
        instance.AccelerationStructure=cube_->GetGPUVirtualAddress();
        std::memcpy(entries.cpu+i*sizeof(instance),&instance,sizeof(instance));
        materials.push_back(ray_layout::surface(box));
    }
    cityView_=gpu.allocateSrv();
    surfaceView_=gpu.allocateSrv();
    surfaces_=gpu.uploadBuffer(std::as_bytes(std::span(materials)),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.ViewDimension=D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
    view.RaytracingAccelerationStructure.Location=city_->GetGPUVirtualAddress();
    gpu.device()->CreateShaderResourceView(nullptr,&view,cityView_.cpu);
    view={};
    view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
    view.Buffer.NumElements=count;
    view.Buffer.StructureByteStride=sizeof(ray_layout::Material);
    gpu.device()->CreateShaderResourceView(surfaces_.Get(),&view,surfaceView_.cpu);

    // All uploads occur inside an active output frame, so the upload pages
    // survive both builds. Reuse scratch only after the BLAS write completes.
    ComPtr<ID3D12GraphicsCommandList4> list;
    require(gpu.commands()->QueryInterface(IID_PPV_ARGS(list.GetAddressOf())),"Query DXR commands");
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC work{};
    work.ScratchAccelerationStructureData=scratch->GetGPUVirtualAddress();
    work.Inputs=bottom;
    work.DestAccelerationStructureData=cube_->GetGPUVirtualAddress();
    list->BuildRaytracingAccelerationStructure(&work,0,nullptr);
    barrier(*list.Get(),nullptr);
    work.Inputs=top;
    work.DestAccelerationStructureData=city_->GetGPUVirtualAddress();
    list->BuildRaytracingAccelerationStructure(&work,0,nullptr);
    barrier(*list.Get(),city_.Get());
    gpu.retire(std::move(scratch));
}
} // namespace rf::gfx::dx12
