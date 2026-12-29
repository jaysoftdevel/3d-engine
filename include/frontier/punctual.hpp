#pragma once
#include "renderer.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rf::gfx {
inline bool punctual(const Light& l) {
    return l.falloff==LightFalloff::Punctual || l.type==LightType::Directional;
}
inline void validatePunctual(const Light& l) {
    if (!punctual(l)) return;
    if (!(l.radius>=0.f && l.intensity>=0.f) || !std::isfinite(l.radius) || !std::isfinite(l.intensity) ||
        (l.type==LightType::Spot && !(l.innerCone>=0.f && l.outerCone>l.innerCone && l.outerCone<=pi*.5f)) ||
        (l.type!=LightType::Point && !(length(l.direction)>0.f && std::isfinite(length(l.direction)))) ||
        l.spotPattern!=SpotPattern::Circular)
        throw std::invalid_argument("Invalid punctual light parameters");
    for (float c:{l.color.r,l.color.g,l.color.b})
        if (!(c>=0.f && c<=1.f)) throw std::invalid_argument("Invalid punctual light color");
}

// Local emission is along -Z. Scale transforms the origin and axis, never
// intensity, range or half-angles. A directional source has no origin.
inline Light transformPunctual(Light l,const Mat4& world) {
    if (l.type==LightType::Directional) {
        l.position={};
        l.radius=0.f;
    } else l.position=transformPoint(world,l.position);
    if (l.type!=LightType::Point) {
        const auto axis=transformVector(world,l.direction);
        const float len=length(axis);
        if (!(len>0.f && std::isfinite(len))) throw std::invalid_argument("Degenerate punctual light axis");
        l.direction=axis/len;
    }
    return l;
}

// CPU mirror of the shared GLSL/HLSL photometry, also used by D3D11 mist.
inline float punctualWeight(const Light& l,V3 receiver) {
    if (l.type==LightType::Directional) return 1.f;
    const auto ray=receiver-l.position;
    const float d2=dot(ray,ray);
    if (d2<=0.f) return 0.f;
    float falloff=1.f;
    if (l.radius>0.f) {
        const float q=d2/(l.radius*l.radius);
        falloff=std::max(0.f,1.f-q*q);
    }
    if (l.type==LightType::Spot) {
        const float rim=std::cos(l.outerCone);
        const float x=dot(ray,l.direction)/std::sqrt(d2);
        const float w=std::clamp((x-rim)/std::max(1.e-7f,std::cos(l.innerCone)-rim),0.f,1.f);
        falloff*=w*w;
    }
    return falloff/std::max(1.e-10f,d2);
}
} // namespace rf::gfx
