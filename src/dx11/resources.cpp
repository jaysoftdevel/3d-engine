#include "renderer_internal.hpp"
#include "../stream_request_order.hpp"
#include "../texture_blocks.hpp"
#include "../texture_filter.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <tuple>

namespace rf::gfx {
namespace {
constexpr std::size_t MiB=1024u*1024u;

void validate(std::span<const Vertex> vertices,std::span<const unsigned> indices) {
    if (vertices.empty() || vertices.size()>3000000u || indices.size()>3000000u ||
        (indices.empty()?vertices.size():indices.size())%3u ||
        std::ranges::any_of(indices,[&](unsigned index) { return index>=vertices.size(); }))
        throw std::invalid_argument("Invalid Direct3D 11 triangle geometry");
}

dx11::Mesh meshInfo(std::span<const Vertex> vertices,std::span<const unsigned> indices) {
    validate(vertices,indices);
    V3 low=vertices.front().p,high=low;
    for (const auto& vertex:vertices) {
        const auto p=vertex.p;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
            throw std::invalid_argument("Nonfinite Direct3D 11 mesh position");
        low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
        high={std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
    }
    dx11::Mesh mesh;
    mesh.center=(low+high)*.5f;
    mesh.half=(high-low)*.5f;
    mesh.count=unsigned(indices.empty()?vertices.size():indices.size());
    mesh.bytes=vertices.size_bytes()+indices.size_bytes();
    return mesh;
}

void observeMesh(SceneObserver* observer,MeshId id,std::span<const Vertex> vertices,std::span<const unsigned> indices) {
    if (!observer) return;
    if (indices.empty()) observer->meshCreated(id,vertices);
    else {
        std::vector<Vertex> expanded;
        expanded.reserve(indices.size());
        for (auto index:indices) expanded.push_back(vertices[index]);
        observer->meshCreated(id,expanded);
    }
}

PreparedMipChain buildMips(int width,int height,std::span<const unsigned char> rgba,bool srgb) {
    if (width<=0 || height<=0 || width>4096 || height>4096 ||
        rgba.size()!=std::size_t(width)*std::size_t(height)*4u)
        throw std::invalid_argument("Invalid Direct3D 11 texture");
    PreparedMipChain mips;
    mips.emplace_back(rgba.begin(),rgba.end());
    while (width>1 || height>1) {
        const int nextW=std::max(1,width/2),nextH=std::max(1,height/2);
        mips.push_back(detail::resizeRgba(mips.back(),width,height,nextW,nextH,srgb));
        width=nextW;
        height=nextH;
    }
    return mips;
}

int mipForEdge(const dx11::Texture& map,int edge) {
    int level=0;
    for (int w=map.width,h=map.height;std::max(w,h)>edge;++level) {
        w=std::max(1,w/2);
        h=std::max(1,h/2);
    }
    return level;
}

bool compressed(DXGI_FORMAT format) {
    return format==DXGI_FORMAT_BC1_UNORM || format==DXGI_FORMAT_BC1_UNORM_SRGB ||
        format==DXGI_FORMAT_BC5_UNORM || format==DXGI_FORMAT_BC7_UNORM || format==DXGI_FORMAT_BC7_UNORM_SRGB;
}
int blockBytes(DXGI_FORMAT format) {
    return format==DXGI_FORMAT_BC1_UNORM || format==DXGI_FORMAT_BC1_UNORM_SRGB?8:16;
}

DXGI_FORMAT textureFormat(bool srgb,TextureBlocks blocks) {
    switch (blocks) {
    case TextureBlocks::BC1: return srgb?DXGI_FORMAT_BC1_UNORM_SRGB:DXGI_FORMAT_BC1_UNORM;
    case TextureBlocks::BC5Normal: return DXGI_FORMAT_BC5_UNORM;
    case TextureBlocks::BC7: return srgb?DXGI_FORMAT_BC7_UNORM_SRGB:DXGI_FORMAT_BC7_UNORM;
    default: return srgb?DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:dx11::outputFormat;
    }
}

void writeMesh(dx11::Device& gpu,dx11::Mesh& mesh,std::span<const Vertex> vertices,std::span<const unsigned> indices) {
    mesh.vertices=gpu.buffer(UINT(vertices.size_bytes()),D3D11_BIND_VERTEX_BUFFER,D3D11_USAGE_IMMUTABLE,vertices.data());
    if (!indices.empty())
        mesh.indices=gpu.buffer(UINT(indices.size_bytes()),D3D11_BIND_INDEX_BUFFER,D3D11_USAGE_IMMUTABLE,indices.data());
}

int textureTarget(const GraphicsSettings& settings,const dx11::Texture& map,int edge) {
    return std::min(map.coarse,mipForEdge(map,std::min(textureEdgeLimit(settings.textureQuality),std::max(32,edge))));
}

std::size_t textureBytes(const dx11::Texture& map,int firstMip) {
    std::size_t bytes=0;
    for (std::size_t i=std::size_t(firstMip);i<map.mips.size();++i) bytes+=map.source(i).size();
    return bytes;
}
}

void Renderer::Impl::upload(unsigned id,dx11::Mesh& mesh) {
    if (mesh.vertices) return;
    const auto data=meshArchive.read(mesh.backing,mesh.source,mesh.sourceIndices);
    writeMesh(gpu,mesh,data.vertices,data.indices);
    residentMeshes.insert(id);
    stagedMeshBytes+=mesh.bytes;
}

MeshId Renderer::createMesh(std::span<const Vertex> vertices) {
    auto mesh=meshInfo(vertices,{});
    const auto indexed=indexTriangleSoup(vertices);
    if (indexed.vertices.size()*sizeof(Vertex)+indexed.indices.size()*sizeof(unsigned)<vertices.size_bytes())
        writeMesh(impl->gpu,mesh,indexed.vertices,indexed.indices);
    else writeMesh(impl->gpu,mesh,vertices,{});
    const MeshId id{impl->nextMesh++};
    impl->meshes.emplace(id.value,std::move(mesh));
    observeMesh(impl->observer,id,vertices,{});
    return id;
}
MeshId Renderer::createIndexedMesh(std::span<const Vertex> vertices,std::span<const unsigned> indices) {
    if (indices.empty()) throw std::invalid_argument("Triangle indices required");
    auto mesh=meshInfo(vertices,indices);
    writeMesh(impl->gpu,mesh,vertices,indices);
    const MeshId id{impl->nextMesh++};
    impl->meshes.emplace(id.value,std::move(mesh));
    observeMesh(impl->observer,id,vertices,indices);
    return id;
}
MeshStagingScope Renderer::tryBackgroundMeshStaging() {
    return impl->meshArchive.tryBackground();
}
MeshId Renderer::stageMesh(std::vector<Vertex> vertices) { return stageIndexedMesh(std::move(vertices),{}); }
MeshId Renderer::stageIndexedMesh(std::vector<Vertex> vertices,std::vector<unsigned> indices) {
    auto mesh=meshInfo(vertices,indices);
    if (mesh.bytes>3u*MiB) throw std::invalid_argument("Divide staged meshes into batches of at most 3 MiB");
    const MeshId id{impl->nextMesh++};
    observeMesh(impl->observer,id,vertices,indices);
    mesh.backing=impl->meshArchive.stage(vertices,indices);
    mesh.source=std::move(vertices);
    mesh.sourceIndices=std::move(indices);
    impl->meshes.emplace(id.value,std::move(mesh));
    return id;
}
bool Renderer::requestMesh(MeshId id,float distance) {
    auto& i=*impl;
    const auto found=i.meshes.find(id.value);
    if (found==i.meshes.end()) return false;
    if (!std::isfinite(distance) || distance<0.f) throw std::invalid_argument("Invalid Direct3D 11 mesh distance");
    auto& mesh=found->second;
    mesh.lastUse=i.streamFrame;
    if (mesh.vertices) return true;
    mesh.demand.request(i.meshRequests,id.value,distance);
    return false;
}
bool Renderer::meshResident(MeshId id) const {
    const auto found=impl->meshes.find(id.value);
    return found!=impl->meshes.end() && bool(found->second.vertices);
}
ResourceFootprint Renderer::meshFootprint(MeshId id) const {
    const auto found=impl->meshes.find(id.value);
    if (found==impl->meshes.end()) return {};
    const auto& mesh=found->second;
    return {mesh.vertices?mesh.bytes:0u,mesh.bytes};
}
void Renderer::preloadMeshes(std::span<const MeshId> meshes) {
    if (impl->observer && impl->observer->recordOnly) return;
    for (const auto id:meshes) {
        auto& mesh=impl->meshes.at(id.value);
        impl->upload(id.value,mesh);
        mesh.lastUse=impl->streamFrame;
    }
}
void Renderer::updateMesh(MeshId id,std::span<const Vertex> vertices) {
    auto updated=meshInfo(vertices,{});
    auto& mesh=impl->meshes.at(id.value);
    updated.dynamicCapacity=std::max(mesh.dynamicCapacity,vertices.size_bytes());
    if (mesh.dynamicCapacity<vertices.size_bytes())
        updated.vertices=impl->gpu.buffer(UINT(updated.dynamicCapacity),D3D11_BIND_VERTEX_BUFFER,D3D11_USAGE_DYNAMIC);
    else updated.vertices=mesh.vertices;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    auto& context=impl->gpu.context();
    dx11::require(context.Map(updated.vertices.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&mapped),"Map changing Direct3D 11 mesh");
    std::memcpy(mapped.pData,vertices.data(),vertices.size_bytes());
    context.Unmap(updated.vertices.Get(),0);
    if (impl->residentMeshes.erase(id.value)) impl->stagedMeshBytes-=mesh.bytes;
    mesh=std::move(updated);
    observeMesh(impl->observer,id,vertices,{});
}
void Renderer::destroyMesh(MeshId id) {
    const auto found=impl->meshes.find(id.value);
    if (found==impl->meshes.end()) return;
    if (impl->residentMeshes.erase(id.value)) impl->stagedMeshBytes-=found->second.bytes;
    impl->meshes.erase(found);
}
MeshId Renderer::createLodMesh(std::span<const Vertex> vertices,float) { return createMesh(vertices); }

void Renderer::Impl::upload(dx11::Texture& map,int firstMip) {
    const bool bc=compressed(map.format);
    const auto w=std::max(1,map.width>>firstMip),h=std::max(1,map.height>>firstMip);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width=UINT(w);
    desc.Height=UINT(h);
    desc.MipLevels=UINT(map.mips.size()-std::size_t(firstMip));
    desc.ArraySize=1u;
    desc.Format=bc?map.format:DXGI_FORMAT_R8G8B8A8_TYPELESS;
    desc.SampleDesc.Count=1u;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags=map.atlas?0u:UINT(D3D11_RESOURCE_MISC_RESOURCE_CLAMP);
    std::array<D3D11_SUBRESOURCE_DATA,16> initial{};
    for (unsigned level=0;level<desc.MipLevels;++level) {
        const int pitchWidth=std::max(1,w>>level);
        const auto pitch=UINT(bc?(pitchWidth+3)/4*blockBytes(map.format):pitchWidth*4);
        initial[level]={map.source(std::size_t(firstMip)+level).data(),pitch,0};
    }
    dx11::ComPtr<ID3D11Texture2D> texture;
    dx11::require(gpu.gpu().CreateTexture2D(&desc,initial.data(),texture.GetAddressOf()),"Upload Direct3D 11 mip chain");
    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
    viewDesc.Format=map.format;
    viewDesc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
    viewDesc.Texture2D.MipLevels=desc.MipLevels;
    dx11::ComPtr<ID3D11ShaderResourceView> view,uiView;
    dx11::require(gpu.gpu().CreateShaderResourceView(texture.Get(),&viewDesc,view.GetAddressOf()),"Create Direct3D 11 texture view");
    if (map.format==DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) {
        viewDesc.Format=dx11::outputFormat;
        dx11::require(gpu.gpu().CreateShaderResourceView(texture.Get(),&viewDesc,uiView.GetAddressOf()),"Create Direct3D 11 image view");
    }
    map.data=std::move(texture);
    map.view=std::move(view);
    map.uiView=std::move(uiView);
    map.resident=firstMip;
    map.bytes=textureBytes(map,firstMip);
}

TextureId Renderer::Impl::addTexture(dx11::ComPtr<ID3D11Texture2D> data,int width,int height,DXGI_FORMAT format) {
    dx11::Texture map;
    map.width=width;
    map.height=height;
    map.data=std::move(data);
    map.bytes=std::size_t(width)*std::size_t(height)*4u;
    map.format=format;
    dx11::require(gpu.gpu().CreateShaderResourceView(map.data.Get(),nullptr,map.view.GetAddressOf()),"Create rendered image view");
    const TextureId id{nextTexture++};
    textures.emplace(id.value,std::move(map));
    return id;
}

TextureId Renderer::createTexture(int width,int height,std::span<const unsigned char> rgba,bool srgb) {
    dx11::Texture map;
    map.width=width;
    map.height=height;
    map.format=textureFormat(srgb,TextureBlocks::None);
    map.mips=buildMips(width,height,rgba,srgb);
    impl->upload(map,0);
    map.mips.clear();
    const TextureId id{impl->nextTexture++};
    if (impl->observer) impl->observer->textureCreated(id,width,height,rgba,srgb);
    impl->textures.emplace(id.value,std::move(map));
    return id;
}
TextureId Renderer::createUiAtlas(int width,int height) {
    if (width<=0 || height<=0 || width>8192 || height>8192) throw std::invalid_argument("Invalid Direct3D 11 atlas size");
    dx11::Texture map;
    map.width=width;
    map.height=height;
    map.atlas=true;
    map.mips.emplace_back(std::size_t(width)*std::size_t(height)*4u,0);
    impl->upload(map,0);
    map.mips.clear();
    const TextureId id{impl->nextTexture++};
    impl->textures.emplace(id.value,std::move(map));
    return id;
}
void Renderer::uploadUiRegion(TextureId id,int x,int y,int width,int height,std::span<const unsigned char> rgba) {
    auto& map=impl->textures.at(id.value);
    if (!map.atlas || x<0 || y<0 || width<=0 || height<=0 || width>map.width-x || height>map.height-y ||
        rgba.size()!=std::size_t(width)*std::size_t(height)*4u)
        throw std::invalid_argument("Invalid Direct3D 11 atlas region");
    const D3D11_BOX box{UINT(x),UINT(y),0,UINT(x+width),UINT(y+height),1};
    impl->gpu.context().UpdateSubresource(map.data.Get(),0,&box,rgba.data(),UINT(width)*4u,0);
}
TextureId Renderer::stageTexture(int w,int h,std::span<const unsigned char> pixels,bool srgb,bool bc,int coarse) {
    return stageTexture(w,h,pixels,srgb,bc?TextureBlocks::BC1:TextureBlocks::None,coarse);
}
TextureId Renderer::stageTexture(int w,int h,std::span<const unsigned char> pixels,bool srgb,TextureBlocks bc,int coarse) {
    return stageTextureMips(w,h,buildMips(w,h,pixels,srgb),srgb,bc,coarse);
}
TextureId Renderer::stageTextureMips(int w,int h,PreparedMipChain raw,bool srgb,bool bc,int coarse,PreparedMipChain packed) {
    return stageTextureMips(w,h,std::move(raw),srgb,bc?TextureBlocks::BC1:TextureBlocks::None,coarse,std::move(packed));
}
TextureId Renderer::stageTextureMips(int w,int h,PreparedMipChain raw,bool srgb,TextureBlocks bc,int coarse,
                                    PreparedMipChain packed) {
    return consumeTextureMips(w,h,raw,srgb,bc,coarse,packed);
}
TextureId Renderer::consumeTextureMips(int w,int h,PreparedMipChain& raw,bool srgb,TextureBlocks bc,int coarse,
                                       PreparedMipChain& packed) {
    detail::validateTextureMipChain(w,h,raw,srgb,bc,coarse,packed);
    auto& i=*impl;
    bc=detail::compatibleTextureBlocks(bc,raw,packed);
    dx11::Texture map;
    map.width=w;
    map.height=h;
    map.coarse=mipForEdge(map,std::min(coarse,64));
    if (bc!=TextureBlocks::None) {
        const int topW=std::max(1,w>>map.coarse),topH=std::max(1,h>>map.coarse);
        if (topW%4 || topH%4 || !std::has_single_bit(unsigned(w)) || !std::has_single_bit(unsigned(h)))
            bc=TextureBlocks::None;
    }
    const TextureId id{i.nextTexture++};
    if (i.observer) {
        if (raw.empty()) {
            const auto pixels=detail::decompressPreparedBc7(w,h,packed.front());
            i.observer->textureCreated(id,w,h,pixels,srgb);
        } else i.observer->textureCreated(id,w,h,raw.front(),srgb);
    }
    if (bc==TextureBlocks::None) {
        if (raw.empty()) raw=detail::decompressPreparedBc7Mips(w,h,packed);
        map.mips=std::move(raw);
    } else if (!packed.empty()) map.mips=std::move(packed);
    else {
        map.mips.reserve(raw.size());
        for (const auto& mip:raw) {
            map.mips.push_back(compressTextureBlocks(bc,w,h,mip));
            w=std::max(1,w/2);
            h=std::max(1,h/2);
        }
    }
    const int cap=textureEdgeLimit(i.report.effective.textureQuality);
    const int first=textureTarget(i.report.effective,map,cap);
    map.backing.resize(std::size_t(first));
    for (int level=0;level<first;++level) {
        const auto index=static_cast<std::size_t>(level);
        i.mipCache.stage(map.backing[index],map.mips[index],std::max(map.width,map.height)>>level,cap);
    }
    map.format=textureFormat(srgb,bc);
    map.normalXY=bc==TextureBlocks::BC5Normal;
    i.upload(map,map.coarse);
    i.stagedTextureBytes+=map.bytes;
    i.textures.emplace(id.value,std::move(map));
    return id;
}
VirtualTextureId Renderer::stageVirtualTexture(int,std::array<PreparedMipChain,3>&&) { return {}; }
void Renderer::destroyVirtualTexture(VirtualTextureId) {}
void Renderer::prepareTexture(TextureId,int,float,TexturePriority) {
    // All staged levels already have the exact row layout consumed by CreateTexture2D.
}
void Renderer::requestTexture(TextureId id,int edge,float distance) {
    requestTexture(id,edge,distance,TexturePriority::Visible);
}
void Renderer::requestTexture(TextureId id,int edge,float distance,TexturePriority priority) {
    if (inspection_.stage<InspectionStage::Surface) return;
    const auto found=impl->textures.find(id.value);
    if (found==impl->textures.end() || found->second.mips.empty()) return;
    if (!std::isfinite(distance) || distance<0.f) throw std::invalid_argument("Invalid Direct3D 11 texture distance");
    auto& map=found->second;
    const int goal=textureTarget(impl->report.effective,map,edge);
    map.lastUse=impl->streamFrame;
    if (map.demand.request(impl->streamFrame,goal,map.resident,distance,priority))
        impl->textureRequests.push_back(id.value);
}
bool Renderer::textureMipReady(TextureId id,int edge) const {
    const auto found=impl->textures.find(id.value);
    if (found==impl->textures.end() || found->second.mips.empty()) return true;
    const auto& map=found->second;
    return map.resident<=textureTarget(impl->report.effective,map,edge);
}
ResourceFootprint Renderer::textureFootprint(TextureId id) const {
    const auto found=impl->textures.find(id.value);
    if (found==impl->textures.end()) return {};
    const auto& map=found->second;
    if (map.mips.empty()) return {map.bytes,map.bytes};
    const auto top=textureTarget(impl->report.effective,map,textureEdgeLimit(impl->report.effective.textureQuality));
    return {map.bytes,textureBytes(map,top)};
}
void Renderer::destroyTexture(TextureId id) {
    const auto it=impl->textures.find(id.value);
    if (it==impl->textures.end()) return;
    if (!it->second.mips.empty()) impl->stagedTextureBytes-=it->second.bytes;
    impl->textures.erase(it);
}
std::pair<int,int> Renderer::textureDimensions(TextureId id) const {
    const auto it=impl->textures.find(id.value);
    return it==impl->textures.end()?std::pair{0,0}:std::pair{it->second.width,it->second.height};
}
EnvironmentId Renderer::createEnvironment(int w,int h,std::span<const float> rgb) {
    return createEnvironment(w,h,rgb,48.f);
}
EnvironmentId Renderer::createEnvironment(int w,int h,std::span<const float> rgb,float) {
    if (w<=0 || h<=0 || rgb.size()!=std::size_t(w)*std::size_t(h)*3u)
        throw std::invalid_argument("Invalid environment image");
    return {impl->nextEnvironment++};
}
void Renderer::destroyEnvironment(EnvironmentId) {}

void Renderer::preloadSceneResources(bool paced) {
    if (!impl->observer || !impl->observer->recordOnly) impl->stream(true,paced);
}

void Renderer::Impl::stream(bool preload,bool paced) {
    const auto started=std::chrono::steady_clock::now();
    for (const auto& draw:draws) {
        if (const auto mesh=meshes.find(draw.mesh.value);mesh!=meshes.end())
            mesh->second.drawFrame=mesh->second.lastUse=streamFrame;
        if (environment.inspectionStage<InspectionStage::Surface) continue;
        const auto& m=draw.material;
        for (const auto id:{m.albedoTexture,m.normalTexture,m.ormTexture,m.emissiveTexture})
            if (const auto map=textures.find(id.value);map!=textures.end()) map->second.lastUse=streamFrame;
    }
    const std::size_t meshBudget=(preload?34u:6u)*MiB, mipBudget=(preload?22u:4u)*MiB;
    std::size_t meshUploads=0,mipUploads=0,prefetchUploads=0;
    std::erase_if(meshRequests,[&](unsigned id) { return !meshes.contains(id); });
    sortMeshRequests(meshRequests,meshRequestPriorities,[&](unsigned id) {
        return meshes.at(id).demand.distance;
    });
    meshArchive.prime(meshRequests,[&](unsigned id)->const auto& {
        return meshes.at(id).backing;
    });
    const auto meshDeadline=started+std::chrono::microseconds(2500);
    unsigned allocations=0;
    for (const auto id:meshRequests) {
        auto& mesh=meshes.at(id);
        mesh.demand={};
        if (mesh.vertices) continue;
        // Match DX12 and GL. A forecast may wait for archived bytes while
        // a submitted draw keeps its same-frame fallback.
        const bool waitForDecode=!preload && mesh.drawFrame!=streamFrame && !meshArchive.ready(mesh.backing);
        if (allocations>=(preload?256u:28u) || mesh.bytes>meshBudget-meshUploads || waitForDecode ||
            ((!preload || paced) && allocations>=2u && std::chrono::steady_clock::now()>=meshDeadline)) {
            ++stats.pendingStreamedMeshes;
            continue;
        }
        upload(id,mesh);
        ++allocations;
        meshUploads+=mesh.bytes;
    }
    meshRequests.clear();
    stats.meshStreamingCpuMilliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    const auto memory=std::size_t(gpu.adapterInfo().dedicatedBytes);
    const auto meshLimit=std::clamp(memory/4u,192u*MiB,480u*MiB);
    if (stagedMeshBytes>meshLimit) {
        // Visit only uploaded, evictable meshes. Keep a little headroom
        // after a cold sweep so each new sign need not trigger another.
        // Share one retirement allowance across both passes. Each
        // eviction releases up to two COM buffers on the immediate thread.
        unsigned retiredMeshes=0;
        const auto trim=[&](unsigned minAge,std::size_t target) {
            for (auto it=residentMeshes.begin();it!=residentMeshes.end() && stagedMeshBytes>target;) {
                if (!preload && (retiredMeshes>=48u ||
                    (retiredMeshes>=32u && std::chrono::steady_clock::now()>=meshDeadline))) break;
                auto& mesh=meshes.at(*it);
                if (streamFrame-mesh.lastUse<minAge) { ++it; continue; }
                mesh.vertices.Reset();
                mesh.indices.Reset();
                stagedMeshBytes-=mesh.bytes;
                it=residentMeshes.erase(it);
                ++retiredMeshes;
            }
        };
        trim(60u,meshLimit-meshLimit/8u);
        // Long preloads can otherwise pin many windows of scenery.
        // Keep this frame and the previous frame protected.
        if (stagedMeshBytes>meshLimit) trim(2u,meshLimit);
    }
    stats.streamMeshLimitBytes=meshLimit;
    stats.streamedMeshes=static_cast<unsigned>(residentMeshes.size());
    stats.streamedMeshBytes=stagedMeshBytes;
    stats.meshUploadBytes+=meshUploads;
    if (environment.inspectionStage<InspectionStage::Surface) {
        textureRequests.clear();
        ++streamFrame;
        return;
    }
    const auto cap=textureEdgeLimit(report.effective.textureQuality);
    const auto resident=[&](unsigned id) { return textures.at(id).resident; };
    const auto lookup=[&](unsigned id) {
        const auto found=textures.find(id);
        return found==textures.end()?nullptr:&found->second.demand;
    };
    const auto textureLimit=std::clamp(memory/7u,128u*MiB,384u*MiB);
    if (!preload && stagedTextureBytes<=textureLimit)
        detail::retainTextureForecasts(textureRequestQueues,textureRequests,streamFrame,lookup,resident);
    detail::orderTextureRequests(textureRequestQueues,textureRequests,streamFrame,lookup,resident);
    // Leave room for an animated loading shot even on cold texture caches.
    const auto warmDeadline=std::chrono::steady_clock::now()+detail::textureBurstCpuTime;
    bool visibleWaiting=false;
    for (unsigned lane=0;lane<textureRequestQueues.size();++lane) {
        if (preload && lane==1u) break;
        const bool visible=lane==0u;
        for (const auto& entry:textureRequestQueues[lane]) {
            if (mipUploads>=mipBudget ||
                ((!preload || paced) && mipUploads && std::chrono::steady_clock::now()>=warmDeadline)) break;
            auto& map=textures.at(entry.second);
            const auto target=std::max(map.demand.level,textureTarget(report.effective,map,cap));
            const auto wanted=detail::texturePromotionGoal(target,map.resident,textureTarget(report.effective,map,256),
                textureRequestQueues[lane].size(),map.demand.age(streamFrame),preload);
            const auto remaining=mipBudget-std::min(mipBudget,mipUploads);
            // DX11 uploads whole chains. Reserve the last quarter for predictions
            // when both lanes have work, except for a first oversized visible mip.
            const auto reserve=!preload && !textureRequestQueues[1].empty()?mipBudget/4u:0u;
            const auto forecastBudget=visibleWaiting?reserve:mipBudget;
            const auto spare=forecastBudget-std::min(forecastBudget,prefetchUploads);
            const auto slot=visible?remaining-std::min(remaining,reserve):std::min(remaining,spare);
            const auto preferred=preload?wanted:std::max(map.resident-2,wanted);
            int goal=preferred;
            while (goal<map.resident && textureBytes(map,goal)>slot) ++goal;
            // A visible final mip can exceed the ordinary budget on its own.
            if (goal==map.resident && visible && !mipUploads && preferred<map.resident) goal=map.resident-1;
            if (goal<map.resident) {
                const auto bytes=textureBytes(map,goal);
                const auto previous=map.resident;
                stagedTextureBytes-=map.bytes;
                upload(map,goal);
                map.promotedAt=map.lastUse=streamFrame;
                stagedTextureBytes+=map.bytes;
                if (!preload) {
                    map.reveal.promote(previous-goal);
                    gpu.context().SetResourceMinLOD(map.data.Get(),map.reveal.minLod());
                } else map.reveal={};
                mipUploads+=bytes;
                if (!visible) prefetchUploads+=bytes;
            }
            if (visible && map.resident>target) visibleWaiting=true;
        }
    }
    detail::countPendingTextures(textureRequestQueues,streamFrame,stats,
        [&](unsigned id)->auto& { return textures.at(id).demand; },resident);
    textureRequests.clear();
    unsigned retired=0;
    std::size_t totalBytes=0,compressedBytes=0;
    for (auto& [id,map]:textures) {
        if (map.mips.empty()) { totalBytes+=map.bytes; continue; }
        if (map.promotedAt!=streamFrame && map.reveal.advanceFrame(environment.deltaSeconds,preload))
            gpu.context().SetResourceMinLOD(map.data.Get(),map.reveal.minLod());
        // Lowering quality must also affect visible textures that were
        // promoted on the previous preset. Spread recreations over frames.
        const auto allowed=textureTarget(report.effective,map,cap);
        const auto age=streamFrame-map.lastUse;
        const bool cold=stagedTextureBytes>textureLimit && (age>180u ||
            (age>2u && stagedTextureBytes>textureLimit+textureLimit/8u));
        const auto target=cold?map.coarse:allowed;
        if (retired<8u && map.resident<target) {
            const auto previous=map.bytes;
            upload(map,target);
            stagedTextureBytes=stagedTextureBytes-previous+map.bytes;
            map.reveal={};
            ++retired;
        }
        totalBytes+=map.bytes;
        if (compressed(map.format)) compressedBytes+=map.bytes;
    }
    stats.streamMipLimitBytes=textureLimit;
    stats.compressedTextureBytes=compressedBytes;
    stats.mipUploadBytes+=mipUploads;
    stats.lookAheadMipUploadBytes+=prefetchUploads;
    stats.textureBytes=unsigned(std::min(totalBytes,std::size_t(std::numeric_limits<unsigned>::max())));
    stats.resourceStreamingCpuMilliseconds=std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-started).count();
    ++streamFrame;
}
}
