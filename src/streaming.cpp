#include "internal.hpp"

#include <stdexcept>

namespace rf::gfx {
using namespace vl;
void validateMesh(std::span<const Vertex>);
void validateIndexedMesh(std::span<const Vertex>,std::span<const unsigned>);
void observeIndexedMesh(SceneObserver&,MeshId,std::span<const Vertex>,std::span<const unsigned>);

namespace {
using RGB=std::array<int,3>;
constexpr std::size_t meshBudget=3u*1024u*1024u;
constexpr std::size_t meshLimit=96u*1024u*1024u;
constexpr std::size_t mipBudget=512u*1024u;
constexpr unsigned retainFrames=160;

unsigned rgb565(RGB rgb) {
    return (unsigned(rgb[0]*31+127)/255u)<<11 |
           (unsigned(rgb[1]*63+127)/255u)<<5 |
           (unsigned(rgb[2]*31+127)/255u);
}
RGB expand565(unsigned value) {
    return {int(value>>11)*255/31,int((value>>5)&63)*255/63,int(value&31)*255/31};
}
std::vector<unsigned char> bc1Blocks(int width,int height,std::span<const unsigned char> pixels) {
    std::vector<unsigned char> output;
    output.reserve(std::size_t((width+3)/4)*((height+3)/4)*8);
    const auto luma=[](RGB rgb) { return rgb[0]*3+rgb[1]*6+rgb[2]; };
    for (int y=0;y<height;y+=4) {
        for (int x=0;x<width;x+=4) {
            std::array<RGB,16> block;
            for (int i=0;i<16;++i) {
                const auto at=4*(std::size_t(std::min(height-1,y+i/4))*width+std::min(width-1,x+i%4));
                block[i]={pixels[at],pixels[at+1],pixels[at+2]};
            }
            const auto [dark,light]=std::minmax_element(block.begin(),block.end(),
                [&](RGB a,RGB b){return luma(a)<luma(b);});
            unsigned high=rgb565(*light),low=rgb565(*dark);
            if (high<low) std::swap(high,low);
            if (high==low) {
                if (low==0) ++high;
                else --low;
            }
            std::array<RGB,4> palette{expand565(high),expand565(low),{},{}};
            for (int c=0;c<3;++c) {
                palette[2][c]=(2*palette[0][c]+palette[1][c])/3;
                palette[3][c]=(palette[0][c]+2*palette[1][c])/3;
            }
            std::uint32_t selectors=0;
            for (unsigned i=0;i<block.size();++i) {
                int best=std::numeric_limits<int>::max();
                unsigned choice=0;
                for (unsigned j=0;j<palette.size();++j) {
                    const int r=block[i][0]-palette[j][0],g=block[i][1]-palette[j][1],b=block[i][2]-palette[j][2];
                    const int error=2*r*r+4*g*g+b*b;
                    if (error<best) { best=error; choice=j; }
                }
                selectors|=choice<<(2*i);
            }
            for (unsigned value:{high,low}) {
                output.push_back(static_cast<unsigned char>(value));
                output.push_back(static_cast<unsigned char>(value>>8));
            }
            for (int byte=0;byte<4;++byte)
                output.push_back(static_cast<unsigned char>(selectors>>(byte*8)));
        }
    }
    return output;
}

std::vector<unsigned char> halve(int w,int h,std::span<const unsigned char> pixels,bool srgb) {
    const int width=std::max(1,w/2),height=std::max(1,h/2);
    std::vector<unsigned char> reduced(std::size_t(width)*height*4,255);
    for (int y=0;y<height;++y) for (int x=0;x<width;++x) {
        const int left=x*w/width,right=(x+1)*w/width,top=y*h/height,bottom=(y+1)*h/height;
        const auto to=(std::size_t(y)*width+x)*4;
        for (int c=0;c<4;++c) {
            const bool gamma=srgb && c<3;
            unsigned sum=0;
            for (int sy=top;sy<bottom;++sy) for (int sx=left;sx<right;++sx) {
                const unsigned p=pixels[(std::size_t(sy)*w+sx)*4+c];
                sum+=gamma?p*p:p;
            }
            const double mean=double(sum)/((bottom-top)*(right-left));
            reduced[to+c]=static_cast<unsigned char>(std::lround(gamma?std::sqrt(mean):mean));
        }
    }
    return reduced;
}
}

MeshId Renderer::stageMesh(std::vector<Vertex> vertices) {
    validateMesh(vertices);
    if (vertices.size()*sizeof(Vertex)>meshBudget)
        throw std::invalid_argument("Divide staged meshes into batches of at most 3 MiB");
    const MeshId id{impl->nextMesh++};
    if (impl->observer) impl->observer->meshCreated(id,vertices);
    impl->stagedMeshes.emplace(id.value,Impl::StreamMesh{std::move(vertices),{}});
    return id;
}

MeshId Renderer::stageIndexedMesh(std::vector<Vertex> vertices,std::vector<unsigned> triangles) {
    validateIndexedMesh(vertices,triangles);
    Impl::StreamMesh source{std::move(vertices),std::move(triangles)};
    if (source.bytes()>meshBudget)
        throw std::invalid_argument("Divide staged indexed meshes into batches of at most 3 MiB");
    const MeshId id{impl->nextMesh++};
    if (impl->observer) observeIndexedMesh(*impl->observer,id,source.vertices,source.indices);
    impl->stagedMeshes.emplace(id.value,std::move(source));
    return id;
}

bool Renderer::requestMesh(MeshId id,float distanceMetres) {
    auto& i=*impl;
    if (auto it=i.stagedMeshes.find(id.value);it!=i.stagedMeshes.end()) {
        if (!std::isfinite(distanceMetres) || distanceMetres<0.f)
            throw std::invalid_argument("Invalid mesh streaming distance");
        auto& source=it->second;
        if (!source.requested || source.requestedFrame!=i.frameIndex) {
            source.requested=true;
            source.requestedFrame=i.frameIndex;
            source.distance=distanceMetres;
            i.meshRequests.push_back(id.value);
        } else source.distance=std::min(distanceMetres,source.distance);
    }
    return i.meshes.contains(id.value);
}

TextureId Renderer::stageTexture(int w,int h,std::span<const unsigned char> rgba,bool srgb,bool compress,int coarseEdge) {
    if (w<=0 || h<=0 || w>4096 || h>4096 || std::size_t(w)*h*4!=rgba.size())
        throw std::invalid_argument("Invalid staged texture dimensions");
    std::vector<std::vector<unsigned char>> levels;
    levels.emplace_back(rgba.begin(),rgba.end());
    for (int width=w,height=h;width>1 || height>1;) {
        auto lower=halve(width,height,levels.back(),srgb);
        width=std::max(1,width/2);
        height=std::max(1,height/2);
        levels.push_back(std::move(lower));
    }
    return stageTextureMips(w,h,std::move(levels),srgb,compress,coarseEdge);
}

TextureId Renderer::stageTextureMips(int w,int h,std::vector<std::vector<unsigned char>> levels,
                                      bool srgb,bool compress,int coarseEdge) {
    if (w<=0 || h<=0 || w>4096 || h>4096 || levels.empty())
        throw std::invalid_argument("Invalid prepared texture dimensions");
    if (coarseEdge<1 || coarseEdge>4096)
        throw std::invalid_argument("Invalid staged texture coarse edge");
    auto& i=*impl;
    GpuTexture texture;
    texture.width=w;
    texture.height=h;
    texture.srgb=srgb;
    texture.coarseEdge=coarseEdge;
    if (compress && i.bc1 && (!srgb || i.bc1Srgb)) texture.compression=srgb?0x8C4C:0x83F0;
    int width=w,height=h;
    for (const auto& pixels:levels) {
        if (std::size_t(width)*height*4!=pixels.size())
            throw std::invalid_argument("Incorrect prepared mip size");
        if (compress)
            for (std::size_t alpha=3;alpha<pixels.size();alpha+=4)
                if (pixels[alpha]!=255) throw std::invalid_argument("Compressed staged textures require opaque texels");
        if (width==1 && height==1 && &pixels!=&levels.back())
            throw std::invalid_argument("Too many prepared mip levels");
        width=std::max(1,width/2);
        height=std::max(1,height/2);
    }
    if (levels.back().size()!=4)
        throw std::invalid_argument("Prepared texture must include its 1x1 mip");
    for (unsigned c=0;c<4;++c) texture.average[c]=float(levels.back()[c])/255.f;
    texture.averageReady=true;
    const TextureId id{i.nextTexture++};
    if (i.observer) i.observer->textureCreated(id,w,h,levels.front(),srgb);
    for (auto& pixels:levels) {
        auto data=texture.compression?bc1Blocks(w,h,pixels):std::move(pixels);
        texture.mips.push_back({w,h,std::move(data)});
        w=std::max(1,w/2);
        h=std::max(1,h/2);
    }
    i.refreshStreamTexture(texture);
    i.textures.emplace(id.value,std::move(texture));
    return id;
}

int Renderer::Impl::textureMip(const GpuTexture& t,int edge) const {
    edge=std::clamp(edge,1,std::min(caps.maxTextureSize,textureEdgeLimit(settings().textureQuality)));
    int level=0;
    for (const auto& mip:t.mips) {
        if (std::max(mip.width,mip.height)<=edge) return level;
        ++level;
    }
    return level-1;
}

void Renderer::requestTexture(TextureId id,int edgePixels,float distanceMetres) {
    auto& i=*impl;
    const auto found=i.textures.find(id.value);
    if (found==i.textures.end() || found->second.mips.empty()) return;
    if (!std::isfinite(distanceMetres) || distanceMetres<0)
        throw std::invalid_argument("Invalid texture streaming distance");
    auto& t=found->second;
    const int level=i.textureMip(t,std::max(edgePixels,32));
    t.lastRequested=i.frameIndex;
    if (t.residentMip<=level) return;
    if (t.requestedMip<0) {
        i.textureRequests.push_back(id.value);
        t.requestDistance=distanceMetres;
    } else t.requestDistance=std::min(t.requestDistance,distanceMetres);
    t.requestedMip=t.requestedMip<0?level:std::min(level,t.requestedMip);
}

void Renderer::Impl::uploadMip(GpuTexture& t,int level) {
    const auto& mip=t.mips[level];
    gl.BindTexture(GL_TEXTURE_2D,t.object);
    if (t.compression)
        gl.CompressedTexImage2D(GL_TEXTURE_2D,level,t.compression,mip.width,mip.height,0,
            static_cast<int>(mip.bytes.size()),mip.bytes.data());
    else
        gl.TexImage2D(GL_TEXTURE_2D,level,t.srgb?0x8C43:GL_RGBA8,mip.width,mip.height,0,
            GL_RGBA,GL_UNSIGNED_BYTE,mip.bytes.data());
    stats.mipUploadBytes+=mip.bytes.size();
    publishMip(t,level);
}
void Renderer::Impl::publishMip(GpuTexture& t,int level) {
    const auto& mip=t.mips[level];
    gl.TexParameteri(GL_TEXTURE_2D,0x813C,level);
    t.residentMip=level;
    t.uploadedWidth=mip.width;
    t.uploadedHeight=mip.height;
    t.residentBytes+=mip.bytes.size();
    t.pendingMip=-1;t.uploadedRows=0;
}
bool Renderer::Impl::uploadMipPart(GpuTexture& t,int level,std::size_t budget) {
    const auto& mip=t.mips[level];
    const int rowHeight=t.compression?4:1,totalRows=(mip.height+rowHeight-1)/rowHeight;
    const auto rowBytes=mip.bytes.size()/std::size_t(totalRows);
    const int rows=std::min(totalRows-t.uploadedRows,int(budget/rowBytes));
    if (rows<=0) return false;
    gl.BindTexture(GL_TEXTURE_2D,t.object);
    if (t.pendingMip!=level) {
        if (t.compression)
            gl.CompressedTexImage2D(GL_TEXTURE_2D,level,t.compression,mip.width,mip.height,0,
                int(mip.bytes.size()),nullptr);
        else
            gl.TexImage2D(GL_TEXTURE_2D,level,t.srgb?0x8C43:GL_RGBA8,mip.width,mip.height,0,
                GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
        t.pendingMip=level;
    }
    const int y=t.uploadedRows*rowHeight,height=std::min(rows*rowHeight,mip.height-y);
    const auto* bytes=mip.bytes.data()+std::size_t(t.uploadedRows)*rowBytes;
    if (t.compression)
        gl.CompressedTexSubImage2D(GL_TEXTURE_2D,level,0,y,mip.width,height,t.compression,
            int(std::size_t(rows)*rowBytes),bytes);
    else
        gl.TexSubImage2D(GL_TEXTURE_2D,level,0,y,mip.width,height,GL_RGBA,GL_UNSIGNED_BYTE,bytes);
    t.uploadedRows+=rows;
    stats.mipUploadBytes+=std::size_t(rows)*rowBytes;
    if (t.uploadedRows<totalRows) return false;
    publishMip(t,level);
    return true;
}

void Renderer::Impl::refreshStreamTexture(GpuTexture& t) {
    const int cap=textureMip(t,caps.maxTextureSize);
    const int coarse=textureMip(t,t.coarseEdge);
    if (!t.object || t.residentMip<cap) {
        if (t.object) gl.DeleteTextures(1,&t.object);
        gl.GenTextures(1,&t.object);
        t.residentBytes=0;
        t.residentMip=static_cast<int>(t.mips.size());
        t.pendingMip=-1;t.uploadedRows=0;
        gl.BindTexture(GL_TEXTURE_2D,t.object);
        gl.TexParameteri(GL_TEXTURE_2D,0x813D,t.residentMip-1);
    }
    for (int level=t.residentMip-1;level>=coarse;--level) uploadMip(t,level);
    gl.BindTexture(GL_TEXTURE_2D,t.object);
    gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2703);
    gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    if (caps.anisotropicFiltering)
        gl.TexParameterf(GL_TEXTURE_2D,0x84FE,settings().anisotropy);
}

void Renderer::Impl::streamResources() {
    if (!stagedMeshes.empty()) {
        const auto retireMesh=[&](auto gpu,const StreamMesh& source) {
            destroy(gpu->second);
            meshes.erase(gpu);
            streamedMeshBytes-=source.bytes();
        };
        // Eviction never removes a mesh requested or submitted in this frame.
        for (const auto& [id,source]:stagedMeshes) {
            const auto gpu=meshes.find(id);
            if (gpu==meshes.end()) continue;
            if (frameIndex-source.requestedFrame>retainFrames) retireMesh(gpu,source);
            else ++stats.streamedMeshes;
        }
        std::erase_if(meshRequests,[&](unsigned id){return !stagedMeshes.contains(id) || meshes.contains(id);});
        std::sort(meshRequests.begin(),meshRequests.end(),[&](unsigned a,unsigned b) {
            const float da=stagedMeshes.at(a).distance,db=stagedMeshes.at(b).distance;
            return da==db?a<b:da<db;
        });
        stats.pendingStreamedMeshes=static_cast<unsigned>(meshRequests.size());
        std::vector<unsigned> inactive;
        std::size_t inactiveBytes=0;
        bool foundInactive=false;
        for (const auto id:meshRequests) {
            const auto& source=stagedMeshes.at(id);
            const auto bytes=source.bytes();
            if (stats.meshUploadBytes && stats.meshUploadBytes+bytes>meshBudget) break;
            if (streamedMeshBytes+bytes>meshLimit) {
                if (!foundInactive) {
                    for (const auto& [cached,entry]:stagedMeshes)
                        if (entry.requestedFrame!=frameIndex && meshes.contains(cached)) {
                            inactive.push_back(cached);
                            inactiveBytes+=entry.bytes();
                        }
                    std::sort(inactive.begin(),inactive.end(),[&](unsigned a,unsigned b) {
                        const auto& x=stagedMeshes.at(a);
                        const auto& y=stagedMeshes.at(b);
                        const auto ageX=frameIndex-x.requestedFrame, ageY=frameIndex-y.requestedFrame;
                        if (ageX!=ageY) return ageX<ageY;
                        return x.distance==y.distance?a>b:x.distance<y.distance;
                    });
                    foundInactive=true;
                }
                // Retain the cache when the active set cannot fit the requested batch.
                if (streamedMeshBytes+bytes>meshLimit+inactiveBytes) break;
                while (streamedMeshBytes+bytes>meshLimit) {
                    const auto victim=inactive.back();
                    inactive.pop_back();
                    const auto& entry=stagedMeshes.at(victim);
                    inactiveBytes-=entry.bytes();
                    retireMesh(meshes.find(victim),entry);
                    --stats.streamedMeshes;
                }
            }
            meshes.emplace(id,source.indices.empty()?upload(source.vertices):upload(source.vertices,source.indices));
            streamedMeshBytes+=bytes;
            stats.meshUploadBytes+=bytes;
            ++stats.streamedMeshes;
            --stats.pendingStreamedMeshes;
        }
        stats.streamedMeshBytes=streamedMeshBytes;
    }
    std::erase_if(textureRequests,[&](unsigned id){return !textures.contains(id);});
    std::sort(textureRequests.begin(),textureRequests.end(),[&](unsigned a,unsigned b) {
        const auto& x=textures.at(a);
        const auto& y=textures.at(b);
        return x.requestDistance==y.requestDistance?a<b:x.requestDistance<y.requestDistance;
    });
    for (const auto id:textureRequests) {
        auto& t=textures.at(id);
        const int desired=std::max(t.requestedMip,textureMip(t,caps.maxTextureSize));
        for (int level=t.residentMip-1;level>=desired;--level) {
            const auto budget=mipBudget-std::min(mipBudget,stats.mipUploadBytes);
            if (t.pendingMip<0 && t.mips[level].bytes.size()<=budget) uploadMip(t,level);
            else if (!uploadMipPart(t,level,budget)) break;
        }
    }
    if (frameIndex%32u==0) for (auto& [id,t]:textures) {
        (void)id;
        if (t.mips.empty() || frameIndex-t.lastRequested<=retainFrames ||
            (t.pendingMip<0 && t.residentMip>=textureMip(t,t.coarseEdge))) continue;
        gl.DeleteTextures(1,&t.object);
        t.object=0;
        refreshStreamTexture(t);
    }
}
}
