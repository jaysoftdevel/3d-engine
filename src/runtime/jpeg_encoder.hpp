#pragma once

#include <jsd/assets.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace jsd::project::jpeg_detail {

// Baseline interleaved JFIF. Keep both chroma channels at full resolution so
// small coloured type and fine HUD strokes survive a screen capture. Process
// one 8x8 cell at a time, without a second full-resolution colour buffer.
class Encoder {
    using Byte=unsigned char;
    using Block=std::array<float,64>;
    struct Code { unsigned value{},length{}; };
    using Table=std::array<Code,256>;
    std::vector<Byte> output_;
    unsigned pending_{},available_{};
    Table dc_{},ac_{};
    Block basis_{};
    std::array<Block,2> inverse_{};
    int previous_[3]{};

    static constexpr int scan[]{
         0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,
        12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
        35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
        58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63
    };
    // ITU T.81 Annex K example tables. A single pair of entropy tables
    // serves all components. Each component still has its own DC predictor.
    static constexpr int quant[2][64]{
        {16,11,10,16,24,40,51,61,12,12,14,19,26,58,60,55,
         14,13,16,24,40,57,69,56,14,17,22,29,51,87,80,62,
         18,22,37,58,68,109,103,77,24,35,55,64,81,104,113,92,
         49,64,78,87,103,121,120,101,72,92,95,98,112,100,103,99},
        {17,18,24,47,99,99,99,99,18,21,26,66,99,99,99,99,
         24,26,56,99,99,99,99,99,47,66,99,99,99,99,99,99,
         99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,
         99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99}
    };
    void byte(unsigned x) { output_.push_back(static_cast<Byte>(x)); }
    void word(unsigned x) { byte(x>>8u); byte(x); }
    void marker(unsigned type,unsigned length) { byte(0xff);byte(type);word(length); }
    void bits(unsigned value,unsigned count) {
        pending_=(pending_<<count)|(value&((1u<<count)-1u));
        available_+=count;
        while (available_>=8u) {
            available_-=8u;
            const auto part=(pending_>>available_)&255u;
            byte(part);
            if (part==255u) byte(0);
        }
    }
    template<std::size_t N>
    void dictionary(unsigned kind,Table& table,const std::array<Byte,16>& counts,const Byte (&values)[N]) {
        marker(0xc4,19u+static_cast<unsigned>(N));
        byte(kind);
        for (auto v:counts) byte(v);
        unsigned code=0,index=0;
        for (unsigned length=1;length<=16;++length) {
            for (unsigned i=0;i<counts[length-1];++i) {
                if (index>=N || code>=(1u<<length)-1u) throw std::logic_error("Invalid JPEG table");
                const auto symbol=values[index++];
                byte(symbol);
                table[symbol]={code++,length};
            }
            code<<=1;
        }
        if (index!=N) throw std::logic_error("Invalid JPEG code count");
    }
    void tables() {
        static constexpr Byte sizes[]{0,1,2,3,4,5,6,7,8,9,10,11};
        static constexpr Byte symbols[]{
            0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
            0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,
            0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
            0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
            0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
            0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
            0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,
            0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,
            0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
            0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,
            0xf9,0xfa
        };
        dictionary(0,dc_,{0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0},sizes);
        dictionary(0x10,ac_,{0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125},symbols);
    }
    void coefficient(const Table& table,unsigned run,int value) {
        const auto size=std::bit_width(static_cast<unsigned>(std::abs(value)));
        const auto code=table[run*16u+size];
        if (!code.length) throw std::logic_error("Invalid JPEG coefficient");
        bits(code.value,code.length);
        if (size) bits(static_cast<unsigned>(value<0?value-1:value),size);
    }
    void block(const Block& samples,unsigned component) {
        Block temp{},frequency{};
        // Two separable eight-point orthonormal cosine transforms.
        for (int y=0;y<8;++y) for (int k=0;k<8;++k)
            for (int x=0;x<8;++x) temp[y*8+k]+=samples[y*8+x]*basis_[k*8+x];
        for (int k=0;k<8;++k) for (int y=0;y<8;++y)
            for (int x=0;x<8;++x) frequency[k*8+x]+=temp[y*8+x]*basis_[k*8+y];
        const auto& scale=inverse_[component!=0];
        const auto value=[&](int i) { return static_cast<int>(std::round(frequency[i]*scale[i])); };
        const auto dc=value(0);
        coefficient(dc_,0,dc-previous_[component]);
        previous_[component]=dc;
        unsigned run=0;
        for (int j=1;j<64;++j) {
            const auto ac=value(scan[j]);
            if (!ac) { ++run;continue; }
            while (run>=16) { coefficient(ac_,15,0);run-=16; }
            coefficient(ac_,run,ac);
            run=0;
        }
        if (run) coefficient(ac_,0,0);
    }
public:
    std::vector<Byte> encode(const Image& image,unsigned quality) && {
        const auto w=image.width,h=image.height;
        if (w<1 || w>65535 || h<1 || h>65535 || image.rgba.size()!=std::size_t(w)*h*4u ||
            !quality || quality>100) throw std::invalid_argument("Invalid JPEG dimensions, RGBA buffer or quality");
        output_.reserve(std::size_t(w)*h/2u+1024u);
        word(0xffd8);
        marker(0xe0,16);
        for (char c:"JFIF") byte(static_cast<unsigned>(c));
        word(0x0101);byte(0);word(1);word(1);word(0);
        const auto factor=quality<50?5000u/quality:200u-quality*2u;
        marker(0xdb,132);
        for (unsigned c=0;c<2;++c) {
            byte(c);
            for (auto i:scan) {
                const auto step=std::clamp((quant[c][i]*factor+50u)/100u,1u,255u);
                inverse_[c][i]=1.f/static_cast<float>(step);
                byte(step);
            }
        }
        marker(0xc0,17);
        byte(8);word(h);word(w);byte(3);
        for (unsigned c=1;c<=3;++c) { byte(c);byte(0x11);byte(c!=1); }
        tables();
        marker(0xda,12);byte(3);
        for (unsigned c=1;c<=3;++c) { byte(c);byte(0); }
        byte(0);byte(63);byte(0);
        for (int k=0;k<8;++k) for (int i=0;i<8;++i)
            basis_[k*8+i]=(k?.5f:.35355339f)*std::cos(.196349540849362f*float((2*i+1)*k));
        for (int y=0;y<h;y+=8) for (int x=0;x<w;x+=8) {
            std::array<Block,3> plane;
            for (int j=0;j<8;++j) for (int i=0;i<8;++i) {
                const auto base=(std::size_t(std::min(y+j,h-1))*w+std::min(x+i,w-1))*4u;
                const auto* rgb=image.rgba.data()+base;
                const float r=rgb[0],g=rgb[1],b=rgb[2];
                const int index=j*8+i;
                plane[0][index]=.299f*r+.587f*g+.114f*b-128.f;
                plane[1][index]=-.168736f*r-.331264f*g+.5f*b;
                plane[2][index]=.5f*r-.418688f*g-.081312f*b;
            }
            for (unsigned c=0;c<3;++c) block(plane[c],c);
        }
        if (available_) bits(255u,8u-available_);
        word(0xffd9);
        return std::move(output_);
    }
};

} // namespace jsd::project::jpeg_detail
