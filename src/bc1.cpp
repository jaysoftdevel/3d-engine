#include "frontier/renderer.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace rf::gfx {
namespace {
using RGB=std::array<int,3>;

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

}

std::vector<unsigned char> compressBc1(int w,int h,std::span<const unsigned char> rgba) {
    if (w<=0 || h<=0 || w>4096 || h>4096 || std::size_t(w)*h*4!=rgba.size())
        throw std::invalid_argument("Invalid BC1 source dimensions");
    return bc1Blocks(w,h,rgba);
}

} // namespace rf::gfx
