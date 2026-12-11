#include "texture_blocks.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

namespace rf::gfx {
namespace {
using Pixel=std::array<unsigned char,4>;
using PixelBlock=std::array<Pixel,16>;
using EncodedBlock=std::array<unsigned char,16>;

void encodeBc4(const PixelBlock& source,unsigned channel,std::span<unsigned char,8> block) {
    const auto [low,high]=std::ranges::minmax_element(source,{},[=](const Pixel& p) { return p[channel]; });
    const unsigned maximum=(*high)[channel],minimum=(*low)[channel];
    block[0]=static_cast<unsigned char>(maximum);
    block[1]=static_cast<unsigned char>(minimum);
    std::uint64_t selectors=0;
    if (maximum!=minimum) {
        const unsigned range=maximum-minimum;
        for (unsigned i=0;i<source.size();++i) {
            const unsigned position=(7u*(maximum-source[i][channel])+range/2u)/range;
            const unsigned index=position==0?0u:position==7?1u:position+1u;
            selectors|=std::uint64_t(index)<<(3u*i);
        }
    }
    for (unsigned i=0;i<6;++i) block[2+i]=static_cast<unsigned char>(selectors>>(8u*i));
}

EncodedBlock encodeBc5(const PixelBlock& source) {
    EncodedBlock bytes{};
    const std::span<unsigned char,16> block(bytes);
    encodeBc4(source,0,block.first<8>());
    encodeBc4(source,1,block.last<8>());
    return bytes;
}

struct Endpoints {
    Pixel low{},high{};
};
constexpr std::array<int,4> channelWeights{2,4,1,4};
constexpr std::array<int,16> bc7Weights{0,4,9,13,17,21,26,30,34,38,43,47,51,55,60,64};

Pixel quantizeEndpoint(const std::array<float,4>& input,bool opaque) {
    Pixel best{};
    float leastError=std::numeric_limits<float>::max();
    for (int p=int(opaque);p<=1;++p) {
        Pixel candidate{};
        float error=0.f;
        for (unsigned c=0;c<candidate.size();++c) {
            const int near=2*std::clamp(int(std::lround((input[c]-float(p))*.5f)),0,127)+p;
            candidate[c]=static_cast<unsigned char>(near);
            const float difference=float(near)-input[c];
            error+=float(channelWeights[c])*difference*difference;
        }
        if (error<leastError) { best=candidate; leastError=error; }
    }
    return best;
}

Endpoints chooseEndpoints(const PixelBlock& source) {
    std::array<int,4> minimum{255,255,255,255},maximum{},sum{};
    for (const auto& pixel:source)
        for (unsigned c=0;c<pixel.size();++c) {
            minimum[c]=std::min(minimum[c],int(pixel[c]));
            maximum[c]=std::max(maximum[c],int(pixel[c]));
            sum[c]+=pixel[c];
        }
    unsigned pivot=0;
    for (unsigned c=1;c<minimum.size();++c)
        if ((maximum[c]-minimum[c])*(maximum[c]-minimum[c])*channelWeights[c]>
            (maximum[pivot]-minimum[pivot])*(maximum[pivot]-minimum[pivot])*channelWeights[pivot]) pivot=c;

    // Fit a line through the colors using the channel with the widest weighted range.
    std::array<int,4> cross{};
    for (const auto& pixel:source)
        for (unsigned c=0;c<pixel.size();++c) cross[c]+=int(pixel[pivot])*int(pixel[c]);
    const float reciprocal=1.f/float(std::max(1,16*cross[pivot]-sum[pivot]*sum[pivot]));
    std::array<float,4> low{},high{};
    for (unsigned c=0;c<low.size();++c) {
        const float slope=float(16*cross[c]-sum[pivot]*sum[c])*reciprocal;
        const float mean=float(sum[c])*.0625f;
        const float pivotMean=float(sum[pivot])*.0625f;
        low[c]=std::clamp(mean+slope*(float(minimum[pivot])-pivotMean),0.f,255.f);
        high[c]=std::clamp(mean+slope*(float(maximum[pivot])-pivotMean),0.f,255.f);
    }
    const bool opaque=minimum[3]==255;
    return {quantizeEndpoint(low,opaque),quantizeEndpoint(high,opaque)};
}

EncodedBlock encodeBc7(const PixelBlock& source) {
    auto endpoints=chooseEndpoints(source);
    std::array<int,4> direction{};
    int normSquared=0;
    for (unsigned c=0;c<direction.size();++c) {
        direction[c]=int(endpoints.high[c])-int(endpoints.low[c]);
        normSquared+=direction[c]*direction[c]*channelWeights[c];
    }
    const float weightScale=64.f/float(std::max(1,normSquared));
    std::array<unsigned,16> indices{};
    for (unsigned i=0;i<source.size();++i) {
        int projection=0;
        for (unsigned c=0;c<source[i].size();++c)
            projection+=(int(source[i][c])-int(endpoints.low[c]))*direction[c]*channelWeights[c];
        const float weight=std::clamp(float(projection)*weightScale,0.f,64.f);
        const unsigned approximate=static_cast<unsigned>(weight*.234375f);
        const auto next=std::min(approximate+1u,15u);
        indices[i]=weight*2.f>float(bc7Weights[approximate]+bc7Weights[next])?next:approximate;
    }

    // BC7 mode 6 uses a single four-bit index table. The first index omits its high bit.
    if (indices.front()>=8u) {
        std::swap(endpoints.low,endpoints.high);
        for (auto& index:indices) index=15u-index;
    }
    EncodedBlock bytes{};
    unsigned offset=0;
    const auto append=[&](unsigned value,unsigned count) {
        // A field spans at most two bytes. The buffer starts clear and fields do not overlap.
        const unsigned at=offset/8,shift=offset%8;
        bytes[at]|=static_cast<unsigned char>(value<<shift);
        if (shift+count>8) bytes[at+1]|=static_cast<unsigned char>(value>>(8-shift));
        offset+=count;
    };
    append(1u<<6,7);
    for (unsigned c=0;c<4;++c) {
        append(endpoints.low[c]>>1,7);
        append(endpoints.high[c]>>1,7);
    }
    append(endpoints.low[0]&1u,1);
    append(endpoints.high[0]&1u,1);
    append(indices.front(),3);
    for (unsigned i=1;i<indices.size();++i) append(indices[i],4);
    return bytes;
}

}

bool supportsTwoChannelNormals(std::span<const unsigned char> rgba) {
    if (rgba.size()%4!=0) return false;
    for (std::size_t i=2;i<rgba.size();i+=4)
        if (rgba[i]<128 || rgba[i+1]!=255) return false;
    return true;
}

std::vector<unsigned char> compressTextureBlocks(TextureBlocks format,int width,int height,
                                                 std::span<const unsigned char> rgba) {
    if (format==TextureBlocks::BC1) return compressBc1(width,height,rgba);
    if (width<=0 || height<=0 || width>4096 || height>4096 || std::size_t(width)*std::size_t(height)*4!=rgba.size() ||
        (format!=TextureBlocks::BC5Normal && format!=TextureBlocks::BC7))
        throw std::invalid_argument("Invalid block compression source");
    auto encode=format==TextureBlocks::BC7?encodeBc7:encodeBc5;
    std::vector<unsigned char> bytes(detail::textureBlockBytes(format,width,height));
    auto destination=bytes.begin();
    for (int y=0;y<height;y+=4)
        for (int x=0;x<width;x+=4) {
            PixelBlock block{};
            for (unsigned i=0;i<block.size();++i) {
                const auto row=std::min(height-1,y+int(i/4));
                const auto column=std::min(width-1,x+int(i%4));
                const auto offset=4*(std::size_t(row)*std::size_t(width)+std::size_t(column));
                std::copy_n(rgba.data()+offset,4,block[i].data());
            }
            const auto compressed=encode(block);
            destination=std::copy(compressed.begin(),compressed.end(),destination);
        }
    return bytes;
}

}
