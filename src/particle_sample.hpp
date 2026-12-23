#pragma once

#include <frontier/renderer.hpp>
#include <algorithm>
#include <cmath>

namespace rf::gfx {

// Culling, transparent sorting and drawing must see the same point on the
// trajectory. Keep the submitted launch state intact for subsequent views.
struct SampledSprite {
    V3 position,velocity;
    Color color;
    float size,rotation,stretch,softness,age;
    ParticleStyle style;
    bool ballistic;
};

inline SampledSprite sampleSprite(const ParticleSprite& source) {
    SampledSprite out{source.position,source.velocity,source.color,source.size,source.rotation,
        source.stretch,source.softness,source.age,source.style,source.flight.has_value()};
    if (!source.flight) return out;
    const auto& flight=*source.flight;
    const float t=std::max(0.f,flight.time);
    const V3 gravity{0.f,flight.gravity,0.f};
    if (flight.drag<.015f) {
        out.position+=(source.velocity+gravity*(.5f*t))*t;
        out.velocity+=gravity*t;
    } else {
        // expm1 retains short steps. The same value gives the change in
        // velocity and the integral of the drag term.
        const V3 drift=flight.wind+gravity/flight.drag;
        const V3 initial=source.velocity-drift;
        const float change=std::expm1(-flight.drag*t);
        out.position+=drift*t+initial*(-change/flight.drag);
        out.velocity+=initial*change;
    }
    if (dot(flight.surfaceNormal,flight.surfaceNormal)>.5f) {
        const float h=dot(out.position,flight.surfaceNormal)-flight.surfaceHeight;
        const float u=std::clamp((h-.006f)/.020f,0.f,1.f);
        out.color.a*=u*u*(3.f-2.f*u);
    }
    const float life=std::max(0.f,1.f-source.age);
    out.color.a*=std::sqrt(life)*(out.style==ParticleStyle::Spark?1.f:life);
    // Limit a newborn streak to the part of its shutter interval since
    // impact. Otherwise its tail can extend through the struck surface.
    if (out.style==ParticleStyle::Spark && out.size>0.f)
        out.stretch=std::min(out.stretch,.5f*t/out.size);
    if (out.style==ParticleStyle::WaterMist) out.size*=1.f+1.65f*out.age;
    if (out.style==ParticleStyle::Smoke) out.size*=1.f+2.65f*out.age;
    return out;
}

// Limit shaded area as the chase camera enters a plume. Apply this to
// a sampled copy only. The physics and the next camera keep the full plume.
// Projected area is expressed in squared viewport heights, so changing
// render scale cannot switch a cloud on or off.
inline bool filterVapour(SampledSprite& p,const Camera& camera,float focal) {
    if (p.style!=ParticleStyle::WaterMist && p.style!=ParticleStyle::Smoke && p.style!=ParticleStyle::Steam)
        return true;
    const float depth=dot(p.position-camera.position,camera.direction);
    if (depth<=camera.nearPlane || p.size<=0.f || p.color.a<.001f) return false;
    const float diameter=p.size*focal/depth;
    const float along=dot(p.velocity,camera.direction);
    const float planar=std::sqrt(std::max(0.f,dot(p.velocity,p.velocity)-along*along));
    const float area=diameter*diameter*(1.f+std::clamp(planar*p.stretch,0.f,32.f));
    if (area<=.12f*.12f) return true;
    if (area>=.80f*.80f) return false;
    // Unit slope at 12%. The equivalent diameter approaches 22% smoothly.
    const float span=std::sqrt(area);
    const float excess=span-.12f;
    p.size*=(.12f+excess/(1.f+10.f*excess))/span;
    const float t=std::clamp((span-.25f)/.55f,0.f,1.f);
    p.color.a*=1.f-t*t*(3.f-2.f*t);
    return p.color.a>=.001f;
}

// Draw a streak from the particle's past position to its incandescent tip.
// The perspective derivative cancels motion directly along the eye ray,
// including at the edges of a wide-angle lens. Keep the final motion in
// the camera plane so the same sprite basis works on all three backends.
inline void projectSpark(SampledSprite& p,const Camera& camera,float inverseProjectionHeight) {
    const auto ray=p.position-camera.position;
    const float depth=dot(ray,camera.direction);
    if (depth<=0.f || p.size<=0.f) return;
    p.velocity=p.velocity-ray*(dot(p.velocity,camera.direction)/depth);
    const float speed=length(p.velocity);
    const float travel=speed>.01f?p.size*std::clamp(speed*p.stretch,0.f,32.f):0.f;
    const float radius=std::max(p.size,1.55f*depth*inverseProjectionHeight);
    // Keep fine filaments resolved during jitter and compensate for the
    // enlarged projected area instead of making distant sparks brighter.
    p.color.a*=(p.size/radius)*((p.size+travel)/(radius+travel));
    p.position=p.position-p.velocity*(.74f*travel/std::max(.01f,speed));
    p.size=radius;
    p.stretch=travel/(radius*std::max(.01f,speed));
    p.rotation=0.f;
}

} // namespace rf::gfx
