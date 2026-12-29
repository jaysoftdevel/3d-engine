#pragma once

#include "../punctual.hpp"

namespace rf::gfx::detail {

// Bit 5 selects KHR attenuation. Bit 6 selects a parallel, infinite source.
// Bits 0 and 1 mark the spotlight and area emitter, bits 2 and 3 select the optic.
// Bit 4 keeps the light in the directly evaluated part of the lighting pass.
inline unsigned packedLightShape(const Light& light) {
    return unsigned(light.type==LightType::Spot) |
        (unsigned(dot(light.sourceSpan,light.sourceSpan)>=1.e-6f)<<1u) |
        (unsigned(light.spotPattern)<<2u) |
        (unsigned(light.stableDirectLighting || punctual(light))<<4u) |
        (unsigned(punctual(light))<<5u) |
        (unsigned(light.type==LightType::Directional)<<6u);
}

} // namespace rf::gfx::detail
