#pragma once

#include "light_bounds.hpp"
#include "../renderer.hpp"

#include <optional>
#include <span>
#include <vector>

namespace rf::gfx::detail {

struct ProjectedLight {
    unsigned index;
    std::array<float,4> screen;
    float nearDepth, farDepth;
    std::optional<std::array<float,4>> viewEdges{};
    V3 origin{};
    float radius{};
};

inline std::array<float,4> projectLightRectangle(const std::array<float,4>& edges,const Mat4& projection,
    float front,float back) {
    const float reciprocalFront=1.f/(projection.m[15]-projection.m[11]*front);
    const float reciprocalBack=1.f/(projection.m[15]-projection.m[11]*back);
    const auto screen=[&](float minimum,float maximum,float scale,float skew,float translation) {
        const auto [lowValue,highValue]=std::minmax({minimum*scale,maximum*scale});
        const float frontShift=translation-front*skew,backShift=translation-back*skew;
        const float low=std::min((lowValue+frontShift)*reciprocalFront,(lowValue+backShift)*reciprocalBack);
        const float high=std::max((highValue+frontShift)*reciprocalFront,(highValue+backShift)*reciprocalBack);
        return std::array{low-1.e-5f,high+1.e-5f};
    };
    const auto x=screen(edges[0],edges[2],projection.m[0],projection.m[8],projection.m[12]);
    const auto y=screen(edges[1],edges[3],projection.m[5],projection.m[9],projection.m[13]);
    return {x[0],y[0],x[1],y[1]};
}

inline bool visibleLightRectangle(const std::array<float,4>& rectangle) {
    return rectangle[0]<=1.f && rectangle[1]<=1.f && rectangle[2]>=-1.f && rectangle[3]>=-1.f;
}

inline std::optional<ProjectedLight> projectLightVolume(unsigned index,const VisibilityBounds& volume,
    const Mat4& projection,float nearPlane,float farPlane,V3 origin={},float radius=0.f) {
    const auto low=volume.center-volume.halfExtent,high=volume.center+volume.halfExtent;
    const float front=std::max(nearPlane,-high.z),back=std::min(farPlane,-low.z);
    if (front>back) return {};
    const std::array edges{low.x,low.y,high.x,high.y};
    const auto rectangle=projectLightRectangle(edges,projection,front,back);
    if (!visibleLightRectangle(rectangle)) return {};
    return ProjectedLight{index,rectangle,front,back,edges,origin,radius};
}

// Do not invent a physical range for unbounded lights. For spotlights only,
// bound the search by the farthest possible receiver in the current view.
// This clips the *tile list*, never the radiometry in the shader. An emitter
// behind the camera can still illuminate a visible surface.
inline std::optional<ProjectedLight> projectEmitter(unsigned index,const Mat4& projection,
    float nearPlane,float farPlane,V3 origin,V3 viewAxis,const Light& source) {
    const auto full=ProjectedLight{index,{-1.f,-1.f,1.f,1.f},nearPlane,farPlane};
    if (source.type==LightType::Directional) return full;
    // Range and cone start at the emitting strip. Expand both the AABB
    // and the per-slice sphere, including at the tip of a narrow cone.
    const float pad=source.falloff==LightFalloff::Punctual && dot(source.sourceSpan,source.sourceSpan)>=1.e-6f?
        length(source.sourceSpan)+length(source.sourceCrossSpan):0.f;
    float reach=source.radius;
    if (reach==0.f) {
        const auto& m=projection.m;
        if (source.type!=LightType::Spot || !(farPlane>nearPlane) ||
            m[0]==0.f || m[5]==0.f || m[1]!=0.f || m[4]!=0.f || m[3]!=0.f || m[7]!=0.f) return full;
        const float w=std::abs(m[15])+std::abs(m[11])*farPlane;
        const float x=(w+std::abs(m[8])*farPlane+std::abs(m[12]))/std::abs(m[0]);
        const float y=(w+std::abs(m[9])*farPlane+std::abs(m[13]))/std::abs(m[5]);
        reach=length(origin)+length(V3{x,y,farPlane})+pad;
        // A cone entirely facing the camera cannot extend beyond the near
        // plane. Conversely a forward cone can only reach the far plane.
        const float sine=std::sin(source.outerCone);
        const float axial=std::abs(viewAxis.z);
        if (axial>sine) {
            const float edge=axial*std::cos(source.outerCone)-
                sine*std::sqrt(std::max(0.f,1.f-axial*axial));
            const float depth=viewAxis.z>0.f?-nearPlane-origin.z:farPlane+origin.z;
            if (edge>.0001f) reach=std::min(reach,std::max(0.f,depth+pad)/(edge-.0001f));
        }
        if (!std::isfinite(reach)) return full;
        reach=reach*1.0001f+.05f;
    }
    auto volume=source.type==LightType::Spot?
        spotlightBounds(origin,viewAxis,reach,source.outerCone):
        VisibilityBounds{origin,{reach,reach,reach}};
    volume.halfExtent=volume.halfExtent+V3{pad,pad,pad};
    return projectLightVolume(index,volume,projection,nearPlane,farPlane,origin,reach+pad);
}

struct LightGrid {
    unsigned columns, rows, shift, slices;
    std::size_t references;
    unsigned peakLights;
};

inline unsigned lightDepthSlice(float viewDepth,unsigned slices) {
    return std::min(unsigned(std::log2(std::max(1.f,viewDepth))),slices-1u);
}

inline LightGrid buildLightGrid(std::span<const ProjectedLight> lights,unsigned width,unsigned height,
    unsigned tileShift,unsigned slices,bool topDown,std::size_t referenceBudget,
    std::vector<std::array<unsigned,2>>& ranges,std::vector<unsigned>& indices,const Mat4* projection=nullptr) {
    referenceBudget=std::max({std::size_t{1},referenceBudget,lights.size()});
    slices=std::min(slices,unsigned(referenceBudget/std::max(std::size_t{1},lights.size())));
    struct Span { unsigned x0,x1,y0,y1,z0,z1; };
    struct PixelSpan { Span pixels; unsigned light; };
    // Keep scratch capacity on the render thread. Building grids for different
    // views is sequential on that thread, and each view rebuilds the spans.
    thread_local std::vector<PixelSpan> spans;
    spans.clear();
    const auto append=[&](unsigned light,const std::array<float,4>& screen,unsigned z0,unsigned z1) {
        const auto pixel=[](float ndc,unsigned resolution) {
            return std::min(resolution-1u,unsigned(std::clamp(ndc*.5f+.5f,0.f,1.f)*float(resolution)));
        };
        const auto [left,bottom,right,top]=screen;
        spans.push_back({{pixel(left,width),pixel(right,width),pixel(topDown?-top:bottom,height),
            pixel(topDown?-bottom:top,height),z0,z1},light});
    };
    for (const auto& light:lights) {
        const bool tighten=slices>1u && projection && projection->m[11]!=0.f && light.viewEdges;
        // Allow for rounding differences in the shader's logarithmic slice selection.
        constexpr float depthSlack=2.e-6f;
        const unsigned z0=lightDepthSlice(light.nearDepth*(1.f-depthSlack),slices);
        const unsigned z1=lightDepthSlice(light.farDepth*(1.f+depthSlack),slices);
        if (!tighten || (z0==z1 && light.radius<=0.f)) {
            append(light.index,light.screen,z0,z1);
            continue;
        }
        for (unsigned z=z0;z<=z1;++z) {
            const float sliceFront=z?std::max(light.nearDepth,std::ldexp(1.f,int(z))*(1.f-depthSlack)):light.nearDepth;
            const float sliceBack=z+1u<slices?std::min(light.farDepth,std::ldexp(1.f,int(z+1u))*(1.f+depthSlack)):light.farDepth;
            if (sliceFront>sliceBack) continue;
            auto edges=*light.viewEdges;
            // Each depth slab intersects a smaller disk near the ends
            // of a lamp's range. Clip the cone AABB to the largest such
            // disk in the slab, preserving every fragment inside the light.
            if (light.radius>0.f) {
                const auto p=light.origin;
                const float dz=p.z+std::clamp(-p.z,sliceFront,sliceBack);
                const float r=light.radius+.005f+light.radius*depthSlack;
                const float reach=std::sqrt(std::max(0.f,r*r-dz*dz));
                edges[0]=std::max(edges[0],p.x-reach);
                edges[1]=std::max(edges[1],p.y-reach);
                edges[2]=std::min(edges[2],p.x+reach);
                edges[3]=std::min(edges[3],p.y+reach);
                if (edges[0]>edges[2] || edges[1]>edges[3]) continue;
            }
            const auto screen=projectLightRectangle(edges,*projection,sliceFront,sliceBack);
            if (visibleLightRectangle(screen)) append(light.index,screen,z,z);
        }
    }
    unsigned columns,rows;
    const auto span=[&](const PixelSpan& bin) {
        const auto b=bin.pixels;
        return Span{b.x0>>tileShift,b.x1>>tileShift,b.y0>>tileShift,b.y1>>tileShift,b.z0,b.z1};
    };
    std::size_t count,cells;
    for (;;) {
        const unsigned edge=1u<<tileShift;
        columns=(width+edge-1u)/edge;
        rows=(height+edge-1u)/edge;
        cells=std::size_t(columns)*rows*slices;
        count=0;
        for (const auto& light:spans) {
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
        for (const auto& light:spans) {
            const auto b=span(light);
            for (unsigned z=b.z0;z<=b.z1;++z) for (unsigned y=b.y0;y<=b.y1;++y) {
                auto* first=ranges.data()+(std::size_t(z)*rows+y)*columns+b.x0;
                for (unsigned x=b.x0;x<=b.x1;++x,++first) record(*first,light.light);
            }
        }
    };
    visit([](auto& range,unsigned) { ++range[1]; });
    unsigned offset=0,peakLights=0;
    for (auto& range:ranges) {
        peakLights=std::max(peakLights,range[1]);
        range[0]=offset;
        offset+=range[1];
        range[1]=0;
    }
    indices.resize(std::max(std::size_t{1},count));
    visit([&](auto& range,unsigned light) { indices[range[0]+range[1]++]=light; });
    return {columns,rows,tileShift,slices,count,peakLights};
}

} // namespace rf::gfx::detail
