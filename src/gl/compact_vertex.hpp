#pragma once

#include <frontier/renderer.hpp>
#include <cstdint>
#include <cstddef>
#include <cmath>

namespace rf::gfx::detail {

// Keep position and UV in float. Tunnel decks, paint and multi-km
// texture coordinates must meet exactly on adjacent mesh boundaries.
// Only the two naturally bounded attributes use normalized shorts.
struct CompactVertex {
    V3 p;
    std::int16_t nx,ny,nz,pad;
    std::uint16_t r,g,b,a;
    float u,v;

    static bool fits(const Vertex& x) {
        const auto n=x.n;
        const auto c=x.c;
        return std::abs(n.x)<=1.f && std::abs(n.y)<=1.f && std::abs(n.z)<=1.f &&
            dot(n,n)>.99f && c.r>=0.f && c.r<=1.f && c.g>=0.f && c.g<=1.f &&
            c.b>=0.f && c.b<=1.f && c.a>=0.f && c.a<=1.f;
    }
    static CompactVertex pack(const Vertex& x) {
        const auto normal=[](float v) { return std::int16_t(v*32767.f+(v>=0.f?.5f:-.5f)); };
        const auto color=[](float v) { return std::uint16_t(v*65535.f+.5f); };
        return {x.p,normal(x.n.x),normal(x.n.y),normal(x.n.z),0,
            color(x.c.r),color(x.c.g),color(x.c.b),color(x.c.a),x.u,x.v};
    }
    Vertex unpack() const {
        return {p,{nx/32767.f,ny/32767.f,nz/32767.f},
            {r/65535.f,g/65535.f,b/65535.f,a/65535.f},u,v};
    }
};
static_assert(sizeof(CompactVertex)==36 && offsetof(CompactVertex,p)==offsetof(Vertex,p));
}
