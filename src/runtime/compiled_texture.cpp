#include "jsd/compiled_texture.hpp"
#include "jsd/asset_package.hpp"
#include "jsd/assets.hpp"
#include "../texture_blocks.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace jsd {
namespace {
constexpr std::array<unsigned char,8> legacySignature{'J','S','D','M','I','P','1',0};
constexpr std::array<unsigned char,8> signature{'J','S','D','M','I','P','2',0};
constexpr unsigned hasAlbedo=1u,hasNormal=2u;

int materialEdge(int edge,int cap) {
    while (edge>cap) edge/=2;
    return edge;
}

MaterialMipmaps unpack(const Image& image,unsigned count,int cap=4096) {
    const int edge=image.width/int(count);
    if (edge<2 || edge>4096 ||
        image.width!=edge*int(count) || image.height!=edge+edge/2)
        throw std::runtime_error("Invalid prepared material strip dimensions");
    MaterialMipmaps result{materialEdge(edge,cap),std::vector<gfx::PreparedMipChain>(count),{},{}};
    for (unsigned map=0;map<count;++map) {
        int x=0,y=0;
        for (int size=edge;;size/=2) {
            if (size<=result.edge) {
                auto& data=result.maps[map].emplace_back(std::size_t(size)*size*4);
                for (int row=0;row<size;++row) {
                    const auto from=(std::size_t(y+row)*image.width+map*edge+x)*4;
                    std::copy_n(image.rgba.data()+from,size*4,data.data()+std::size_t(row)*size*4);
                }
            }
            if (size==1) break;
            if (y==0) y=edge;
            else x+=size;
        }
    }
    return result;
}

MaterialMipmaps decode(std::span<const unsigned char> bytes,unsigned count,int cap) {
    if (bytes.size()<12)
        throw std::runtime_error("Truncated compiled material header");
    const bool legacy=std::equal(legacySignature.begin(),legacySignature.end(),bytes.begin());
    if (!legacy && !std::equal(signature.begin(),signature.end(),bytes.begin()))
        throw std::runtime_error("Invalid compiled material signature");
    const int edge=int(bytes[8])+256*int(bytes[9]);
    if (edge<2 || edge>4096 || bytes[10]!=count || bytes[11]>(legacy?hasAlbedo:hasAlbedo+hasNormal))
        throw std::runtime_error("Invalid compiled material layout");
    const auto flags=bytes[11];
    bytes=bytes.subspan(12);
    MaterialMipmaps result{materialEdge(edge,cap),std::vector<gfx::PreparedMipChain>(count),{},{}};
    const auto take=[&](std::size_t size) {
        if (bytes.size()<size) throw std::runtime_error("Truncated compiled mip level");
        const auto data=bytes.first(size);
        bytes=bytes.subspan(size);
        return data;
    };
    for (auto& map:result.maps) {
        for (int size=edge;size;size/=2) {
            const auto encoded=take(std::size_t(size)*size*4);
            if (size>result.edge) continue;
            auto& level=map.emplace_back(encoded.begin(),encoded.end());
            const auto pitch=std::size_t(size)*4;
            for (std::size_t row=0;row<level.size();row+=pitch)
                for (std::size_t i=row+4;i<row+pitch;++i)
                    level[i]=static_cast<unsigned char>(level[i]+level[i-4]);
        }
    }
    const auto decodeBlocks=[&](gfx::TextureBlocks format,gfx::PreparedMipChain& levels) {
        for (int size=edge;size;size/=2) {
            const auto encoded=take(gfx::detail::textureBlockBytes(format,size,size));
            if (size<=result.edge) levels.emplace_back(encoded.begin(),encoded.end());
        }
    };
    if (flags&hasAlbedo) {
        result.albedoBlocks=legacy?gfx::TextureBlocks::BC1:gfx::TextureBlocks::BC7;
        decodeBlocks(result.albedoBlocks,result.compressedAlbedo);
    }
    if (flags&hasNormal) decodeBlocks(gfx::TextureBlocks::BC5Normal,result.compressedNormal);
    if (!bytes.empty()) throw std::runtime_error("Unexpected bytes in compiled material");
    return result;
}
}

MaterialMipmaps loadMaterialMipmaps(const std::filesystem::path& strip,unsigned count) {
    return loadMaterialMipmaps(strip,count,4096);
}

MaterialMipmaps loadMaterialMipmaps(const std::filesystem::path& strip,unsigned count,int maxEdge) {
    if (count!=3u && count!=4u) throw std::invalid_argument("Material strips require three or four maps");
    if (maxEdge<1) throw std::invalid_argument("Material edge limit must be positive");
    auto file=strip;
    file.replace_extension(".mip");
    try {
        if (assetFileExists(file)) return decode(readAssetFile(file),count,maxEdge);
        return unpack(loadImage(strip),count,maxEdge);
    } catch (const std::exception& error) {
        throw std::runtime_error("Material "+strip.filename().string()+": "+error.what());
    }
}

bool compileMaterialMipmaps(const std::filesystem::path& strip,const std::filesystem::path& output) {
    const auto image=loadImage(strip);
    unsigned count=0;
    for (unsigned candidate:{3u,4u}) {
        const int edge=image.width/int(candidate);
        if (edge>=2 && edge<=4096 &&
            image.width==edge*int(candidate) && image.height==edge+edge/2) count=candidate;
    }
    if (!count) return false;
    auto material=unpack(image,count);
    bool opaque=true;
    for (const auto& level:material.maps.front())
        for (std::size_t i=3;i<level.size();i+=4) opaque&=level[i]==255u;
    const auto encodeBlocks=[&](gfx::TextureBlocks format,const gfx::PreparedMipChain& source,gfx::PreparedMipChain& dest) {
        int size=material.edge;
        for (const auto& mip:source) {
            dest.push_back(gfx::compressTextureBlocks(format,size,size,mip));
            size=std::max(1,size/2);
        }
    };
    if (opaque) encodeBlocks(gfx::TextureBlocks::BC7,material.maps[0],material.compressedAlbedo);
    const bool normalXY=std::ranges::all_of(material.maps[1],[](const auto& level) {
        return gfx::supportsTwoChannelNormals(level);
    });
    if (normalXY) encodeBlocks(gfx::TextureBlocks::BC5Normal,material.maps[1],material.compressedNormal);
    std::ofstream out(output,std::ios::binary|std::ios::trunc);
    const auto write=[&](std::span<const unsigned char> bytes) {
        if (!out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size())))
            throw std::runtime_error("Cannot write compiled material");
    };
    write(signature);
    const std::array<unsigned char,4> layout{static_cast<unsigned char>(material.edge),
        static_cast<unsigned char>(material.edge/256),static_cast<unsigned char>(count),
        static_cast<unsigned char>((opaque?hasAlbedo:0u)|(normalXY?hasNormal:0u))};
    write(layout);
    for (auto& map:material.maps) {
        int size=material.edge;
        for (auto& level:map) {
            const auto pitch=std::size_t(size)*4;
            for (std::size_t row=0;row<level.size();row+=pitch)
                for (std::size_t i=row+pitch;i>row+4;--i)
                    level[i-1]=static_cast<unsigned char>(level[i-1]-level[i-5]);
            write(level);
            size=std::max(1,size/2);
        }
    }
    for (const auto& level:material.compressedAlbedo) write(level);
    for (const auto& level:material.compressedNormal) write(level);
    return true;
}
}
