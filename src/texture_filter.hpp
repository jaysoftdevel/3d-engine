#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace rf::gfx::detail {
// Downsample in linear light. Alpha and data textures use their stored values.
inline std::vector<unsigned char> resizeRgba(std::span<const unsigned char> source,
    int sourceWidth,int sourceHeight,int width,int height,bool srgb) {
    static const auto decoded=[] {
        std::array<double,256> table{};
        for (unsigned i=0;i<table.size();++i) {
            const double value=double(i)/255.;
            table[i]=value<=.04045?value/12.92:std::pow((value+.055)/1.055,2.4);
        }
        return table;
    }();
    // The thresholds round linear radiance to the nearest encoded sRGB byte.
    static const auto thresholds=[] {
        std::array<double,255> table{};
        for (unsigned i=0;i<table.size();++i) {
            const double value=(double(i)+.5)/255.;
            table[i]=value<=.04045?value/12.92:std::pow((value+.055)/1.055,2.4);
        }
        return table;
    }();
    std::vector<unsigned char> output(std::size_t(width)*std::size_t(height)*4u);
    // A power-of-two mip uses four equal weights, so dividing the
    // unweighted sum by four gives the same double and byte rounding.
    if (width>0 && height>0 && sourceWidth==2*width && sourceHeight==2*height &&
        (width&(width-1))==0 && (height&(height-1))==0) {
        // Each interval is narrower than the closest pair of sRGB
        // thresholds. Compare against the exact threshold for the final bit.
        static const auto bin=[] {
            std::array<unsigned char,4097> result{};
            for (std::size_t n=0;n<result.size();++n)
                result[n]=static_cast<unsigned char>(std::upper_bound(thresholds.begin(),thresholds.end(),
                    double(n)/4096.)-thresholds.begin());
            return result;
        }();
        const auto pitch=std::size_t(sourceWidth)*4;
        for (int y=0;y<height;++y) {
            const auto* top=source.data()+2*y*pitch;
            const auto* bottom=top+pitch;
            auto* pixel=output.data()+std::size_t(y)*width*4;
            for (int x=0;x<width;++x,top+=8,bottom+=8,pixel+=4) {
                if (srgb) for (unsigned c=0;c<3u;++c) {
                    const double mean=(decoded[top[c]]+decoded[top[4+c]]+
                                       decoded[bottom[c]]+decoded[bottom[4+c]])*.25;
                    const unsigned i=bin[std::size_t(mean*4096.)];
                    pixel[c]=static_cast<unsigned char>(i+(i<255u && mean>=thresholds[i]));
                }
                for (unsigned c=srgb?3u:0u;c<4u;++c)
                    pixel[c]=static_cast<unsigned char>((top[c]+top[4+c]+bottom[c]+bottom[4+c]+2)/4);
            }
        }
        return output;
    }
    const double area=double(sourceWidth)*double(sourceHeight);
    for (int y=0;y<height;++y) {
        const int top=y*sourceHeight,bottom=top+sourceHeight;
        const int firstY=top/height,lastY=(bottom-1)/height;
        for (int x=0;x<width;++x) {
            const int left=x*sourceWidth,right=left+sourceWidth;
            const int firstX=left/width,lastX=(right-1)/width;
            std::array<double,4> sum{};
            for (int sy=firstY;sy<=lastY;++sy) {
                const int overlapY=std::min(bottom,(sy+1)*height)-std::max(top,sy*height);
                for (int sx=firstX;sx<=lastX;++sx) {
                    const int overlapX=std::min(right,(sx+1)*width)-std::max(left,sx*width);
                    const double weight=double(overlapX)*double(overlapY);
                    const auto from=(std::size_t(sy)*std::size_t(sourceWidth)+std::size_t(sx))*4u;
                    for (unsigned c=0;c<3u;++c) {
                        const auto value=source[from+c];
                        sum[c]+=weight*(srgb?decoded[value]:double(value));
                    }
                    sum[3]+=weight*double(source[from+3u]);
                }
            }
            const auto to=(std::size_t(y)*std::size_t(width)+std::size_t(x))*4u;
            for (unsigned c=0;c<4u;++c) {
                const double mean=sum[c]/area;
                output[to+c]=srgb && c<3u?
                    static_cast<unsigned char>(std::upper_bound(thresholds.begin(),thresholds.end(),mean)-thresholds.begin()):
                    static_cast<unsigned char>(std::lround(mean));
            }
        }
    }
    return output;
}
}
