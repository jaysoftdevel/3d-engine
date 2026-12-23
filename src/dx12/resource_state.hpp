#pragma once
#include "../mesh_archive.hpp"
#include "../mip_backing.hpp"

#include "renderer_internal.hpp"
#include "residency_budget.hpp"
#include "texture_copy_queue.hpp"
#include "../mip_reveal.hpp"
#include "../texture_stream_order.hpp"
#include "../texture_cpu_cache.hpp"

#include <stdexcept>
#include <unordered_set>

namespace rf::gfx::dx12 {

struct Mip {
    unsigned width,height;
    std::vector<unsigned char> data;
    detail::MipBacking backing{};
    std::span<const unsigned char> view() const noexcept { return backing.view(data); }
};
struct TextureMipSource {
    std::shared_ptr<const std::vector<Mip>> pixels;
    std::span<const Mip> levels;
    DXGI_FORMAT storageFormat,viewFormat,rawFormat;
    int coarseEdge;
    int residentTop;
    bool staged;
    detail::MipReveal mipReveal{};
    detail::TextureDemand demand;
    std::array<std::size_t,D3D12_REQ_MIP_LEVELS+1> tail{};

    TextureMipSource(std::vector<Mip> mips,DXGI_FORMAT storage,DXGI_FORMAT view,DXGI_FORMAT raw,
                     int edge,int top,bool streamed)
        : pixels(std::make_shared<const std::vector<Mip>>(std::move(mips))),levels(*pixels),
          storageFormat(storage),viewFormat(view),rawFormat(raw),coarseEdge(edge),residentTop(top),staged(streamed) {
        // Immutable through promotion, eviction and quality changes.
        if (levels.size()>D3D12_REQ_MIP_LEVELS) throw std::invalid_argument("Excessive D3D12 mip count");
        for (auto i=levels.size();i>0;--i) tail[i-1]=tail[i]+levels[i-1].view().size();
    }
};
struct MeshBounds {
    V3 center;
    V3 halfExtent;
    float radius;
};
struct MeshSource {
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
    detail::MeshArchive::Ref backing{};
    std::uint64_t requestedFrame{};
    float distance{};
    MeshBounds bounds{};
    std::uint64_t drawFrame{};
    MeshRecency::Link residency{};
    std::size_t bytes() const noexcept {
        return backing.bytes()+vertices.size()*sizeof(Vertex)+indices.size()*sizeof(unsigned);
    }
};
struct CopyRows {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT rows{};
    std::size_t rowBytes{};
};
struct TextureBuild {
    unsigned id{};
    int top{};
    UINT copiedRows{};
    ComPtr<ID3D12Resource> resource;
    CopyRows copy{};
    std::uint64_t requestedFrame{};
    std::size_t textureBytes{};
};
struct ResourceState {
    detail::MeshArchive meshArchive;
    detail::MipCache mipCache;
    std::unordered_map<unsigned,MeshSource> meshes;
    MeshRecency residentMeshes;
    std::unordered_map<unsigned,TextureMipSource> textures;
    std::vector<unsigned> meshRequests,textureRequests,disposableTextures;
    std::vector<std::pair<float,unsigned>> meshRequestPriorities;
    detail::TextureQueues textureRequestQueues;
    detail::PreparedTextureCache<PreparedTextureUpload,128u*1024u*1024u,32u,96u> preparedTextures;
    TextureCopyQueue copyQueue;
    std::unordered_set<unsigned> copyingTextures;
    std::vector<TexturePromotion> completedCopies;
    std::size_t residentMeshBytes{},refinedMipBytes{};
    std::size_t meshBytesAtMemorySample{},mipBytesAtMemorySample{};
    std::uint64_t memorySampleId{};
    std::array<std::optional<TextureBuild>,2> pendingTextures;
    std::uint64_t frame=1;

    void forgetMesh(unsigned id) {
        const auto entry=meshes.find(id);
        if (entry==meshes.end()) return;
        auto& part=entry->second;
        if (part.residency.id) {
            residentMeshes.remove(part.residency,part.bytes());
            residentMeshBytes-=part.bytes();
        }
        meshes.erase(entry);
    }
};

inline constexpr std::size_t stagedMeshMaximum=3u*1024u*1024u;
inline constexpr auto textureRead=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

inline ResourceState& assets(auto& renderer) {
    if (!renderer.resourceState) renderer.resourceState=std::make_shared<ResourceState>();
    return *renderer.resourceState;
}

Mesh uploadMesh(Device& gpu,MeshPages& pages,std::span<const Vertex> vertices,std::span<const unsigned> indices={},std::size_t capacity=0);
Mesh uploadMesh(Device& gpu,MeshPages& pages,MeshSource& source,detail::MeshArchive& archive);
void retireMesh(Device& gpu,MeshPages& pages,Mesh& mesh);
int mipForEdge(const TextureMipSource& source,int edge);
std::size_t tailBytes(const TextureMipSource& source,int from);
ComPtr<ID3D12Resource> newTexture(Device& gpu,const TextureMipSource& source,int top,
    D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_COPY_DEST);
CopyRows rowsFor(Device& gpu,ID3D12Resource& resource,unsigned subresource);
bool copyRows(Device& gpu,const Mip& mip,ID3D12Resource& texture,UINT targetLevel,
              CopyRows copy,UINT first,UINT rows,bool compressed,const PreparedTextureUpload* prepared=nullptr);
bool blockCompressed(const TextureMipSource& source);
void uploadMip(Device& gpu,const TextureMipSource& source,int level,int top,ID3D12Resource& resource);
void uploadMipGroup(Device& gpu,const TextureMipSource& source,int first,int end,ID3D12Resource& resource,
                    std::span<const PreparedTextureUpload* const> prepared={});
void copyMipTail(Device& gpu,const Texture& old,ID3D12Resource& result,int oldTop,int newTop,int levels);
void retireTexture(Device& gpu,Texture& texture);
void updateTextureViews(Device& gpu,Texture& texture,const TextureMipSource& source,float minLod);
void publishTexture(Device& gpu,Texture& dst,ComPtr<ID3D12Resource> resource,const TextureMipSource& source,int top,
                    float minLod=0.f);
void finishImmediate(Device& gpu,Texture& result,TextureMipSource& source,int top);
int coarseTop(const TextureMipSource& source,int cap);

} // namespace rf::gfx::dx12
