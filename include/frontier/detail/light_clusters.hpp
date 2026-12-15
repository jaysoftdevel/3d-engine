#pragma once

#include "light_bounds.hpp"

#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace rf::gfx::detail {

struct ProjectedLight {
    unsigned index;
    std::array<float,4> screen;
    float nearDepth, farDepth;
};

inline std::optional<ProjectedLight> projectLightVolume(unsigned index,const VisibilityBounds& volume,
    const Mat4& projection,float nearPlane,float farPlane) {
    const float front=std::max(nearPlane,-volume.center.z-volume.halfExtent.z);
    const float back=std::min(farPlane,-volume.center.z+volume.halfExtent.z);
    if (front>back) return {};
    const auto screen=[&](float center,float extent,float scale,float skew,float translation) {
        float low=std::numeric_limits<float>::max(),high=std::numeric_limits<float>::lowest();
        for (const float value:{center-extent,center+extent}) for (const float depth:{front,back}) {
            const float edge=(value*scale-depth*skew+translation)/(projection.m[15]-projection.m[11]*depth);
            low=std::min(low,edge);
            high=std::max(high,edge);
        }
        return std::array{low-1.e-5f,high+1.e-5f};
    };
    const auto x=screen(volume.center.x,volume.halfExtent.x,projection.m[0],projection.m[8],projection.m[12]);
    const auto y=screen(volume.center.y,volume.halfExtent.y,projection.m[5],projection.m[9],projection.m[13]);
    if (x[1]<-1.f || x[0]>1.f || y[1]<-1.f || y[0]>1.f) return {};
    return ProjectedLight{index,{x[0],y[0],x[1],y[1]},front,back};
}

struct LightGrid {
    unsigned columns, rows, shift, slices;
    std::size_t references;
};

inline unsigned lightDepthSlice(float viewDepth,unsigned slices) {
    return std::min(unsigned(std::log2(std::max(1.f,viewDepth))),slices-1u);
}

inline LightGrid buildLightGrid(std::span<const ProjectedLight> lights,unsigned width,unsigned height,
    unsigned tileShift,unsigned slices,bool topDown,std::size_t referenceBudget,
    std::vector<std::array<unsigned,2>>& ranges,std::vector<unsigned>& indices) {
    referenceBudget=std::max({std::size_t{1},referenceBudget,lights.size()});
    slices=std::min(slices,unsigned(referenceBudget/std::max(std::size_t{1},lights.size())));
    struct Span { unsigned x0,x1,y0,y1,z0,z1; };
    unsigned columns,rows;
    const auto span=[&](const ProjectedLight& light) {
        const auto tile=[&](float ndc,unsigned resolution,unsigned count) {
            const auto pixel=unsigned(std::clamp(ndc*.5f+.5f,0.f,1.f)*float(resolution));
            return std::min(count-1u,pixel>>tileShift);
        };
        const auto [left,bottom,right,top]=light.screen;
        return Span{tile(left,width,columns),tile(right,width,columns),
            tile(topDown?-top:bottom,height,rows),tile(topDown?-bottom:top,height,rows),
            lightDepthSlice(light.nearDepth,slices),lightDepthSlice(light.farDepth,slices)};
    };
    std::size_t count,cells;
    for (;;) {
        const unsigned edge=1u<<tileShift;
        columns=(width+edge-1u)/edge;
        rows=(height+edge-1u)/edge;
        cells=std::size_t(columns)*rows*slices;
        count=0;
        for (const auto& light:lights) {
            const auto b=span(light);
            count+=std::size_t(b.x1-b.x0+1u)*(b.y1-b.y0+1u)*(b.z1-b.z0+1u);
        }
        // Widen the cells when upload storage is tight. A wider cell can add
        // candidates to the pixel's range test, and it preserves all valid lighting.
        if (count<=referenceBudget && cells<=referenceBudget) break;
        ++tileShift;
    }
    ranges.assign(cells,{0u,0u});
    const auto visit=[&](auto&& record) {
        for (const auto& light:lights) {
            const auto b=span(light);
            for (unsigned z=b.z0;z<=b.z1;++z) for (unsigned y=b.y0;y<=b.y1;++y) {
                auto* first=ranges.data()+(std::size_t(z)*rows+y)*columns+b.x0;
                for (unsigned x=b.x0;x<=b.x1;++x,++first) record(*first,light.index);
            }
        }
    };
    visit([](auto& range,unsigned) { ++range[1]; });
    unsigned offset=0;
    for (auto& range:ranges) {
        range[0]=offset;
        offset+=range[1];
        range[1]=0;
    }
    indices.resize(std::max(std::size_t{1},count));
    visit([&](auto& range,unsigned light) { indices[range[0]+range[1]++]=light; });
    return {columns,rows,tileShift,slices,count};
}

} // namespace rf::gfx::detail
