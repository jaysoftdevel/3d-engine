#include "internal.hpp"
#include "stream_request_order.hpp"
#include "texture_blocks.hpp"
#include "texture_filter.hpp"

#include <stdexcept>

namespace rf::gfx {
using namespace vl;
void validateMesh(std::span<const Vertex>);
void validateIndexedMesh(std::span<const Vertex>,std::span<const unsigned>);
void observeIndexedMesh(SceneObserver&,MeshId,std::span<const Vertex>,std::span<const unsigned>);

namespace {
constexpr std::size_t meshBudget=3u*1024u*1024u;
// Residency is a ceiling, not a reservation. Large cars need room for
// all LOD0 batches together. Keep the minimal tier and frame budget intact.
constexpr std::size_t geometryCacheLimit(TextureQuality tier) {
    constexpr std::size_t MiB=1024u*1024u;
    switch (tier) {
    case TextureQuality::Ultra: return 768u*MiB;
    case TextureQuality::High: return 512u*MiB;
    case TextureQuality::Medium: return 384u*MiB;
    case TextureQuality::Low: return 192u*MiB;
    default: return 96u*MiB;
    }
}
constexpr std::size_t mipBudget=512u*1024u;
constexpr std::size_t idleTextureDetailLimit=96u*1024u*1024u;
constexpr unsigned textureIdleFrames=160;
constexpr unsigned textureMinLod=0x813A;
constexpr std::size_t smallDecodeBytes=64u*1024u;

bool cpuDecodableBc7(const PreparedMipChain& prepared) {
    for (const auto& mip:prepared)
        for (std::size_t offset=0;offset<mip.size();offset+=16u)
            if ((mip[offset]&0x7fu)!=0x40u) return false;
    return true;
}

std::size_t uploadedMipBytes(const GpuTexture& texture,const GpuTexture::Mip& mip) {
    return texture.softwareBc7?std::size_t(mip.width)*mip.height*4u:mip.view().size();
}

template<typename T>
void compactMeshStorage(std::vector<T>& data) {
    if (data.capacity()>data.size()+data.size()/8u) data.shrink_to_fit();
}

} // namespace

MeshStagingScope Renderer::tryBackgroundMeshStaging() {
    return impl->meshArchive.tryBackground();
}
MeshId Renderer::stageMesh(std::vector<Vertex> vertices) {
    validateMesh(vertices);
    if (vertices.size()*sizeof(Vertex)>meshBudget)
        throw std::invalid_argument("Divide staged meshes into batches of at most 3 MiB");
    const MeshId id{impl->nextMesh++};
    if (impl->observer) impl->observer->meshCreated(id,vertices);
    // Keep the exact GL representation across evictions. Re-indexing each
    // upload on the render thread made cold scenery expensive to revisit.
    auto packed=packGlTriangles(vertices);
    if (!packed.indices.empty()) vertices=std::move(packed.vertices);
    compactMeshStorage(vertices);
    Impl::StreamMesh source{std::move(vertices),std::move(packed.indices)};
    source.backing=impl->meshArchive.stage(source.vertices,source.indices);
    impl->stagedMeshes.emplace(id.value,std::move(source));
    return id;
}

MeshId Renderer::stageIndexedMesh(std::vector<Vertex> vertices,std::vector<unsigned> triangles) {
    validateIndexedMesh(vertices,triangles);
    Impl::StreamMesh source{std::move(vertices),std::move(triangles)};
    if (source.bytes()>meshBudget)
        throw std::invalid_argument("Divide staged indexed meshes into batches of at most 3 MiB");
    compactMeshStorage(source.vertices);
    compactMeshStorage(source.indices);
    const MeshId id{impl->nextMesh++};
    if (impl->observer) observeIndexedMesh(*impl->observer,id,source.vertices,source.indices);
    source.backing=impl->meshArchive.stage(source.vertices,source.indices);
    impl->stagedMeshes.emplace(id.value,std::move(source));
    return id;
}

bool Renderer::requestMesh(MeshId id,float distanceMetres) {
    auto& i=*impl;
    const bool resident=i.meshes.contains(id.value);
    if (auto it=i.stagedMeshes.find(id.value);it!=i.stagedMeshes.end()) {
        if (!std::isfinite(distanceMetres) || distanceMetres<0.f)
            throw std::invalid_argument("Invalid mesh streaming distance");
        auto& source=it->second;
        if (!source.requested || source.requestedFrame!=i.streamingFrame) {
            source.requested=true;
            source.requestedFrame=i.streamingFrame;
            source.distance=distanceMetres;
            if (!resident) i.meshRequests.push_back(id.value);
            else i.residentStreamedMeshes.use(source.residency,id.value,i.streamingFrame,source.residentBytes);
        } else source.distance=std::min(distanceMetres,source.distance);
    }
    return resident;
}
bool Renderer::meshResident(MeshId id) const {
    return impl->meshes.contains(id.value);
}

ResourceFootprint Renderer::meshFootprint(MeshId id) const {
    const auto& i=*impl;
    if (const auto found=i.meshes.find(id.value);found!=i.meshes.end()) {
        std::size_t bytes=found->second.payloadBytes();
        for (const auto& lod:found->second.lods) bytes+=lod.payloadBytes();
        return {bytes,bytes};
    }
    const auto source=i.stagedMeshes.find(id.value);
    return source==i.stagedMeshes.end()?ResourceFootprint{}:ResourceFootprint{0u,source->second.bytes()};
}

void Renderer::preloadMeshes(std::span<const MeshId> meshes) {
    auto& i=*impl;
    if (i.observer && i.observer->recordOnly) return;
    bool ready=true;
    for (const auto mesh:meshes) ready=requestMesh(mesh,0.f) && ready;
    if (!ready) i.streamResources(true);
}

void Renderer::preloadSceneResources(bool paced) {
    auto& i=*impl;
    if (i.observer && i.observer->recordOnly) return;
    i.streamResources(false,true,paced);
    ++i.streamingFrame;
}

TextureId Renderer::stageTexture(int w,int h,std::span<const unsigned char> rgba,bool srgb,bool compress,int coarseEdge) {
    return stageTexture(w,h,rgba,srgb,compress?TextureBlocks::BC1:TextureBlocks::None,coarseEdge);
}

TextureId Renderer::stageTexture(int w,int h,std::span<const unsigned char> rgba,bool srgb,TextureBlocks format,
                                 int coarseEdge) {
    if (w<=0 || h<=0 || w>4096 || h>4096 || std::size_t(w)*h*4!=rgba.size())
        throw std::invalid_argument("Invalid staged texture dimensions");
    std::vector<std::vector<unsigned char>> levels;
    levels.emplace_back(rgba.begin(),rgba.end());
    for (int width=w,height=h;width>1 || height>1;) {
        auto lower=detail::resizeRgba(levels.back(),width,height,std::max(1,width/2),std::max(1,height/2),srgb);
        width=std::max(1,width/2);
        height=std::max(1,height/2);
        levels.push_back(std::move(lower));
    }
    return stageTextureMips(w,h,std::move(levels),srgb,format,coarseEdge);
}

TextureId Renderer::stageTextureMips(int w,int h,std::vector<std::vector<unsigned char>> levels,
                                      bool srgb,bool compress,int coarseEdge,PreparedMipChain prepared) {
    return stageTextureMips(w,h,std::move(levels),srgb,compress?TextureBlocks::BC1:TextureBlocks::None,
        coarseEdge,std::move(prepared));
}

TextureId Renderer::stageTextureMips(int w,int h,PreparedMipChain levels,bool srgb,TextureBlocks format,
                                      int coarseEdge,PreparedMipChain prepared) {
    return consumeTextureMips(w,h,levels,srgb,format,coarseEdge,prepared);
}
TextureId Renderer::consumeTextureMips(int w,int h,PreparedMipChain& levels,bool srgb,TextureBlocks format,
                                        int coarseEdge,PreparedMipChain& prepared) {
    detail::validateTextureMipChain(w,h,levels,srgb,format,coarseEdge,prepared);
    format=detail::compatibleTextureBlocks(format,levels,prepared);
    auto& i=*impl;
    GpuTexture texture;
    texture.width=w;
    texture.height=h;
    texture.srgb=srgb;
    texture.coarseEdge=coarseEdge;
    switch (format) {
    case TextureBlocks::BC1:
        if (i.bc1 && (!srgb || i.bc1Srgb)) texture.compression=srgb?0x8c4c:0x83f0;
        break;
    case TextureBlocks::BC5Normal:
        if (i.caps.major>=3) texture.compression=detail::glBc5Normal;
        break;
    case TextureBlocks::BC7:
        if ((i.caps.renderer.find("llvmpipe")!=std::string::npos ||
            i.caps.renderer.find("softpipe")!=std::string::npos) && cpuDecodableBc7(prepared)) {
            // These software drivers compile BC7 sampling into each draw variant.
            // Retain packed source mips and expand only the blocks being uploaded.
            texture.softwareBc7=true;
        } else if (i.caps.major>4 || (i.caps.major==4 && i.caps.minor>=2))
            texture.compression=srgb?0x8e8d:0x8e8c; // GL_COMPRESSED_*_BPTC_UNORM
        break;
    case TextureBlocks::None:
        break;
    }
    if (levels.empty() && !texture.compression && !texture.softwareBc7)
        levels=detail::decompressPreparedBc7Mips(w,h,prepared);
    const auto packedAverage=levels.empty()?detail::decompressPreparedBc7(1,1,prepared.back()):std::vector<unsigned char>{};
    const auto& coarsePixel=levels.empty()?packedAverage:levels.back();
    for (unsigned c=0;c<4;++c) texture.average[c]=float(coarsePixel[c])/255.f;
    texture.averageReady=true;
    const TextureId id{i.nextTexture++};
    if (i.observer) {
        if (levels.empty()) i.observer->textureCreated(id,w,h,detail::decompressPreparedBc7(w,h,prepared.front()),srgb);
        else i.observer->textureCreated(id,w,h,levels.front(),srgb);
    }
    const int cap=std::min(i.caps.maxTextureSize,textureEdgeLimit(i.settings().textureQuality));
    const auto count=levels.empty()?prepared.size():levels.size();
    texture.mips.reserve(count);
    for (std::size_t level=0;level<count;++level) {
        auto data=texture.compression || texture.softwareBc7?
            (prepared.empty()?compressTextureBlocks(format,w,h,levels[level]):std::move(prepared[level])):std::move(levels[level]);
        GpuTexture::Mip mip{w,h,{}};
        i.mipCache.stage(mip.backing,data,std::max(w,h),cap);
        if (!mip.backing.mapped() && texture.softwareBc7)
            mip.softwareBlocks=std::make_shared<const std::vector<unsigned char>>(std::move(data));
        else mip.bytes=std::move(data);
        texture.mips.push_back(std::move(mip));
        w=std::max(1,w/2);
        h=std::max(1,h/2);
    }
    i.refreshStreamTexture(texture);
    i.textures.emplace(id.value,std::move(texture));
    return id;
}

int Renderer::Impl::textureMip(const GpuTexture& t,int edge) const {
    edge=std::clamp(edge,1,std::min(caps.maxTextureSize,textureEdgeLimit(settings().textureQuality)));
    return detail::streamedMipForEdge(unsigned(std::max(t.width,t.height)),unsigned(edge));
}

void Renderer::requestTexture(TextureId id,int edgePixels,float distanceMetres) {
    requestTexture(id,edgePixels,distanceMetres,TexturePriority::Visible);
}
void Renderer::requestTexture(TextureId id,int edgePixels,float distanceMetres,TexturePriority priority) {
    if (inspection_.stage<InspectionStage::Surface) return;
    auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end() || found->second.mips.empty()) return;
    if (!std::isfinite(distanceMetres) || distanceMetres<0)
        throw std::invalid_argument("Invalid texture streaming distance");
    auto& t=found->second;
    const int level=i.textureMip(t,std::max(edgePixels,32));
    t.lastRequested=i.streamingFrame;
    if (t.demand.request(std::uint64_t(i.streamingFrame)+1u,level,t.residentMip,distanceMetres,priority))
        i.textureRequests.push_back(id.value);
    if (t.softwareBc7 && level<t.residentMip && priority==t.demand.priority)
        prepareTexture(id,edgePixels,distanceMetres,priority);
}
void Renderer::prepareTexture(TextureId id,int edgePixels,float distanceMetres,TexturePriority priority) {
    if (inspection_.stage<InspectionStage::Surface) return;
    auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end() || !found->second.softwareBc7) return;
    if (!std::isfinite(distanceMetres) || distanceMetres<0.f)
        throw std::invalid_argument("Invalid texture preparation distance");
    const auto& texture=found->second;
    // Tiny tail levels upload inline and do not consume either worker
    // slot. Start decoding the first expensive levels on the initial scan.
    const int goal=i.textureMip(texture,std::max(edgePixels,32));
    unsigned jobsLeft=2;
    for (int level=texture.residentMip-1;level>=goal && jobsLeft;--level) {
        const auto& mip=texture.mips[level];
        const auto bytes=uploadedMipBytes(texture,mip);
        if (bytes<=smallDecodeBytes) continue;
        --jobsLeft;
        i.preparedTextures.stage(id.value,level,std::uint64_t(i.streamingFrame)+1u,bytes,
            distanceMetres,priority==TexturePriority::Visible,[width=mip.width,height=mip.height,
                blocks=mip.softwareBlocks,backing=mip.backing] {
                return detail::decompressPreparedBc7(width,height,blocks?
                    std::span<const unsigned char>(*blocks):backing.view({}));
            });
    }
}
bool Renderer::textureMipReady(TextureId id,int edgePixels) const {
    const auto& i=*impl;
    const auto found=i.textures.find(id.value);
    return found==i.textures.end() || found->second.mips.empty() ||
        found->second.residentMip<=i.textureMip(found->second,std::max(edgePixels,32));
}

ResourceFootprint Renderer::textureFootprint(TextureId id) const {
    const auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end()) return {};
    const auto& t=found->second;
    if (t.mips.empty()) {
        std::size_t bytes=0;
        if (t.object) {
            for (int w=t.uploadedWidth,h=t.uploadedHeight;w>0 && h>0;) {
                bytes+=std::size_t(w)*h*4u;
                if (t.screenImage || (w==1 && h==1)) break;
                w=std::max(1,w/2); h=std::max(1,h/2);
            }
        }
        return {bytes,bytes};
    }
    std::size_t target=0;
    const auto top=i.textureMip(t,textureEdgeLimit(i.settings().textureQuality));
    for (std::size_t level=static_cast<std::size_t>(top);level<t.mips.size();++level)
        target+=uploadedMipBytes(t,t.mips[level]);
    return {t.residentBytes,target};
}

void Renderer::Impl::uploadMip(GpuTexture& t,int level,std::span<const unsigned char> decoded) {
    const auto& mip=t.mips[level];
    gl.BindTexture(GL_TEXTURE_2D,t.object);
    if (t.softwareBc7) {
        std::vector<unsigned char> temporary;
        if (decoded.empty()) {
            temporary=detail::decompressPreparedBc7(mip.width,mip.height,mip.view());
            decoded=temporary;
        } else stats.texturePreparedUploadBytes+=decoded.size();
        gl.TexImage2D(GL_TEXTURE_2D,level,t.srgb?0x8C43:GL_RGBA8,mip.width,mip.height,0,
            GL_RGBA,GL_UNSIGNED_BYTE,decoded.data());
    } else if (t.compression)
        gl.CompressedTexImage2D(GL_TEXTURE_2D,level,t.compression,mip.width,mip.height,0,
            static_cast<int>(mip.view().size()),mip.view().data());
    else
        gl.TexImage2D(GL_TEXTURE_2D,level,t.srgb?0x8C43:GL_RGBA8,mip.width,mip.height,0,
            GL_RGBA,GL_UNSIGNED_BYTE,mip.view().data());
    stats.mipUploadBytes+=uploadedMipBytes(t,mip);
    publishMip(t,level);
}
void Renderer::Impl::publishMip(GpuTexture& t,int level) {
    const auto& mip=t.mips[level];
    gl.TexParameteri(GL_TEXTURE_2D,0x813C,level);
    t.residentMip=level;
    t.uploadedWidth=mip.width;
    t.uploadedHeight=mip.height;
    t.residentBytes+=uploadedMipBytes(t,mip);
    t.pendingMip=-1;t.uploadedRows=0;
}
bool Renderer::Impl::uploadMipPart(GpuTexture& t,int level,std::size_t budget,std::span<const unsigned char> decoded) {
    const auto& mip=t.mips[level];
    const int rowHeight=t.compression || t.softwareBc7?4:1,totalRows=(mip.height+rowHeight-1)/rowHeight;
    const auto source=mip.view();
    const auto packedRowBytes=source.size()/std::size_t(totalRows);
    const auto uploadRowBytes=t.softwareBc7?std::size_t(mip.width)*4u*rowHeight:packedRowBytes;
    const int rows=std::min(totalRows-t.uploadedRows,int(budget/uploadRowBytes));
    if (rows<=0) return false;
    gl.BindTexture(GL_TEXTURE_2D,t.object);
    if (t.pendingMip!=level) {
        if (t.compression)
            gl.CompressedTexImage2D(GL_TEXTURE_2D,level,t.compression,mip.width,mip.height,0,
                int(mip.view().size()),nullptr);
        else
            gl.TexImage2D(GL_TEXTURE_2D,level,t.srgb?0x8C43:GL_RGBA8,mip.width,mip.height,0,
                GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        t.pendingMip=level;
    }
    const int y=t.uploadedRows*rowHeight,height=std::min(rows*rowHeight,mip.height-y);
    const auto bytes=source.subspan(std::size_t(t.uploadedRows)*packedRowBytes,
        std::size_t(rows)*packedRowBytes);
    if (t.softwareBc7) {
        const auto stride=std::size_t(mip.width)*4u;
        std::vector<unsigned char> temporary;
        if (decoded.empty()) {
            temporary=detail::decompressPreparedBc7(mip.width,height,bytes);
            decoded=temporary;
        } else {
            decoded=decoded.subspan(stride*std::size_t(y),stride*std::size_t(height));
            stats.texturePreparedUploadBytes+=decoded.size();
        }
        gl.TexSubImage2D(GL_TEXTURE_2D,level,0,y,mip.width,height,GL_RGBA,GL_UNSIGNED_BYTE,decoded.data());
        stats.mipUploadBytes+=decoded.size();
    } else if (t.compression) {
        gl.CompressedTexSubImage2D(GL_TEXTURE_2D,level,0,y,mip.width,height,t.compression,
            int(bytes.size()),bytes.data());
        stats.mipUploadBytes+=bytes.size();
    } else {
        gl.TexSubImage2D(GL_TEXTURE_2D,level,0,y,mip.width,height,GL_RGBA,GL_UNSIGNED_BYTE,bytes.data());
        stats.mipUploadBytes+=bytes.size();
    }
    t.uploadedRows+=rows;
    if (t.uploadedRows<totalRows) return false;
    publishMip(t,level);
    return true;
}

void Renderer::Impl::refreshStreamTexture(GpuTexture& t) {
    const int cap=textureMip(t,caps.maxTextureSize);
    const int coarse=textureMip(t,settings().textureQuality==TextureQuality::Lowest?std::min(t.coarseEdge,64):t.coarseEdge);
    // A partial upload already owns the full GPU level even before publication.
    // Drop that storage too when switching to a lower texture ceiling.
    if (!t.object || t.residentMip<cap || (t.pendingMip>=0 && t.pendingMip<cap)) {
        if (t.object) gl.DeleteTextures(1,&t.object);
        gl.GenTextures(1,&t.object);
        t.residentBytes=0;
        t.residentMip=static_cast<int>(t.mips.size());
        t.pendingMip=-1;t.uploadedRows=0;
        t.mipReveal={};
        gl.BindTexture(GL_TEXTURE_2D,t.object);
        gl.TexParameteri(GL_TEXTURE_2D,0x813D,t.residentMip-1);
    }
    const int previousMip=t.residentMip;
    for (int level=t.residentMip-1;level>=coarse;--level) uploadMip(t,level);
    gl.BindTexture(GL_TEXTURE_2D,t.object);
    if (t.residentMip<previousMip) {
        t.mipReveal={};
        gl.TexParameterf(GL_TEXTURE_2D,textureMinLod,0.f);
    }
    gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2703);
    gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    if (caps.anisotropicFiltering)
        gl.TexParameterf(GL_TEXTURE_2D,0x84FE,settings().anisotropy);
}

void Renderer::Impl::streamResources(bool preloadMeshes,bool preloadView,bool paced) {
    using Clock=std::chrono::steady_clock;
    const bool driving=!preloadMeshes && !preloadView;
    if (!stagedMeshes.empty()) {
        const auto meshStarted=Clock::now();
        const auto meshDeadline=meshStarted+std::chrono::microseconds(2500);
        const bool limitAhead=driving && settings().textureQuality==TextureQuality::Lowest;
        const auto aheadDeadline=meshStarted+std::chrono::microseconds(1000);
        meshReadAhead.begin(limitAhead);
        unsigned uploadedMeshes=0;
        const auto meshLimit=geometryCacheLimit(settings().textureQuality);
        stats.streamMeshLimitBytes=meshLimit;
        const auto uploadBudget=preloadMeshes?meshLimit:preloadView?meshBudget*3u:
            detail::uploadBudgetForFrame(meshBudget,environment.deltaSeconds);
        const auto retireMesh=[&](auto gpu,const StreamMesh& source) {
            destroy(gpu->second);
            meshes.erase(gpu);
            streamedMeshBytes-=source.residentBytes;
        };
        // Keep prepared geometry until there is actual mesh cache pressure.
        // The victim selection below still protects meshes used this frame.
        stats.streamedMeshes=static_cast<unsigned>(residentStreamedMeshes.size());
        std::erase_if(meshRequests,[&](unsigned id){return !stagedMeshes.contains(id) || meshes.contains(id);});
        sortMeshRequests(meshRequests,meshRequestPriorities,[&](unsigned id) {
            const auto& source=stagedMeshes.at(id);
            // Negative priorities precede read-ahead, still nearest first.
            if (limitAhead && source.drawFrame==streamingFrame) return -1.f/(1.f+source.distance);
            return source.distance;
        });
        stats.pendingStreamedMeshes=static_cast<unsigned>(meshRequests.size());
        if (!preloadMeshes) meshArchive.prime(meshRequests,[&](unsigned id)->const auto& {
            return stagedMeshes.at(id).backing;
        });
        // A 3 MiB upload can displace hundreds of small sign and prop
        // buffers. Amortise deletes, too, without trimming the live set.
        unsigned evictions=0;
        for (const auto id:meshRequests) {
            if (stats.meshUploadBytes>=uploadBudget) break;
            // The byte allowance alone can admit thousands of tiny buffers.
            // Leave time for the loading shot. Explicit mesh lists (offline
            // captures) still finish synchronously in a single call.
            if (!preloadMeshes && (!preloadView || paced) && uploadedMeshes>=2u &&
                ((driving && uploadedMeshes>=96u) || Clock::now()>=meshDeadline)) break;
            auto& source=stagedMeshes.at(id);
            const auto bytes=source.bytes();
            const bool optional=limitAhead && source.drawFrame!=streamingFrame;
            if (optional) {
                if (meshReadAhead.exhausted() || uploadedMeshes>=24u ||
                    (uploadedMeshes && Clock::now()>=aheadDeadline)) break;
            }
            // A large request can wait without blocking smaller uploads this frame.
            if (bytes>uploadBudget-stats.meshUploadBytes) continue;
            // Do not block on read-ahead, or evict resident detail in its
            // place, until decoded. A submitted draw may have no fallback.
            if (driving && source.drawFrame!=streamingFrame && !meshArchive.ready(source.backing)) continue;
            if (residentStreamedMeshes.pinned(streamingFrame)+bytes>meshLimit) continue;
            // Only ready, eligible requests can use up this frame's slice.
            if (optional && !meshReadAhead.fits(bytes)) break;
            while (streamedMeshBytes+bytes>meshLimit) {
                if (driving && (evictions>=48u || (evictions>=4u && Clock::now()>=meshDeadline))) break;
                const auto victim=residentStreamedMeshes.oldest(streamingFrame);
                if (!victim) break;
                auto& entry=stagedMeshes.at(*victim);
                // Protect recently used buffers from speculative eviction
                // while previous frames may still be using them on the GPU.
                if (optional && streamingFrame-entry.residency.frame<3u) break;
                retireMesh(meshes.find(*victim),entry);
                residentStreamedMeshes.remove(entry.residency,entry.residentBytes);
                entry.residentBytes=0;
                ++evictions;
                --stats.streamedMeshes;
            }
            if (streamedMeshBytes+bytes>meshLimit) break;
            const auto data=meshArchive.read(source.backing,source.vertices,source.indices);
            const auto gpu=meshes.emplace(id,upload(data.vertices,data.indices)).first;
            // Admission above reserves the maximum size. Charge only the
            // actual store, including the index prefix, once it is uploaded.
            source.residentBytes=gpu->second.payloadBytes();
            residentStreamedMeshes.use(source.residency,id,streamingFrame,source.residentBytes);
            streamedMeshBytes+=source.residentBytes;
            stats.meshUploadBytes+=source.residentBytes;
            if (limitAhead) meshReadAhead.charge(bytes);
            ++stats.streamedMeshes;
            ++uploadedMeshes;
            --stats.pendingStreamedMeshes;
        }
        stats.streamedMeshBytes=streamedMeshBytes;
        if (settings().gpuProfiling) stats.meshStreamingCpuMilliseconds+=
            std::chrono::duration<double,std::milli>(Clock::now()-meshStarted).count();
    }
    // Mesh-only warming can happen in the middle of scene submission.
    if (preloadMeshes) return;
    if (environment.inspectionStage<InspectionStage::Surface) {
        textureRequests.clear();
        return;
    }
    const auto requestFrame=std::uint64_t(streamingFrame)+1u;
    for (auto& [id,t]:textures) {
        (void)id;
        const bool loadingMip=preloadView && t.demand.frame==requestFrame &&
            t.demand.priority==TexturePriority::Visible;
        if (!t.mipReveal.advanceFrame(environment.deltaSeconds,loadingMip)) continue;
        gl.BindTexture(GL_TEXTURE_2D,t.object);
        gl.TexParameterf(GL_TEXTURE_2D,textureMinLod,t.mipReveal.minLod());
    }
    preparedTextures.collect(requestFrame);
    stats.texturePreparedRamBytes=preparedTextures.bytes();
    stats.texturePreparedPending=preparedTextures.pending();
    const auto resident=[&](unsigned id) { return textures.at(id).residentMip; };
    const auto lookup=[&](unsigned id) {
        const auto found=textures.find(id);
        return found==textures.end()?nullptr:&found->second.demand;
    };
    if (driving) detail::retainTextureForecasts(textureRequestQueues,textureRequests,requestFrame,lookup,resident);
    detail::orderTextureRequests(textureRequestQueues,textureRequests,requestFrame,lookup,resident);
    // Tiny previews may fit the byte budget yet cost dozens of driver
    // calls. Give each lane one chance before enforcing the CPU deadline.
    const auto deadline=preloadView && !paced?Clock::time_point::max():Clock::now()+detail::textureBurstCpuTime;
    std::array<unsigned,2> uploads{};
    bool burst=false;
    const auto streamLane=[&](unsigned lane,std::size_t budget) {
        const auto missedDeadline=[&] {
            return (uploads[lane] || burst) && Clock::now()>=deadline;
        };
        const auto finish=stats.mipUploadBytes+budget;
        for (const auto& entry:textureRequestQueues[lane]) {
            if (stats.mipUploadBytes>=finish || missedDeadline()) break;
            auto& t=textures.at(entry.second);
            const int target=std::max(t.demand.level,textureMip(t,caps.maxTextureSize));
            const int desired=detail::texturePromotionGoal(target,t.residentMip,textureMip(t,128),
                textureRequestQueues[lane].size(),t.demand.age(requestFrame),preloadView || burst);
            const int previousMip=t.residentMip;
            for (int level=t.residentMip-1;level>=desired && !missedDeadline();--level) {
                const auto remaining=finish-stats.mipUploadBytes;
                const auto* prepared=t.softwareBc7?preparedTextures.get(entry.second,level,requestFrame):nullptr;
                // Large facade levels wait for the worker while drawing the
                // resident tail. Decode small levels within the frame budget.
                if (t.softwareBc7 && !prepared && !preloadView &&
                    uploadedMipBytes(t,t.mips[level])>smallDecodeBytes) break;
                const auto pixels=prepared?std::span<const unsigned char>(*prepared):std::span<const unsigned char>{};
                ++uploads[lane];
                if (t.pendingMip<0 && uploadedMipBytes(t,t.mips[level])<=remaining) uploadMip(t,level,pixels);
                else if (!uploadMipPart(t,level,remaining,pixels)) break;
            }
            if (t.residentMip<previousMip) {
                if (preloadView) t.mipReveal={};
                else t.mipReveal.promote(previousMip-t.residentMip);
                gl.BindTexture(GL_TEXTURE_2D,t.object);
                gl.TexParameterf(GL_TEXTURE_2D,textureMinLod,t.mipReveal.minLod());
            }
        }
    };
    if (preloadView) streamLane(0u,mipBudget*12u);
    else detail::shareTextureBudget(textureRequestQueues,detail::uploadBudgetForFrame(mipBudget,environment.deltaSeconds),
        stats,streamLane);
    if (!preloadView) {
        const auto extra=detail::visibleTextureCatchup(textureRequestQueues,mipBudget,stats,
            deadline,requestFrame,lookup,resident);
        if (extra) {
            burst=true;
            streamLane(0u,extra);
        }
    }
    detail::countPendingTextures(textureRequestQueues,requestFrame,stats,
        [&](unsigned id)->auto& { return textures.at(id).demand; },resident);
    if (streamingFrame%32u==0) {
        struct IdleTexture { GpuTexture* texture; std::size_t bytes; unsigned age; };
        std::vector<IdleTexture> idle;
        std::size_t idleBytes=0;
        for (auto& [id,t]:textures) {
            (void)id;
            const auto age=streamingFrame-t.lastRequested;
            if (t.mips.empty() || age<=textureIdleFrames) continue;
            const int coarse=textureMip(t,settings().textureQuality==TextureQuality::Lowest?std::min(t.coarseEdge,64):t.coarseEdge);
            std::size_t detailBytes=0;
            for (int level=std::max(0,t.residentMip);level<coarse;++level)
                detailBytes+=uploadedMipBytes(t,t.mips[level]);
            if (t.pendingMip>=0) detailBytes+=uploadedMipBytes(t,t.mips[t.pendingMip]);
            if (!detailBytes) continue;
            idleBytes+=detailBytes;
            idle.push_back({&t,detailBytes,age});
        }
        if (idleBytes>idleTextureDetailLimit) {
            std::ranges::sort(idle,[](const IdleTexture& a,const IdleTexture& b) {
                return a.age==b.age?a.bytes>b.bytes:a.age>b.age;
            });
            std::size_t trimmed=0;
            const auto uploaded=stats.mipUploadBytes;
            for (const auto& entry:idle) {
                auto& t=*entry.texture;
                gl.DeleteTextures(1,&t.object);
                t.object=0;
                refreshStreamTexture(t);
                idleBytes-=entry.bytes;
                if (idleBytes<=idleTextureDetailLimit || ++trimmed>=8u ||
                    stats.mipUploadBytes-uploaded>=mipBudget) break;
            }
        }
    }
}
}
