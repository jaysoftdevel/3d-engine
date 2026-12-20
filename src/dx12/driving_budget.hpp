#pragma once

#include <frontier/settings.hpp>
#include <algorithm>
#include <array>

namespace rf::gfx::dx12 {

// Only profiled, 30 Hz Ultra rendering opts into the interactive path. The
// native reference and fixed RTX captures deliberately use a zero target.
inline unsigned drivingTier(const GraphicsSettings& settings,const Capabilities& caps) {
    if (!caps.nativeDirect3D12 || !caps.nvidiaAdapter || !caps.hardwareRayTracing ||
        caps.rayTracingTier<11u || settings.gpuTargetHz!=30 || !settings.gpuProfiling ||
        settings.textureQuality!=TextureQuality::Ultra || settings.wireframe) return 0u;
    return settings.renderScale<.70f?3u:settings.renderScale<.90f?2u:1u;
}

struct DrivingBudget {
    unsigned width,height; // Maximum resolution of the reflection trace and ambient contact buffer.
    unsigned reflectionSteps,rayRange,fogSlices,aoQuality;
    float blurTaps,lensTaps;
    // Keep the near texel pitch at 6.25 cm for the entire adaptive range.
    unsigned nearEdge,farEdge;
    float nearRange;
};

inline constexpr DrivingBudget drivingBudget(unsigned tier) {
    constexpr std::array<DrivingBudget,4> levels{{
        {1280,720,0,320,48,4,25.f,24.f,2048,1536,64.f},
        {800,450,32,260,36,3,17.f,16.f,1536,1152,48.f},
        {672,378,26,220,32,2,15.f,14.f,1536,1152,48.f},
        {560,315,22,192,28,2,11.f,12.f,1536,1152,48.f}
    }};
    return levels[std::min(tier,3u)];
}

// Retain the output aspect for widescreen and portrait displays, rounding
// odd and very small extents up to at least one source texel.
inline std::array<unsigned,2> traceExtent(unsigned width,unsigned height,unsigned tier) {
    const auto limits=drivingBudget(tier);
    const auto halfWidth=(width+1u)/2u,halfHeight=(height+1u)/2u;
    const float scale=std::min({1.f,float(limits.width)/float(halfWidth),float(limits.height)/float(halfHeight)});
    return {std::max(1u,static_cast<unsigned>(float(halfWidth)*scale)),
            std::max(1u,static_cast<unsigned>(float(halfHeight)*scale))};
}

} // namespace rf::gfx::dx12
