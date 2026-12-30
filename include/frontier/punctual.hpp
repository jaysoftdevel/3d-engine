#pragma once
#include "renderer.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rf::gfx {
inline bool punctual(const Light& l) {
    return l.falloff==LightFalloff::Punctual || l.type==LightType::Directional;
}
inline bool vehicleLowBeam(const Light& l) {
    return l.type==LightType::Spot && (l.spotPattern==SpotPattern::LowBeam ||
        l.spotPattern==SpotPattern::TrafficLowBeam);
}
inline void validatePunctual(const Light& l) {
    if (!punctual(l)) return;
    if (!(l.radius>=0.f && l.intensity>=0.f) || !std::isfinite(l.radius) || !std::isfinite(l.intensity) ||
        (l.type==LightType::Spot && !(l.innerCone>=0.f && l.outerCone>l.innerCone && l.outerCone<=pi*.5f)) ||
        (l.type!=LightType::Point && !(length(l.direction)>0.f && std::isfinite(length(l.direction)))) ||
        (l.spotPattern!=SpotPattern::Circular && !vehicleLowBeam(l)))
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
        l.sourceSpan=l.sourceCrossSpan={};
    } else {
        l.position=transformPoint(world,l.position);
        l.sourceSpan=transformVector(world,l.sourceSpan);
        l.sourceCrossSpan=transformVector(world,l.sourceCrossSpan);
        if (!std::isfinite(length(l.sourceSpan)) || !std::isfinite(length(l.sourceCrossSpan)))
            throw std::invalid_argument("Invalid punctual source extent");
    }
    if (l.type!=LightType::Point) {
        const auto axis=transformVector(world,l.direction);
        const float len=length(axis);
        if (!(len>0.f && std::isfinite(len))) throw std::invalid_argument("Degenerate punctual light axis");
        l.direction=axis/len;
    }
    return l;
}

// Mirror lightAngularWeight in dx12/shaders/light_distribution.inc.
// ray and forward are normalized. The inner/outer pair of circular KHR
// lights is unaffected by this vehicle-specific submission profile.
inline float lowBeamWeight(V3 ray,V3 forward,float outerCosine) {
    const float alignment=dot(ray,forward);
    if (alignment<=outerCosine) return 0.f;
    const auto right=normalized({forward.z,0.f,-forward.x});
    const float side=dot(ray,right)/alignment;
    const float elevation=dot(ray,cross(forward,right))/alignment;
    const auto smooth=[](float lo,float hi,float x) {
        const float u=clamp((x-lo)/(hi-lo));
        return u*u*(3.f-2.f*u);
    };
    // A broad central band blends into the shoulders independently of
    // the vertical cutoff. Only the final few degrees meet the cone bound.
    const float flank=side*side;
    const float rim2=outerCosine*outerCosine;
    const float lateral2=flank*rim2/std::max(.0001f,1.f-rim2);
    const float shoulder=(1.f-smooth(0.f,1.f,lateral2))/(1.f+4.5f*flank);
    const float edge=smooth(outerCosine,outerCosine+.025f,alignment);
    const float cutoff=-.005f+.003f*smooth(.04f,.19f,side)-.007f*flank;
    const float top=1.f-smooth(cutoff-.012f,cutoff+.008f,elevation);
    const float slope=(elevation+.011f)*29.f;
    const float vertical=1.f/(1.f+slope*slope);
    // Fill the foreground without a bright pool directly below the lens.
    const float apron=.038f/(1.f+25.f*elevation*elevation);
    return top*edge*shoulder*vertical*(.962f*vertical+apron);
}

// Additional optical falloff on top of inverse square attenuation. A missing
// KHR range retains a continuous tail. A finite range fades to zero slope.
inline float lowBeamRangeWeight(float distance2,float radiusMetres) {
    const float roll=1.f/(1.f+distance2/(55.f*55.f));
    if (radiusMetres<=0.f) return roll;
    const float q=distance2/(radiusMetres*radiusMetres);
    const float u=clamp((q-.0625f)/.9375f);
    return roll*(1.f-u*u*(3.f-2.f*u));
}

// CPU mirror of the shared GLSL/HLSL photometry, also used by D3D11 mist.
inline float punctualWeight(const Light& l,V3 receiver) {
    if (l.type==LightType::Directional) return 1.f;
    auto ray=receiver-l.position;
    const auto span=l.sourceSpan,crossSpan=l.sourceCrossSpan;
    const float a=dot(span,span), b=dot(crossSpan,crossSpan);
    const float center2=dot(ray,ray),far2=256.f*(a+b);
    float nearWeight=0.f;
    if (a>=1.e-6f && center2<far2) {
        auto onPlane=ray;
        if (l.type==LightType::Spot) {
            const auto plane=cross(span,crossSpan);
            const float denom=dot(plane,l.direction);
            if (denom*denom>.0004f*dot(plane,plane))
                onPlane=onPlane-l.direction*(dot(plane,ray)/denom);
        }
        const auto shift=span*std::clamp(dot(onPlane,span)/a,-1.f,1.f)+
            crossSpan*std::clamp(dot(onPlane,crossSpan)/std::max(b,1.e-10f),-1.f,1.f);
        const float u=center2/far2;
        nearWeight=1.f-u*u*(3.f-2.f*u);
        ray=ray-shift*nearWeight;
    }
    const float d2=dot(ray,ray);
    if (d2<=0.f) return 0.f;
    float falloff=1.f;
    if (l.radius>0.f) {
        const float q=d2/(l.radius*l.radius);
        falloff=std::max(0.f,1.f-q*q);
    }
    if (l.type==LightType::Spot) {
        const float rim=std::cos(l.outerCone);
        if (vehicleLowBeam(l)) {
            falloff*=lowBeamWeight(ray/std::sqrt(d2),l.direction,rim)*lowBeamRangeWeight(d2,l.radius);
        } else {
            const float x=dot(ray,l.direction)/std::sqrt(d2);
            const float w=std::clamp((x-rim)/std::max(1.e-7f,std::cos(l.innerCone)-rim),0.f,1.f);
            falloff*=w*w;
        }
    }
    if (nearWeight>0.f) {
        const float spread=d2/std::max(1.e-10f,std::sqrt((d2+a)*(d2+b)));
        falloff*=1.f+nearWeight*(spread-1.f);
    }
    return falloff/std::max(1.e-10f,d2);
}
} // namespace rf::gfx
