#pragma once

#include <frontier/culling.hpp>
#include <algorithm>
#include <cstdint>

namespace rf::gfx::detail {

// Estimate visible solid coverage from the same world boxes used for culling.
// The largest face is a cheap upper estimate for long edge-on objects. Cap
// each contribution so a road slab crossing the camera cannot decide a frame.
struct CameraDepthCost {
    float projectionArea;
    float screens{};
    unsigned solids{};
    std::uint64_t triangles{};

    float add(V3 half,float depth,unsigned elements) noexcept {
        const float face=std::max(half.x*half.y,std::max(half.x,half.y)*half.z);
        const float coverage=std::min(.375f,face*projectionArea/std::max(.01f,depth*depth));
        screens+=coverage;
        ++solids;
        triangles+=elements/3u;
        return coverage;
    }

    bool worthwhile(unsigned width,unsigned height) const noexcept {
        // A prepass repeats the vertex work. Require several layers of
        // estimated solid coverage and reject vertex-heavy small viewports.
        if (solids<16 || screens<(solids<96?5.f:2.75f)) return false;
        const auto pixels=std::uint64_t(width)*height;
        return pixels>=256u*144u && triangles<=pixels*4u;
    }
};

} // namespace rf::gfx::detail
