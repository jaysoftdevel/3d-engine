#pragma once

#include "frontier/renderer.hpp"

#include <algorithm>
#include <stdexcept>

namespace rf::gfx::detail {

constexpr unsigned glBc5Normal = 0x8dbd; // GL_COMPRESSED_RG_RGTC2

constexpr std::size_t textureBlockBytes(TextureBlocks format,int width,int height) {
    return std::size_t((width+3)/4)*std::size_t((height+3)/4)*(format==TextureBlocks::BC1?8u:16u);
}

inline void validateTextureMipChain(int width,int height,const PreparedMipChain& levels,
                                    bool srgb,TextureBlocks format,int coarseEdge,const PreparedMipChain& prepared) {
    if (width<=0 || height<=0 || width>4096 || height>4096 || levels.empty() || coarseEdge<1 || coarseEdge>4096 ||
        (format==TextureBlocks::BC5Normal && srgb) ||
        (!prepared.empty() && (format==TextureBlocks::None || prepared.size()!=levels.size())))
        throw std::invalid_argument("Invalid staged texture data");
    for (std::size_t level=0;level<levels.size();++level) {
        const auto& pixels=levels[level];
        const bool last=level+1==levels.size();
        if (pixels.size()!=std::size_t(width)*std::size_t(height)*4 || last!=(width==1 && height==1))
            throw std::invalid_argument("Staged texture requires a complete, correctly sized mip chain");
        if (!prepared.empty() && prepared[level].size()!=textureBlockBytes(format,width,height))
            throw std::invalid_argument("Incorrect compressed mip size");
        if (format==TextureBlocks::BC1 && prepared.empty())
            for (std::size_t alpha=3;alpha<pixels.size();alpha+=4)
                if (pixels[alpha]!=255) throw std::invalid_argument("BC1 staged textures require opaque texels");
        width=std::max(1,width/2);
        height=std::max(1,height/2);
    }
}

inline TextureBlocks compatibleTextureBlocks(TextureBlocks format,const PreparedMipChain& levels,
                                             const PreparedMipChain& prepared) {
    if (format==TextureBlocks::BC5Normal && prepared.empty() &&
        !std::ranges::all_of(levels,[](const auto& pixels) { return supportsTwoChannelNormals(pixels); }))
        return TextureBlocks::None;
    return format;
}

}
