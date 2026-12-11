#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace rf::gfx::detail {

// Match the native renderer's full-size reflection material attachment budget.
inline constexpr std::size_t reflectionSurfacePixels=16u*1024u*1024u;

inline std::pair<unsigned,unsigned> direct3DSceneExtent(unsigned outputWidth,unsigned outputHeight,
    float scale,unsigned textureLimit,bool reflections) {
    const double aspectPreservingScale=std::min(double(scale),
        double(textureLimit)/double(std::max(outputWidth,outputHeight)));
    const auto dimension=[&](unsigned output) {
        return static_cast<unsigned>(std::clamp(std::lround(output*aspectPreservingScale),1l,long(textureLimit)));
    };
    const unsigned width=dimension(outputWidth),height=dimension(outputHeight);
    const auto pixels=std::size_t(width)*height;
    if (!reflections || pixels<=reflectionSurfacePixels) return {width,height};
    // Keep the reflection pass and display resolution. Flooring leaves room
    // for the last row/column and preserves the pixel budget after rounding.
    const double factor=std::sqrt(double(reflectionSurfacePixels)/double(pixels));
    return {std::max(1u,static_cast<unsigned>(width*factor)),
            std::max(1u,static_cast<unsigned>(height*factor))};
}

} // namespace rf::gfx::detail
