#pragma once

#include "../renderer.hpp"

namespace rf::gfx::detail {

// Keep one shape word in both backends. Bit 0 is the spotlight flag, bit 1 the area emitter.
inline unsigned packedLightShape(const Light& light) {
    return unsigned(light.type==LightType::Spot) |
        (unsigned(dot(light.sourceSpan,light.sourceSpan)>=1.e-6f)<<1u) |
        (unsigned(light.spotPattern)<<2u);
}

} // namespace rf::gfx::detail
