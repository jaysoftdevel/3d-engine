#include "internal.hpp"

#include <bit>
#include <stdexcept>

namespace rf::gfx {
using namespace vl;
namespace {
constexpr int pageEdge=64, border=4, slotEdge=pageEdge+2*border, tableEdge=128;
constexpr int tailEdge=32, tailBorder=2;
constexpr std::array<std::array<int,2>,6> tailOffsets{{
    {0,0},{36,0},{56,0},{36,20},{44,20},{50,20}
}};
constexpr GLenum pageFeedbackFormat=0x8236, redInteger=0x8D94, unsignedInt=0x1405, pixelPack=0x88EB;
constexpr unsigned requestLifetime=12, pagesPerFrame=6, feedbackInterval=3;
}

void Renderer::Impl::initVirtualCache() {
    if (vt.table) return;
    vt.columns=16;
    vt.rows=std::min(24,caps.maxTextureSize/(slotEdge*2));
    vt.slots.resize(vt.columns*vt.rows);
    vt.pages.resize(tableEdge*tableEdge);
    vt.readback.resize(vt.pages.size());
    for (auto& map:vt.uploadScratch) map.resize(slotEdge*slotEdge*4);
    const int width=vt.columns*slotEdge,height=vt.rows*slotEdge;
    vt.color=texture(width,height,0x8C43,GL_RGBA,GL_UNSIGNED_BYTE);
    vt.data=texture(width,height*2,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE);
    vt.table=texture(tableEdge,tableEdge,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE,vt.readback.data());
    for (auto& feedback:vt.feedback) {
        feedback.image=texture(tableEdge,tableEdge,pageFeedbackFormat,redInteger,unsignedInt);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2600);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,0x2600);
        gl.GenBuffers(1,&feedback.buffer);
        gl.BindBuffer(pixelPack,feedback.buffer);
        gl.BufferData(pixelPack,vt.readback.size()*sizeof(unsigned),nullptr,0x88E1);
    }
    gl.BindBuffer(pixelPack,0);
}

void Renderer::Impl::releaseVirtualCache() {
    if (!vt.table) return;
    for (auto& feedback:vt.feedback) {
        if (feedback.fence) gl.DeleteSync(feedback.fence);
        gl.DeleteTextures(1,&feedback.image);
        gl.DeleteBuffers(1,&feedback.buffer);
    }
    for (unsigned id:{vt.color,vt.data,vt.table}) gl.DeleteTextures(1,&id);
    vt={};
}

void Renderer::Impl::setVirtualPage(unsigned entry,unsigned slot) {
    const std::array<unsigned char,4> color{static_cast<unsigned char>(slot),
        static_cast<unsigned char>(slot>>8),0,255};
    gl.BindTexture(GL_TEXTURE_2D,vt.table);
    gl.TexSubImage2D(GL_TEXTURE_2D,0,int(entry%tableEdge),int(entry/tableEdge),1,1,
                     GL_RGBA,GL_UNSIGNED_BYTE,color.data());
}

void Renderer::Impl::uploadVirtualPage(const VirtualSource& source,unsigned slot,const VirtualPage* page) {
    const auto copyRegion=[&](int level,int left,int top,int edge,int gutter,int x,int y) {
        const int width=source.edge>>level;
        for (int row=-gutter;row<edge+gutter;++row) {
            const int sy=(top+row+width)%width;
            for (int col=-gutter;col<edge+gutter;++col) {
                const int sx=(left+col+width)%width;
                const auto from=(sy*width+sx)*4;
                const auto to=((y+row+gutter)*slotEdge+x+col+gutter)*4;
                for (unsigned channel=0;channel<source.maps.size();++channel)
                    std::copy_n(source.maps[channel][level].data()+from,4,vt.uploadScratch[channel].data()+to);
            }
        }
    };
    if (page) copyRegion(page->mip,page->x*pageEdge,page->y*pageEdge,pageEdge,border,0,0);
    else {
        for (unsigned level=0;level<tailOffsets.size();++level) {
            const auto [x,y]=tailOffsets[level];
            copyRegion(source.tailMip+int(level),0,0,tailEdge>>level,tailBorder,x,y);
        }
    }
    const int left=int(slot%vt.columns)*slotEdge,top=int(slot/vt.columns)*slotEdge;
    for (unsigned i=0;i<vt.uploadScratch.size();++i) {
        gl.BindTexture(GL_TEXTURE_2D,i==0?vt.color:vt.data);
        const int y=top+(i==2?vt.rows*slotEdge:0);
        gl.TexSubImage2D(GL_TEXTURE_2D,0,left,y,slotEdge,slotEdge,GL_RGBA,GL_UNSIGNED_BYTE,
                         vt.uploadScratch[i].data());
    }
}

VirtualTextureId Renderer::stageVirtualTexture(int edge,std::array<PreparedMipChain,3>&& maps) {
    auto& i=*impl;
    if (!i.caps.gpuVirtualTexturing) return {};
    if (edge<pageEdge || edge>4096 || !std::has_single_bit(unsigned(edge)))
        throw std::invalid_argument("Invalid virtual texture edge");
    const int levels=std::bit_width(unsigned(edge));
    for (const auto& map:maps) {
        if (int(map.size())!=levels) throw std::invalid_argument("Incomplete virtual texture mip chain");
        for (int mip=0;mip<levels;++mip) {
            const auto width=std::size_t(edge>>mip);
            if (map[mip].size()!=width*width*4) throw std::invalid_argument("Invalid virtual texture mip size");
        }
    }
    i.initVirtualCache();
    auto& cache=i.vt;
    const auto freeSlot=std::find(cache.slots.begin(),cache.slots.end(),0);
    if (freeSlot==cache.slots.end()) throw std::invalid_argument("Virtual mip tail limit reached");
    const auto slot=unsigned(freeSlot-cache.slots.begin());
    const int side=edge/pageEdge;
    const unsigned count=unsigned((4*side*side-1)/3);
    const auto available=std::search_n(cache.pages.begin()+1,cache.pages.end(),count,Impl::VirtualPage{},
        [](const auto& page,const auto&) { return page.source==0; });
    if (available==cache.pages.end()) throw std::invalid_argument("Virtual page table limit reached");
    const auto start=unsigned(available-cache.pages.begin());
    const auto id=cache.nextSource++;
    const int tailMip=levels-6;
    auto& source=cache.sources.emplace(id,Impl::VirtualSource{std::move(maps),start,count,slot,i.frameIndex,
                                                              edge,tailMip}).first->second;
    *freeSlot=-1;
    i.uploadVirtualPage(source,slot,nullptr);
    auto entry=available;
    for (int mip=0;mip<tailMip;++mip) {
        const int width=side>>mip;
        for (int y=0;y<width;++y)
            for (int x=0;x<width;++x) *entry++={id,0,0,0,mip,x,y};
    }
    return {id};
}

void Renderer::destroyVirtualTexture(VirtualTextureId id) {
    auto& i=*impl;
    auto& vt=i.vt;
    const auto found=vt.sources.find(id.value);
    if (found==vt.sources.end()) return;
    const auto& source=found->second;
    vt.slots[source.tailSlot]=0;
    for (auto page=source.first;page<source.first+source.pageCount;++page) {
        if (vt.pages[page].slot) {
            vt.slots[vt.pages[page].slot-1]=0;
            i.setVirtualPage(page,0);
        }
        vt.pages[page]={};
    }
    vt.sources.erase(found);
    if (vt.sources.empty()) i.releaseVirtualCache();
}

void Renderer::Impl::streamVirtualTextures() {
    if (!vt.table) return;
    stats.virtualTextureBytes=vt.slots.size()*slotEdge*slotEdge*3*4+
        vt.pages.size()*4*(1+2*vt.feedback.size());
    const int quality=textureEdgeLimit(settings().textureQuality);
    for (auto& feedback:vt.feedback) {
        if (!feedback.fence) continue;
        const auto wait=gl.ClientWaitSync(feedback.fence,1,0);
        if (wait==0x911B) continue; // GL_TIMEOUT_EXPIRED: keep driving.
        gl.DeleteSync(feedback.fence);
        feedback.fence=nullptr;
        if (wait==0x911D || frameIndex-feedback.frame>requestLifetime || quality<=tailEdge*2) continue;
        gl.BindBuffer(pixelPack,feedback.buffer);
        gl.GetBufferSubData(pixelPack,0,vt.readback.size()*sizeof(unsigned),vt.readback.data());
        gl.BindBuffer(pixelPack,0);
        for (unsigned entry=1;entry<vt.pages.size();++entry) {
            const auto importance=vt.readback[entry];
            auto& page=vt.pages[entry];
            if (!importance || !page.source || feedback.frame<vt.sources.at(page.source).createdAt ||
                (page.importance && feedback.frame<page.requestedAt)) continue;
            page.requestedAt=feedback.frame;
            page.importance=importance;
            ++stats.virtualPageRequests;
        }
    }
    std::vector<unsigned> requested;
    for (unsigned entry=1;entry<vt.pages.size();++entry) {
        const auto& page=vt.pages[entry];
        if (page.slot) ++stats.virtualPages;
        else if (page.importance && frameIndex-page.requestedAt<=requestLifetime &&
            (vt.sources.at(page.source).edge>>page.mip)<=quality) requested.push_back(entry);
    }
    const auto compare=[&](unsigned a,unsigned b) {
        const auto& x=vt.pages[a]; const auto& y=vt.pages[b];
        // New feedback wins over a view the car has already passed.
        return std::pair{x.requestedAt,x.importance}>std::pair{y.requestedAt,y.importance};
    };
    const auto end=requested.begin()+std::min(std::size_t(pagesPerFrame),requested.size());
    std::partial_sort(requested.begin(),end,requested.end(),compare);
    for (auto request=requested.begin();request!=end;++request) {
        auto slot=vt.slots.size();
        for (std::size_t i=0;i<vt.slots.size();++i) {
            const int old=vt.slots[i];
            if (old==0) { slot=i; break; }
            if (old>0 && frameIndex-vt.pages[old].requestedAt>=feedbackInterval*3 &&
                (slot==vt.slots.size() || vt.pages[old].requestedAt<vt.pages[vt.slots[slot]].requestedAt)) slot=i;
        }
        if (slot==vt.slots.size()) break;
        if (const int old=vt.slots[slot];old>0) {
            setVirtualPage(unsigned(old),0);
            vt.pages[old].slot=0;
            --stats.virtualPages;
        }
        auto& page=vt.pages[*request];
        uploadVirtualPage(vt.sources.at(page.source),unsigned(slot),&page);
        page.slot=unsigned(slot+1);
        vt.slots[slot]=int(*request);
        setVirtualPage(*request,page.slot);
        ++stats.virtualPages;
        ++stats.virtualPageUploads;
        stats.mipUploadBytes+=slotEdge*slotEdge*3*4;
    }
}

void Renderer::Impl::beginVirtualFeedback() {
    if (!vt.table || frameIndex%feedbackInterval || compactScene ||
        textureEdgeLimit(settings().textureQuality)<=pageEdge ||
        std::none_of(commands.begin(),commands.end(),[](const Draw& draw) { return draw.material.virtualTexture.value; }))
        return;
    for (unsigned n=0;n<vt.feedback.size();++n) {
        auto& feedback=vt.feedback[n];
        if (feedback.fence) continue;
        vt.recording=int(n);
        feedback.frame=frameIndex;
        std::fill(vt.readback.begin(),vt.readback.end(),0u);
        gl.BindTexture(GL_TEXTURE_2D,feedback.image);
        gl.TexSubImage2D(GL_TEXTURE_2D,0,0,0,tableEdge,tableEdge,redInteger,unsignedInt,vt.readback.data());
        gl.BindImageTexture(0,feedback.image,0,0,0,0x88BA,pageFeedbackFormat);
        return;
    }
}

void Renderer::Impl::endVirtualFeedback() {
    if (vt.recording<0) return;
    auto& feedback=vt.feedback[vt.recording];
    gl.ImageMemoryBarrier(0x00000100 | 0x00000020); // texture update and shader image access
    gl.BindBuffer(pixelPack,feedback.buffer);
    gl.BindTexture(GL_TEXTURE_2D,feedback.image);
    gl.GetTexImage(GL_TEXTURE_2D,0,redInteger,unsignedInt,nullptr);
    gl.BindBuffer(pixelPack,0);
    feedback.fence=gl.FenceSync(0x9117,0);
    vt.recording=-1;
}

void Renderer::Impl::bindVirtualMaterial(unsigned p,const Material& material) {
    const auto& source=vt.sources.at(material.virtualTexture.value);
    integer(p,"vtOffset",int(source.first));
    integer(p,"vtSide",source.edge/pageEdge);
    integer(p,"vtTail",int(source.tailSlot));
    integer(p,"vtTailMip",source.tailMip);
    const auto quality=unsigned(textureEdgeLimit(settings().textureQuality));
    integer(p,"vtMinMip",std::max(0,int(std::bit_width(unsigned(source.edge)))-int(std::bit_width(quality))));
    sampler(p,"albedoMap",vt.color,0);
    sampler(p,"normalMap",vt.data,1);
    sampler(p,"ormMap",vt.table,2);
}
}
