#include "resource_state.hpp"
#include "../texture_blocks.hpp"
#include "../texture_filter.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace rf::gfx {

namespace dx12 {

int mipForEdge(const TextureMipSource& source,int edge) {
    const auto& first=source.levels.front();
    return detail::streamedMipForEdge(std::max(first.width,first.height),static_cast<unsigned>(edge));
}
std::size_t tailBytes(const TextureMipSource& source,int from) {
    return source.tail[static_cast<std::size_t>(from)];
}
static D3D12_RESOURCE_DESC textureDescription(const Mip& mip,DXGI_FORMAT format,UINT16 levels) {
    D3D12_RESOURCE_DESC description{};
    description.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width=mip.width;
    description.Height=mip.height;
    description.DepthOrArraySize=1;
    description.MipLevels=levels;
    description.Format=format;
    description.SampleDesc.Count=1;
    return description;
}
ComPtr<ID3D12Resource> newTexture(Device& gpu,const TextureMipSource& source,int top,D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=D3D12_HEAP_TYPE_DEFAULT;
    heap.CreationNodeMask=heap.VisibleNodeMask=1;
    const auto description=textureDescription(source.levels[static_cast<std::size_t>(top)],source.storageFormat,
        static_cast<UINT16>(source.levels.size()-static_cast<std::size_t>(top)));
    ComPtr<ID3D12Resource> resource;
    require(gpu.device()->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&description,
        state,nullptr,IID_PPV_ARGS(resource.GetAddressOf())),"Allocate texture");
    return resource;
}

CopyRows rowsFor(Device& gpu,ID3D12Resource& resource,unsigned subresource) {
    const auto description=resource.GetDesc();
    CopyRows result;
    UINT64 rowBytes=0;
    gpu.device()->GetCopyableFootprints(&description,subresource,1,0,&result.layout,&result.rows,&rowBytes,nullptr);
    result.rowBytes=static_cast<std::size_t>(rowBytes);
    return result;
}
static void packUploadRows(std::byte* target,UINT pitch,const unsigned char* pixels,std::size_t rowBytes,UINT rows) {
    if (pitch==rowBytes) {
        std::memcpy(target,pixels,rowBytes*rows);
        return;
    }
    for (UINT y=0;y<rows;++y)
        std::memcpy(target+std::size_t(y)*pitch,pixels+std::size_t(y)*rowBytes,rowBytes);
}

static PreparedTextureUpload prepareUpload(ID3D12Device& device,const Mip& mip,DXGI_FORMAT format) {
    const auto description=textureDescription(mip,format,1);
    PreparedTextureUpload result;
    UINT rows=0;
    UINT64 rowBytes=0,bytes=0;
    device.GetCopyableFootprints(&description,0,1,0,&result.layout,&rows,&rowBytes,&bytes);
    if (!rows || bytes==std::numeric_limits<UINT64>::max() || rowBytes*rows!=mip.view().size())
        throw std::invalid_argument("Invalid Direct3D 12 upload footprint");

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask=heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width=bytes;
    buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=1;
    buffer.SampleDesc.Count=1;
    buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    require(device.CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_GENERIC_READ,
        nullptr,IID_PPV_ARGS(result.resource.GetAddressOf())),"Allocate prepared texture upload");
    const D3D12_RANGE noRead{0,0};
    void* mapped=nullptr;
    require(result.resource->Map(0,&noRead,&mapped),"Map prepared texture upload");
    packUploadRows(static_cast<std::byte*>(mapped),result.layout.Footprint.RowPitch,mip.view().data(),
        static_cast<std::size_t>(rowBytes),rows);
    result.resource->Unmap(0,nullptr);
    return result;
}

static void recordTextureCopy(Device& gpu,ID3D12Resource& upload,ID3D12Resource& texture,
                              D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout,UINT targetLevel,UINT targetY) {
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource=&upload;
    from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint=layout;
    D3D12_TEXTURE_COPY_LOCATION into{};
    into.pResource=&texture;
    into.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    into.SubresourceIndex=targetLevel;
    gpu.commands()->CopyTextureRegion(&into,0,targetY,0,&from,nullptr);
}

bool copyRows(Device& gpu,const Mip& mip,ID3D12Resource& texture,UINT targetLevel,
              CopyRows copy,UINT first,UINT rows,bool compressed,const PreparedTextureUpload* prepared) {
    if (!rows) return false;
    const auto blockHeight=compressed?4u:1u;
    const auto pitch=copy.layout.Footprint.RowPitch;
    const auto preparedOffset=std::uint64_t(pitch)*first;
    if (prepared && preparedOffset%D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT==0u) {
        auto layout=prepared->layout;
        layout.Offset+=preparedOffset;
        if (rows!=copy.rows)
            layout.Footprint.Height=std::min(layout.Footprint.Height-first*blockHeight,rows*blockHeight);
        recordTextureCopy(gpu,*prepared->resource.Get(),texture,layout,targetLevel,first*blockHeight);
        // The CPU cache can retire a buffer while its copy is still on the GPU.
        gpu.retire(prepared->resource);
        return true;
    }
    const auto upload=gpu.allocateUpload(std::size_t(pitch)*rows,D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    packUploadRows(upload.cpu,pitch,mip.view().data()+std::size_t(first)*copy.rowBytes,copy.rowBytes,rows);
    copy.layout.Offset=upload.offset;
    if (rows!=copy.rows)
        copy.layout.Footprint.Height=std::min(copy.layout.Footprint.Height-first*blockHeight,rows*blockHeight);
    recordTextureCopy(gpu,*upload.resource,texture,copy.layout,targetLevel,first*blockHeight);
    return false;
}
bool blockCompressed(const TextureMipSource& source) {
    return source.storageFormat==DXGI_FORMAT_BC1_TYPELESS ||
        source.storageFormat==DXGI_FORMAT_BC5_TYPELESS || source.storageFormat==DXGI_FORMAT_BC7_TYPELESS;
}
void uploadMip(Device& gpu,const TextureMipSource& source,int level,int top,ID3D12Resource& resource) {
    const auto subresource=static_cast<UINT>(level-top);
    const auto copy=rowsFor(gpu,resource,subresource);
    const auto& mip=source.levels[static_cast<std::size_t>(level)];
    // Submit as rows so a regular texture or sky cannot monopolize the startup upload arena.
    const UINT chunk=std::max(1u,UINT((2u*1024u*1024u)/copy.layout.Footprint.RowPitch));
    for (UINT row=0;row<copy.rows;row+=chunk)
        copyRows(gpu,mip,resource,subresource,copy,row,std::min(chunk,copy.rows-row),blockCompressed(source));
}
void uploadMipGroup(Device& gpu,const TextureMipSource& source,int first,int end,ID3D12Resource& resource,
                    std::span<const PreparedTextureUpload* const> prepared) {
    if (std::ranges::any_of(prepared,[](const auto* upload) { return upload!=nullptr; })) {
        for (int level=first;level<end;++level) {
            const auto target=static_cast<UINT>(level-first);
            // The worker has already queried and packed the full footprint.
            // Avoid repeating GetDesc/GetCopyableFootprints on the render thread.
            if (const auto* upload=prepared[target]) {
                recordTextureCopy(gpu,*upload->resource.Get(),resource,upload->layout,target,0u);
                gpu.retire(upload->resource);
            } else uploadMip(gpu,source,level,first,resource);
        }
        return;
    }
    if (end-first==1) {
        uploadMip(gpu,source,first,first,resource);
        return;
    }
    // The streamed texture cannot exceed the device's maximum mip count.
    constexpr std::size_t maxLevels=D3D12_REQ_MIP_LEVELS;
    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT,maxLevels> layouts{};
    std::array<UINT,maxLevels> rows{};
    std::array<UINT64,maxLevels> rowBytes{};
    UINT64 totalBytes=0;
    const auto description=resource.GetDesc();
    const auto count=static_cast<UINT>(end-first);
    gpu.device()->GetCopyableFootprints(&description,0,count,0,layouts.data(),rows.data(),rowBytes.data(),&totalBytes);
    const auto upload=gpu.allocateUpload(static_cast<std::size_t>(totalBytes),D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    for (UINT level=0;level<count;++level) {
        auto& layout=layouts[level];
        const auto& mip=source.levels[static_cast<std::size_t>(first)+level];
        packUploadRows(upload.cpu+static_cast<std::size_t>(layout.Offset),layout.Footprint.RowPitch,
            mip.view().data(),static_cast<std::size_t>(rowBytes[level]),rows[level]);
        layout.Offset+=upload.offset;
        recordTextureCopy(gpu,*upload.resource,resource,layout,level,0);
    }
}
void copyMipTail(Device& gpu,const Texture& old,ID3D12Resource& result,int oldTop,int newTop,int levels) {
    if (!old.resource) return;
    gpu.transition(old.resource.Get(),textureRead,D3D12_RESOURCE_STATE_COPY_SOURCE);
    auto* commands=gpu.commands();
    for (int level=std::max(newTop,oldTop);level<levels;++level) {
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource=old.resource.Get();
        from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        from.SubresourceIndex=static_cast<UINT>(level-oldTop);
        D3D12_TEXTURE_COPY_LOCATION into{};
        into.pResource=&result;
        into.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        into.SubresourceIndex=static_cast<UINT>(level-newTop);
        commands->CopyTextureRegion(&into,0,0,0,&from,nullptr);
    }
    gpu.transition(old.resource.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,textureRead);
}
Descriptor textureView(Device& gpu,ID3D12Resource& resource,DXGI_FORMAT format,unsigned mips,float minLod=0.f) {
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format=format;
    view.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels=mips;
    view.Texture2D.ResourceMinLODClamp=minLod;
    const auto descriptor=gpu.allocateSrv();
    gpu.device()->CreateShaderResourceView(&resource,&view,descriptor.cpu);
    return descriptor;
}
void retireTexture(Device& gpu,Texture& texture) {
    if (texture.rawSrv) gpu.retire({},texture.rawSrv);
    if (texture.resource || texture.srv) gpu.retire(std::move(texture.resource),texture.srv);
    texture={};
}
void updateTextureViews(Device& gpu,Texture& texture,const TextureMipSource& source,float minLod) {
    const auto count=texture.resource->GetDesc().MipLevels;
    const auto srv=textureView(gpu,*texture.resource.Get(),source.viewFormat,count,minLod);
    Descriptor rawSrv;
    try {
        if (source.rawFormat!=source.viewFormat)
            rawSrv=textureView(gpu,*texture.resource.Get(),source.rawFormat,count,minLod);
    } catch (...) {
        gpu.retire({},srv);
        throw;
    }
    // Keep the previous descriptor intact until commands that reference it have completed.
    if (texture.rawSrv) gpu.retire({},texture.rawSrv);
    if (texture.srv) gpu.retire({},texture.srv);
    texture.srv=srv;
    texture.rawSrv=rawSrv;
}
void publishTexture(Device& gpu,Texture& dst,ComPtr<ID3D12Resource> resource,const TextureMipSource& source,int top,
                    float minLod) {
    gpu.transition(resource.Get(),D3D12_RESOURCE_STATE_COPY_DEST,textureRead);
    Texture next;
    next.resource=std::move(resource);
    try {
        updateTextureViews(gpu,next,source,minLod);
    } catch (...) {
        retireTexture(gpu,next);
        throw;
    }
    const auto& mip=source.levels[static_cast<std::size_t>(top)];
    next.width=static_cast<int>(mip.width);
    next.height=static_cast<int>(mip.height);
    next.bytes=tailBytes(source,top);
    next.normalXY=source.storageFormat==DXGI_FORMAT_BC5_TYPELESS;
    retireTexture(gpu,dst);
    dst=std::move(next);
}
void finishImmediate(Device& gpu,Texture& result,TextureMipSource& source,int top) {
    auto texture=newTexture(gpu,source,top);
    try {
        for (int level=top;level<static_cast<int>(source.levels.size());++level)
            uploadMip(gpu,source,level,top,*texture.Get());
    } catch (...) {
        gpu.retire(std::move(texture));
        throw;
    }
    publishTexture(gpu,result,std::move(texture),source,top);
    source.residentTop=top;
}
int coarseTop(const TextureMipSource& source,int cap) {
    return mipForEdge(source,std::min(source.coarseEdge,cap));
}

std::vector<Mip> rgbaMips(int width,int height,std::span<const unsigned char> rgba,bool srgb) {
    std::vector<Mip> levels;
    levels.push_back({static_cast<unsigned>(width),static_cast<unsigned>(height),{rgba.begin(),rgba.end()}});
    while (width>1 || height>1) {
        const int nextWidth=std::max(1,width/2),nextHeight=std::max(1,height/2);
        auto bytes=detail::resizeRgba(levels.back().data,width,height,nextWidth,nextHeight,srgb);
        levels.push_back({static_cast<unsigned>(nextWidth),static_cast<unsigned>(nextHeight),std::move(bytes)});
        width=nextWidth;
        height=nextHeight;
    }
    return levels;
}
struct TextureFormats {
    DXGI_FORMAT storage,raw,srgb;
};
TextureFormats textureFormats(TextureBlocks format) {
    switch (format) {
    case TextureBlocks::BC1:
        return {DXGI_FORMAT_BC1_TYPELESS,DXGI_FORMAT_BC1_UNORM,DXGI_FORMAT_BC1_UNORM_SRGB};
    case TextureBlocks::BC5Normal:
        return {DXGI_FORMAT_BC5_TYPELESS,DXGI_FORMAT_BC5_UNORM,DXGI_FORMAT_BC5_UNORM};
    case TextureBlocks::BC7:
        return {DXGI_FORMAT_BC7_TYPELESS,DXGI_FORMAT_BC7_UNORM,DXGI_FORMAT_BC7_UNORM_SRGB};
    case TextureBlocks::None:
        return {DXGI_FORMAT_R8G8B8A8_TYPELESS,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB};
    }
    throw std::invalid_argument("Invalid texture block format");
}
TextureMipSource rgbaSource(std::vector<Mip> levels,bool srgb,TextureBlocks compression,int coarseEdge,bool staged) {
    const auto format=textureFormats(compression);
    return {std::move(levels),format.storage,srgb?format.srgb:format.raw,format.raw,coarseEdge,0,staged};
}
bool supportsMipTops(Device& gpu,int width,int height,int smallestEdge) {
    // Streaming can promote any eligible mip to the top level of its own resource.
    while (width%4==0 && height%4==0) {
        if (std::max(width,height)<=smallestEdge) return true;
        width=std::max(1,width/2);
        height=std::max(1,height/2);
    }
    D3D12_FEATURE_DATA_D3D12_OPTIONS8 options{};
    return SUCCEEDED(gpu.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS8,&options,sizeof(options))) &&
        options.UnalignedBlockTexturesSupported;
}

} // namespace dx12

using namespace dx12;

TextureId Renderer::createTexture(int width,int height,std::span<const unsigned char> rgba,bool srgb) {
    if (width<=0 || height<=0 || width>16384 || height>16384 || std::size_t(width)*std::size_t(height)*4!=rgba.size() ||
        rgba.size()>256u*1024u*1024u) throw std::invalid_argument("Invalid bounded RGBA texture");
    const TextureId id{impl->nextTexture++};
    if (impl->observer) impl->observer->textureCreated(id,width,height,rgba,srgb);
    Texture texture;
    const int cap=std::max(1,impl->caps.maxTextureSize);
    auto source=rgbaSource(rgbaMips(width,height,rgba,srgb),srgb,TextureBlocks::None,cap,false);
    finishImmediate(impl->gpu,texture,source,mipForEdge(source,cap));
    impl->textures.emplace(id.value,std::move(texture));
    return id;
}
TextureId Renderer::createUiAtlas(int width,int height) {
    auto& i=*impl;
    const int limit=std::min(i.caps.maxTextureSize,4096);
    if (width<=0 || height<=0 || width>limit || height>limit)
        throw std::invalid_argument("Invalid UI atlas dimensions");
    const auto source=rgbaSource({Mip{static_cast<unsigned>(width),static_cast<unsigned>(height),{}}},
        false,TextureBlocks::None,std::max(width,height),false);
    auto resource=newTexture(i.gpu,source,0);
    Texture atlas;
    publishTexture(i.gpu,atlas,std::move(resource),source,0);
    atlas.uiAtlas=true;
    atlas.bytes=std::size_t(width)*std::size_t(height)*4u;
    const TextureId id{i.nextTexture++};
    i.textures.emplace(id.value,std::move(atlas));
    return id;
}
void Renderer::uploadUiRegion(TextureId id,int x,int y,int width,int height,std::span<const unsigned char> rgba) {
    auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end() || !found->second.uiAtlas)
        throw std::invalid_argument("Invalid UI atlas");
    const auto& atlas=found->second;
    if (x<0 || y<0 || width<=0 || height<=0 || width>atlas.width-x || height>atlas.height-y ||
        rgba.size()!=std::size_t(width)*std::size_t(height)*4u)
        throw std::invalid_argument("Invalid UI atlas region");
    constexpr UINT align=D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
    const UINT rowBytes=static_cast<UINT>(width)*4u;
    const UINT pitch=(rowBytes+align-1u)&~(align-1u);
    const auto upload=i.gpu.allocateUpload(std::size_t(pitch)*std::size_t(height),
        D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    packUploadRows(upload.cpu,pitch,rgba.data(),rowBytes,static_cast<UINT>(height));
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource=upload.resource;
    from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint={upload.offset,{DXGI_FORMAT_R8G8B8A8_UNORM,static_cast<UINT>(width),
        static_cast<UINT>(height),1u,pitch}};
    D3D12_TEXTURE_COPY_LOCATION into{};
    into.pResource=atlas.resource.Get();
    into.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    into.SubresourceIndex=0;
    i.gpu.transition(atlas.resource.Get(),textureRead,D3D12_RESOURCE_STATE_COPY_DEST);
    i.gpu.commands()->CopyTextureRegion(&into,static_cast<UINT>(x),static_cast<UINT>(y),0,&from,nullptr);
    i.gpu.transition(atlas.resource.Get(),D3D12_RESOURCE_STATE_COPY_DEST,textureRead);
}
TextureId Renderer::stageTexture(int width,int height,std::span<const unsigned char> rgba,bool srgb,bool compressed,int coarseEdge) {
    return stageTexture(width,height,rgba,srgb,compressed?TextureBlocks::BC1:TextureBlocks::None,coarseEdge);
}
TextureId Renderer::stageTexture(int width,int height,std::span<const unsigned char> rgba,bool srgb,
                                 TextureBlocks compression,int coarseEdge) {
    if (width<=0 || height<=0 || width>4096 || height>4096 || std::size_t(width)*std::size_t(height)*4!=rgba.size())
        throw std::invalid_argument("Invalid staged texture dimensions");
    auto levels=rgbaMips(width,height,rgba,srgb);
    PreparedMipChain raw;
    raw.reserve(levels.size());
    for (auto& level:levels) raw.push_back(std::move(level.data));
    return stageTextureMips(width,height,std::move(raw),srgb,compression,coarseEdge);
}
TextureId Renderer::stageTextureMips(int width,int height,PreparedMipChain levels,bool srgb,bool compressed,
                                     int coarseEdge,PreparedMipChain prepared) {
    return stageTextureMips(width,height,std::move(levels),srgb,compressed?TextureBlocks::BC1:TextureBlocks::None,
        coarseEdge,std::move(prepared));
}
TextureId Renderer::stageTextureMips(int width,int height,PreparedMipChain levels,bool srgb,TextureBlocks compression,
                                     int coarseEdge,PreparedMipChain prepared) {
    return consumeTextureMips(width,height,levels,srgb,compression,coarseEdge,prepared);
}
TextureId Renderer::consumeTextureMips(int width,int height,PreparedMipChain& levels,bool srgb,TextureBlocks compression,
                                       int coarseEdge,PreparedMipChain& prepared) {
    detail::validateTextureMipChain(width,height,levels,srgb,compression,coarseEdge,prepared);
    compression=detail::compatibleTextureBlocks(compression,levels,prepared);
    const TextureId id{impl->nextTexture++};
    const int cap=std::min(impl->caps.maxTextureSize,textureEdgeLimit(impl->report.effective.textureQuality));
    if (compression==TextureBlocks::BC1) {
        const int coarse=std::min({coarseEdge,cap,64});
        int w=width,h=height;
        while (std::max(w,h)>coarse) { w=std::max(1,w/2); h=std::max(1,h/2); }
        if (!std::has_single_bit(unsigned(width)) || !std::has_single_bit(unsigned(height)) || w<4 || h<4)
            compression=TextureBlocks::None;
    } else if (compression!=TextureBlocks::None &&
        !supportsMipTops(impl->gpu,width,height,std::min({coarseEdge,cap,32}))) compression=TextureBlocks::None;
    if (levels.empty() && compression==TextureBlocks::None)
        levels=detail::decompressPreparedBc7Mips(width,height,prepared);
    if (impl->observer) {
        if (levels.empty())
            impl->observer->textureCreated(id,width,height,detail::decompressPreparedBc7(width,height,prepared.front()),srgb);
        else impl->observer->textureCreated(id,width,height,levels.front(),srgb);
    }
    const auto count=levels.empty()?prepared.size():levels.size();
    std::vector<Mip> mips;
    mips.reserve(count);
    int w=width,h=height;
    for (std::size_t level=0;level<count;++level) {
        auto data=compression==TextureBlocks::None?std::move(levels[level]):
            prepared.empty()?compressTextureBlocks(compression,w,h,levels[level]):std::move(prepared[level]);
        Mip mip{static_cast<unsigned>(w),static_cast<unsigned>(h),std::move(data)};
        assets(*impl).mipCache.stage(mip.backing,mip.data,std::max(w,h),cap);
        mips.push_back(std::move(mip));
        w=std::max(1,w/2);
        h=std::max(1,h/2);
    }
    auto source=rgbaSource(std::move(mips),srgb,compression,coarseEdge,true);
    Texture texture;
    finishImmediate(impl->gpu,texture,source,coarseTop(source,cap));
    assets(*impl).textures.emplace(id.value,std::move(source));
    impl->textures.emplace(id.value,std::move(texture));
    return id;
}
void Renderer::requestTexture(TextureId id,int edgePixels,float distanceMetres) {
    requestTexture(id,edgePixels,distanceMetres,TexturePriority::Visible);
}
void Renderer::requestTexture(TextureId id,int edgePixels,float distanceMetres,TexturePriority priority) {
    if (inspection_.stage<InspectionStage::Surface) return;
    auto& a=assets(*impl);
    const auto it=a.textures.find(id.value);
    if (it==a.textures.end()) return;
    if (!std::isfinite(distanceMetres) || distanceMetres<0.f) throw std::invalid_argument("Invalid texture streaming distance");
    auto& source=it->second;
    const int cap=std::min(impl->caps.maxTextureSize,textureEdgeLimit(impl->report.effective.textureQuality));
    const int next=mipForEdge(source,std::min(cap,std::max(32,edgePixels)));
    const bool promote=priority==TexturePriority::Visible &&
        (source.demand.frame!=a.frame || source.demand.priority==TexturePriority::LookAhead ||
         next<source.demand.level || distanceMetres<source.demand.distance);
    if (source.demand.request(a.frame,next,source.residentTop,distanceMetres,priority))
        a.textureRequests.push_back(id.value);
    // A speculative request may already own the queue slot. Promote its CPU
    // job as soon as the material is visible without adding a duplicate copy.
    if ((promote || priority==TexturePriority::LookAhead) && next<source.residentTop &&
        source.demand.priority==priority)
        prepareTexture(id,edgePixels,source.demand.distance,priority);
}
void Renderer::prepareTexture(TextureId id,int edgePixels,float distanceMetres,TexturePriority priority) {
    if (inspection_.stage<InspectionStage::Surface) return;
    auto& a=assets(*impl);
    const auto found=a.textures.find(id.value);
    if (found==a.textures.end()) return;
    if (!std::isfinite(distanceMetres) || distanceMetres<0.f)
        throw std::invalid_argument("Invalid texture preparation distance");
    const auto& source=found->second;
    const int cap=std::min(impl->caps.maxTextureSize,textureEdgeLimit(impl->report.effective.textureQuality));
    const int goal=mipForEdge(source,std::min(cap,std::max(32,edgePixels)));
    unsigned jobsLeft=2;
    for (int level=source.residentTop-1;level>=goal && jobsLeft;--level) {
        const auto& mip=source.levels[static_cast<std::size_t>(level)];
        if (mip.view().size()<16u*1024u) continue;
        --jobsLeft;
        const auto rows=blockCompressed(source)?(mip.height+3u)/4u:mip.height;
        const auto pitch=std::size_t(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        const auto stride=(mip.view().size()/rows+pitch-1u)&~(pitch-1u);
        const auto alignment=std::size_t(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT);
        const auto bytes=(stride*rows+alignment-1u)&~(alignment-1u);
        a.preparedTextures.stage(id.value,level,a.frame,bytes,distanceMetres,priority==TexturePriority::Visible,
            [device=ComPtr<ID3D12Device>(impl->gpu.device()),pixels=source.pixels,format=source.storageFormat,level] {
                return prepareUpload(*device.Get(),(*pixels)[static_cast<std::size_t>(level)],format);
            });
    }
}
bool Renderer::textureMipReady(TextureId id,int edgePixels) const {
    const auto& i=*impl;
    if (!i.resourceState) return true;
    const auto& a=*i.resourceState;
    const auto it=a.textures.find(id.value);
    if (it==a.textures.end()) return true;
    const int cap=std::min(i.caps.maxTextureSize,textureEdgeLimit(i.report.effective.textureQuality));
    const int top=mipForEdge(it->second,std::min(cap,std::max(32,edgePixels)));
    return it->second.residentTop<=top;
}
ResourceFootprint Renderer::textureFootprint(TextureId id) const {
    const auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end()) return {};
    const auto resident=found->second.bytes;
    if (i.resourceState) {
        const auto& staged=i.resourceState->textures;
        if (const auto mip=staged.find(id.value);mip!=staged.end() && mip->second.staged) {
            const int cap=std::min(i.caps.maxTextureSize,textureEdgeLimit(i.report.effective.textureQuality));
            return {resident,tailBytes(mip->second,mipForEdge(mip->second,cap))};
        }
    }
    return {resident,resident};
}
void Renderer::destroyTexture(TextureId id) {
    auto& a=assets(*impl);
    a.preparedTextures.remove(id.value);
    for (auto& pending:a.pendingTextures) if (pending && pending->id==id.value) {
        impl->gpu.retire(std::move(pending->resource));
        pending.reset();
    }
    a.textures.erase(id.value);
    if (const auto it=impl->textures.find(id.value);it!=impl->textures.end()) {
        retireTexture(impl->gpu,it->second);
        impl->textures.erase(it);
    }
}
std::pair<int,int> Renderer::textureDimensions(TextureId id) const {
    if (const auto it=impl->textures.find(id.value);it!=impl->textures.end()) return {it->second.width,it->second.height};
    return {};
}
TextureId Renderer::Impl::addRenderTexture(ComPtr<ID3D12Resource> resource,int width,int height,DXGI_FORMAT format) {
    if (!resource || width<=0 || height<=0) throw std::invalid_argument("Invalid rendered texture");
    const TextureId id{nextTexture++};
    Texture texture;
    texture.resource=std::move(resource);
    texture.width=width; texture.height=height;
    texture.bytes=std::size_t(width)*std::size_t(height)*4;
    texture.srv=textureView(gpu,*texture.resource.Get(),format,texture.resource->GetDesc().MipLevels);
    textures.emplace(id.value,std::move(texture));
    return id;
}
VirtualTextureId Renderer::stageVirtualTexture(int,std::array<PreparedMipChain,3>&&) { return {}; }
void Renderer::destroyVirtualTexture(VirtualTextureId) {}

} // namespace rf::gfx
