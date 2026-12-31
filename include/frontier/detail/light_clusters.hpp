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

// Additional conservative bounds for perspective light lists. Intersect
// each depth slab with the sphere's projected tangents and the four sides
// of a pyramid enclosing the spotlight. All coordinates here are unjittered.
struct LightSliceClip {
    std::array<float,4> screen{-1.f,-1.f,1.f,1.f};
    std::array<std::array<float,4>,4> planes{};
    unsigned count{};

    LightSliceClip(const ProjectedLight& light,const Light& source,V3 direction,
        const Mat4& view,const Mat4& projection) {
        const auto& m=projection.m;
        if (!light.viewEdges || !(m[0]>0.f && m[5]>0.f) || m[11]!=-1.f || m[15]!=0.f ||
            m[1]!=0.f || m[4]!=0.f || m[3]!=0.f || m[7]!=0.f || m[12]!=0.f || m[13]!=0.f) return;
        const auto p=light.origin;
        if (light.radius>0.f && -p.z>light.radius+.05f) {
            std::array<float,4> bounds;
            if (lightBounds(p,light.radius+.04f,0.f,m[0],m[5],bounds,-m[8],-m[9])) screen=bounds;
        }
        if (source.type!=LightType::Spot || !(source.outerCone>0.f && source.outerCone<pi*.5f-.002f) ||
            dot(direction,direction)<.99f) return;
        const auto right=normalized(V3{direction.z,0.f,-direction.x});
        if (dot(right,right)<.99f) return;
        const auto up=cross(direction,right);
        // KHR strip lights can move the ray's origin up to the edge of the
        // emitting aperture. Leave a further margin for world-space rounding.
        const float pad=.04f+(source.falloff==LightFalloff::Punctual?
            length(source.sourceSpan)+length(source.sourceCrossSpan):0.f);
        const auto add=[&](V3 normal) {
            const auto n=transformVector(view,normalized(normal));
            const float x=n.x/m[0],y=n.y/m[5];
            planes[count++]={x,y,x*m[8]+y*m[9]-n.z,pad-dot(n,p)};
        };
        const float slope=std::tan(source.outerCone+.001f);
        add(direction*slope+right);
        add(direction*slope-right);
        // lightAngularWeight in light_distribution.inc gives dipped beams
        // zero energy above -.005 + .003 + .008. Roadway optics use a
        // symmetric 1.32 cutoff. Keep the larger cone margin for other lamps.
        const bool dipped=source.spotPattern==SpotPattern::LowBeam || source.spotPattern==SpotPattern::TrafficLowBeam;
        const float vertical=source.spotPattern==SpotPattern::Roadway?std::min(slope,1.321f):slope;
        add(direction*vertical+up);
        add(direction*(dipped?std::min(vertical,.007f):vertical)-up);
    }

    bool intersect(std::array<float,4>& rect,float front,float back) const {
        rect[0]=std::max(rect[0],screen[0]);
        rect[1]=std::max(rect[1],screen[1]);
        rect[2]=std::min(rect[2],screen[2]);
        rect[3]=std::min(rect[3],screen[3]);
        for (unsigned i=0;i<count;++i) {
            // In screen space the plane is a*x + b*y + c + d/depth >= 0.
            // Maximize over the slab and the other axis to overestimate
            // each edge. No depth sample or prior-frame visibility is needed.
            const auto [a,b,c,d]=planes[i];
            const float offset=c+d/(d>0.f?front:back)+.0001f;
            const float x=a*(a>0.f?rect[2]:rect[0]);
            const float y=b*(b>0.f?rect[3]:rect[1]);
            if (offset+x+y<0.f) return false;
            if (a>.0001f) rect[0]=std::max(rect[0],-(offset+y)/a);
            if (a<-.0001f) rect[2]=std::min(rect[2],-(offset+y)/a);
            if (b>.0001f) rect[1]=std::max(rect[1],-(offset+x)/b);
            if (b<-.0001f) rect[3]=std::min(rect[3],-(offset+x)/b);
        }
        return rect[0]<=rect[2] && rect[1]<=rect[3];
    }
};

struct LightGrid {
    unsigned columns, rows, shift, slices;
    std::size_t references; // Logical tile visits. Identical runs can share stored indices.
    unsigned peakLights;
};

inline unsigned lightDepthSlice(float viewDepth,unsigned slices) {
    return std::min(unsigned(std::log2(std::max(1.f,viewDepth))),slices-1u);
}

inline LightGrid buildLightGrid(std::span<const ProjectedLight> lights,unsigned width,unsigned height,
    unsigned tileShift,unsigned slices,bool topDown,std::size_t referenceBudget,
    std::vector<std::array<unsigned,2>>& ranges,std::vector<unsigned>& indices,const Mat4* projection=nullptr,
    std::span<const LightSliceClip> clips={}) {
    referenceBudget=std::max({std::size_t{1},referenceBudget,lights.size()});
    slices=std::min(slices,unsigned(referenceBudget/std::max(std::size_t{1},lights.size())));
    struct Span { unsigned x0,x1,y0,y1,z0,z1; };
    struct PixelSpan { Span pixels; unsigned light; };
    // Keep scratch capacity on the render thread. Building grids for different
    // views is sequential on that thread, and each view rebuilds the spans.
    thread_local std::vector<PixelSpan> spans,clipped;
    spans.clear();
    clipped.clear();
    const auto append=[&](auto& list,unsigned light,const std::array<float,4>& screen,unsigned z0,unsigned z1) {
        const auto pixel=[](float ndc,unsigned resolution) {
            return std::min(resolution-1u,unsigned(std::clamp(ndc*.5f+.5f,0.f,1.f)*float(resolution)));
        };
        const auto [left,bottom,right,top]=screen;
        list.push_back({{pixel(left,width),pixel(right,width),pixel(topDown?-top:bottom,height),
            pixel(topDown?-bottom:top,height),z0,z1},light});
    };
    for (const auto& light:lights) {
        const bool tighten=slices>1u && projection && projection->m[11]!=0.f && light.viewEdges;
        // Allow for rounding differences in the shader's logarithmic slice selection.
        constexpr float depthSlack=2.e-6f;
        const unsigned z0=lightDepthSlice(light.nearDepth*(1.f-depthSlack),slices);
        const unsigned z1=lightDepthSlice(light.farDepth*(1.f+depthSlack),slices);
        if (!tighten || (z0==z1 && light.radius<=0.f)) {
            append(spans,light.index,light.screen,z0,z1);
            if (!clips.empty()) clipped.push_back(spans.back());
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
            auto screen=projectLightRectangle(edges,*projection,sliceFront,sliceBack);
            if (!visibleLightRectangle(screen)) continue;
            append(spans,light.index,screen,z,z);
            if (!clips.empty() && (light.index>=clips.size() || clips[light.index].intersect(screen,sliceFront,sliceBack)))
                append(clipped,light.index,screen,z,z);
        }
    }
    unsigned columns,rows;
    const auto span=[&](const PixelSpan& bin) {
        const auto b=bin.pixels;
        return Span{b.x0>>tileShift,b.x1>>tileShift,b.y0>>tileShift,b.y1>>tileShift,b.z0,b.z1};
    };
    std::size_t rowVisits=0;
    const auto referenceCount=[&]() {
        rowVisits=0;
        std::size_t count=0;
        for (const auto& light:spans) {
            const auto b=span(light);
            const auto across=std::size_t(b.y1-b.y0+1u)*(b.z1-b.z0+1u);
            rowVisits+=across;
            count+=across*(b.x1-b.x0+1u);
        }
        return count;
    };
    std::size_t count,cells;
    for (;;) {
        const unsigned edge=1u<<tileShift;
        columns=(width+edge-1u)/edge;
        rows=(height+edge-1u)/edge;
        cells=std::size_t(columns)*rows*slices;
        count=referenceCount();
        // Widen the cells when upload storage is tight. A wider cell can add
        // candidates to the pixel's range test, and it preserves all valid lighting.
        if (count<=referenceBudget && cells<=referenceBudget) break;
        ++tileShift;
    }
    // Keep the existing tile size. Clipping before the budget test can
    // quadruple the grid every time a headlight crosses the viewport edge.
    if (!clips.empty()) {
        spans.swap(clipped);
        count=referenceCount();
    }
    ranges.assign(cells,{0u,0u});
    // Keep tile dimensions, depth slices, budgeting and candidate order
    // identical. While no rectangle starts or ends, all cells on the row
    // reference the very same ordered light list. Share that list on the GPU.
    // Tiny, sparse or narrow lists are cheaper to scatter directly.
    if (count>=8192u && columns>=8u && count>=cells/2u && rowVisits<=count/4u) {
        struct Row { unsigned first,limit; };
        thread_local std::vector<Row> occupied;
        occupied.assign(std::size_t(rows)*slices,Row{columns,0u});
        const auto eachRow=[&](auto&& record) {
            for (const auto& bin:spans) {
                const auto b=span(bin);
                for (unsigned z=b.z0;z<=b.z1;++z) for (unsigned y=b.y0;y<=b.y1;++y) {
                    const auto row=std::size_t(z)*rows+y;
                    record(row,ranges.data()+row*columns,b.x0,b.x1,bin.light);
                }
            }
        };
        // Temporary use of the output buffer as inclusive begin/end counts.
        eachRow([&](std::size_t row,auto* tiles,unsigned left,unsigned right,unsigned) {
            ++tiles[left][0];
            ++tiles[right][1];
            auto& extent=occupied[row];
            extent.first=std::min(extent.first,left);
            extent.limit=std::max(extent.limit,right+1u);
        });
        unsigned packed=0,peak=0;
        for (std::size_t row=0;row<occupied.size();++row) {
            auto* tiles=ranges.data()+row*columns;
            const auto [first,limit]=occupied[row];
            unsigned active=0;
            for (auto x=first;x<limit;) {
                active+=tiles[x][0];
                unsigned end=x+1u;
                // Split even when equal numbers of lights leave and enter.
                while (end<limit && !tiles[end-1u][1] && !tiles[end][0]) ++end;
                const auto closing=tiles[end-1u][1];
                tiles[x]={packed,end};
                peak=std::max(peak,active);
                packed+=active;
                active-=closing;
                x=end;
            }
        }
        indices.resize(packed);
        eachRow([&](std::size_t,auto* tiles,unsigned left,unsigned right,unsigned light) {
            for (auto x=left;x<=right;x=tiles[x][1]) indices[tiles[x][0]++]=light;
        });
        // The write cursor now points just past each list. Restore normal
        // (offset,count) pairs for all consumers, including fog and probes.
        unsigned offset=0;
        for (std::size_t row=0;row<occupied.size();++row) {
            auto* tiles=ranges.data()+row*columns;
            const auto [first,limit]=occupied[row];
            for (auto x=first;x<limit;) {
                const auto [next,end]=tiles[x];
                std::fill(tiles+x,tiles+end,std::array{offset,next-offset});
                offset=next;
                x=end;
            }
        }
        return {columns,rows,tileShift,slices,count,peak};
    }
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
