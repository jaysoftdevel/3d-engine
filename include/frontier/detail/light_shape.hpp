#pragma once

#include "../renderer.hpp"

namespace rf::gfx::detail {

// Bits 0 and 1 mark the spotlight and area emitter, bits 2 and 3 select the optic.
// Bit 4 keeps the light in the directly evaluated part of the lighting pass.
inline unsigned packedLightShape(const Light& light) {
    return unsigned(light.type==LightType::Spot) |
        (unsigned(dot(light.sourceSpan,light.sourceSpan)>=1.e-6f)<<1u) |
        (unsigned(light.spotPattern)<<2u) |
        (unsigned(light.stableDirectLighting)<<4u);
}

} // namespace rf::gfx::detail
