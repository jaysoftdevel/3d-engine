#pragma once

#include <frontier/culling.hpp>
#include <algorithm>
#include <array>

namespace rf::gfx::detail {

// Dirty regions on one 8 x 8 shadow tile. A single scissor on a diagonal
// scroll redraws almost the entire map. Allow one extra traversal only if
// it eliminates a substantial amount of intact depth.
struct PageRect {
    int x0=8,y0=8,x1=0,y1=0;
    int area() const { return x1<=x0 || y1<=y0 ? 0 : (x1-x0)*(y1-y0); }
    void add(int x,int y) {
        x0=std::min(x0,x);
        y0=std::min(y0,y);
        x1=std::max(x1,x+1);
        y1=std::max(y1,y+1);
    }
};
inline std::array<PageRect,2> redrawRegions(const std::array<bool,64>& dirty,bool full) {
    if (full) return {PageRect{0,0,8,8},PageRect{}};
    PageRect all;
    int count=0;
    for (int i=0;i<64;++i) if (dirty[i]) {
        all.add(i%8,i/8);
        ++count;
    }
    std::array<PageRect,2> best{all,PageRect{}};
    const int minSaving=std::max(8,(all.area()+2)/3);
    int limit=all.area()-minSaving;
    if (count>limit) return best;
    // Search all 14 straight cuts, tightening both rectangles to their
    // contents. Cuts are disjoint, including their scissor boundaries.
    for (int axis=0;axis<2;++axis) for (int cut=1;cut<8;++cut) {
        std::array<PageRect,2> candidate{};
        for (int i=0;i<64;++i) if (dirty[i]) {
            const int x=i%8,y=i/8;
            candidate[(axis?y:x)>=cut].add(x,y);
        }
        const int area=candidate[0].area()+candidate[1].area();
        if (area>limit) continue;
        best=candidate;
        if (area==count) return best;
        limit=area-1;
    }
    return best;
}

// Extrude the camera's guarded side planes toward the sun. A receiver
// inside a plane can only cast a ray farther inside when the dot product
// is positive. Other planes must remain open to offscreen shadow casters.
// Use only for camera-space consumers (including view-aligned froxels).
struct SunReceiverHull {
    CullingFrustum frustum;
    int mask{};
    float padding;
    SunReceiverHull(const Mat4& guardedView,V3 sun,float texelSize)
        : frustum(guardedView),padding(0.10f+52.f*texelSize) {
        const auto planes=frustumPlanes(guardedView);
        for (int i=0;i<4;++i) {
            const auto& p=planes[i];
            if (dot(V3{p[0],p[1],p[2]},sun)>.0001f) mask|=1<<i;
        }
    }
    bool contributes(const VisibilityBounds& caster) const {
        // Cover penumbra, receiver offset and slope-corrected depth taps.
        // The shader limits slope to ten depth texels per XY tap. The
        // largest tap has L1 length below 4.4, leaving eight texels of slack.
        const V3 extra{padding,padding,padding};
        return frustum.clip({caster.center,caster.halfExtent+extra},mask)!=CullingFrustum::outside;
    }
};

} // namespace rf::gfx::detail
