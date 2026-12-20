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
    if (out.style==ParticleStyle::WaterMist) out.size*=1.f+1.65f*out.age;
    if (out.style==ParticleStyle::Smoke) out.size*=1.f+2.65f*out.age;
    return out;
}

} // namespace rf::gfx
