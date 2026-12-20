#pragma once
#include "../renderer.hpp"

namespace rf::gfx {
// Broad-scale cloud shadow for the directional light. The screen shader adds
// sub-cloud detail. Sampling only the main lobes here prevents high frequency
// changes in the car's lighting while it drives beneath a cloud edge.
inline float cloudTransmission(const Environment& environment,V3 direction,V3 eye={}) {
    const auto& air=environment.atmosphere;
    direction=normalized(direction);
    const float height=air.cloudBase+.31f*air.cloudThickness-eye.y;
    if (!air.enabled || air.clouds==Quality::Off || air.cloudCoverage<=0.f || air.cloudDensity<=0.f ||
        air.cloudThickness<=0.f || direction.y<=.01f || height<=0.f) return 1.f;
    // Keep the hash, layer orientation and wind in sync with celestial_model.inc.
    const auto corner=[](std::uint32_t key) {
        key=(key^(key>>16u))*0x7feb352du;
        return float((key^(key>>15u))&65535u)/65535.f;
    };
    const auto noise=[&](float x,float z) {
        const float u=std::floor(x),v=std::floor(z);
        const auto key=std::uint32_t(int(u))*1664525u+std::uint32_t(int(v))*1013904223u;
        const float fx=x-u,fz=z-v;
        const float sx=fx*fx*(3.f-2.f*fx),sz=fz*fz*(3.f-2.f*fz);
        return mix(mix(corner(key),corner(key+1664525u),sx),
            mix(corner(key+1013904223u),corner(key+1015568748u),sx),sz);
    };
    const float path=height/std::sqrt(direction.y*direction.y+.0025f);
    const auto p=(eye+direction*path-air.wind*(air.time*.62f))*.0042f;
    const float x=.83f*p.x-.56f*p.z,z=.56f*p.x+.83f*p.z;
    const float field=.5f+.56f*(noise(x,z)-.5f)+.26f*(noise(1.63f*x+1.24f*z+4.3f,1.63f*z-1.24f*x-3.1f)-.5f);
    const float mass=clamp((field-(.812f-.64f*air.cloudCoverage)+.066f)/.273f);
    const float opacity=1.f-std::exp(-mass*mass*(3.f-2.f*mass)*air.cloudDensity*
        (1.5f+.048f*air.cloudThickness)*(1.4f-.4f*direction.y));
    const float heightFade=clamp((direction.y-.015f)/.151f);
    return 1.f-opacity*heightFade*heightFade*(3.f-2.f*heightFade);
}
} // namespace rf::gfx
