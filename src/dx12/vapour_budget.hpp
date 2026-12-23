#pragma once

#include <frontier/renderer.hpp>
#include <algorithm>
#include <cmath>

namespace rf::gfx::dx12 {

// The full-resolution D3D12 particle pass samples scene depth, shadows and
// clustered lights per fragment. Dense overlapping wakes can be expensive
// even with a small sprite count. Measure visible support in viewport
// heights squared, independent of resolution and previous-frame timing.
struct VapourBudget {
    float area{};

    static constexpr bool litCloud(ParticleStyle kind) {
        return kind==ParticleStyle::WaterMist || kind==ParticleStyle::Smoke || kind==ParticleStyle::Steam;
    }
    void include(ParticleStyle kind,float size,float extent,float depth,float focal) {
        if (!litCloud(kind) || depth<=0.f) return;
        const float k=focal/depth;
        area+=size*extent*k*k;
    }
    float radiusScale() const {
        constexpr float onset=.65f,limit=1.40f;
        if (area<=onset) return 1.f;
        const float extra=area-onset;
        const float allowed=onset+extra/(1.f+extra/(limit-onset));
        return std::sqrt(allowed/area);
    }
    static void apply(ParticleStyle kind,float scale,float& size,float& opacity) {
        if (!litCloud(kind) || scale>=1.f) return;
        // A little extra optical density compensates for smaller cloud
        // footprints. Retain every centre and the original depth ordering.
        size*=scale;
        opacity=std::min(1.f,opacity*(2.f-scale));
    }
};

} // namespace rf::gfx::dx12
