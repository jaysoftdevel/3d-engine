#pragma once

#include "frontier/renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace rf::gfx::detail {

// Each record occupies three RGBA words, just like a vehicle damage mark.
// One tile lookup limits the number of segments tested per road pixel.
using TireDecalRecord = std::array<std::array<float,4>,3>;

inline void binTireDecals(V3 eye,std::span<const TireDecal> marks,std::vector<TireDecalRecord>& out) {
    constexpr int side=32;
    constexpr float tileSize=4.f;
    constexpr unsigned tileLimit=64;
    struct Tile {
        std::array<unsigned,tileLimit> indices;
        unsigned count{};
    };
    out.clear();
    if (marks.empty() || !std::isfinite(eye.x) || !std::isfinite(eye.z) ||
        std::abs(eye.x)>1.e7f || std::abs(eye.z)>1.e7f) return;
    std::array<Tile,side*side> bins;
    const float left=(std::floor(eye.x/tileSize)-side/2)*tileSize;
    const float top=(std::floor(eye.z/tileSize)-side/2)*tileSize;
    const float right=left+side*tileSize,bottom=top+side*tileSize;
    const auto cell=[](float p,float start) {
        return static_cast<int>(std::clamp(std::floor((p-start)/tileSize),0.f,static_cast<float>(side-1)));
    };
    for (unsigned i=0;i<marks.size();++i) {
        const auto& m=marks[i];
        const V3 d=m.to-m.from;
        const float span=m.fromWidth+m.toWidth;
        if (!(std::hypot(d.x,d.z)>.03f && length(d)<5.f && span>0.f && span<2.f) ||
            !(m.fromWidth>0.f && m.toWidth>0.f && m.fromOpacity>=0.f && m.fromOpacity<=1.f &&
                m.toOpacity>=0.f && m.toOpacity<=1.f) || !std::isfinite(m.phase))
            continue;
        const float margin=std::max(m.fromWidth,m.toWidth)+.12f;
        const float x0=std::min(m.from.x,m.to.x)-margin,x1=std::max(m.from.x,m.to.x)+margin;
        const float z0=std::min(m.from.z,m.to.z)-margin,z1=std::max(m.from.z,m.to.z)+margin;
        if (x1<left || x0>=right || z1<top || z0>=bottom) continue;
        for (int z=cell(z0,top);z<=cell(z1,top);++z) for (int x=cell(x0,left);x<=cell(x1,left);++x) {
            auto& bin=bins[std::size_t(z*side+x)];
            if (bin.count<tileLimit) bin.indices[bin.count++]=i;
        }
    }
    out.resize(1u+bins.size());
    out.front()[0]={left,top,float(side),tileSize};
    for (std::size_t n=0;n<bins.size();++n) {
        const auto& bin=bins[n];
        out[1u+n][0]={static_cast<float>(out.size()),static_cast<float>(bin.count),0.f,0.f};
        for (unsigned i=0;i<bin.count;++i) {
            const auto& m=marks[bin.indices[i]];
            out.push_back({{{m.from.x,m.from.y,m.from.z,m.fromOpacity},
                            {m.to.x,m.to.y,m.to.z,m.toOpacity},
                            {m.fromWidth,m.toWidth,m.phase,0.f}}});
        }
    }
    if (out.size()==1u+bins.size()) out.clear();
}

} // namespace rf::gfx::detail
