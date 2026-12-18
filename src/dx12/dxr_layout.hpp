#pragma once
#include <frontier/renderer.hpp>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace rf::gfx::dx12::ray_layout {

// Indexed triangles with outward winding. The sole bottom-level structure
// is shared by all city blocks, independently of streamed raster LODs.
inline constexpr std::array<float,24> cube{
    -1,-1,-1, 1,-1,-1, 1,1,-1, -1,1,-1,
    -1,-1, 1, 1,-1, 1, 1,1, 1, -1,1, 1};
inline constexpr std::array<std::uint16_t,36> triangles{
    0,2,1,0,3,2, 4,5,6,4,6,7, 0,4,7,0,7,3,
    1,2,6,1,6,5, 0,1,5,0,5,4, 3,7,6,3,6,2};
inline constexpr unsigned limit=262144;

struct Material {
    std::array<float,4> base,emission;
};
static_assert(sizeof(Material)==32);

inline Material surface(const ReflectionBox& box) noexcept {
    const auto c=box.color,e=box.nightEmission;
    return {{c.r,c.g,c.b,std::clamp(.78f-.72f*box.litWindows,.22f,.78f)},{e.r,e.g,e.b,box.litWindows}};
}

inline unsigned mask(const ReflectionBox& box) noexcept {
    const auto h=box.halfExtent;
    // Area emitters and thin signs are visible to reflection rays but do
    // not cast solid rectangular sun shadows over the street.
    return h.x>=.5f && h.y>=.5f && h.z>=.5f ? 3u:1u;
}

inline void transform(float (&m)[3][4],const ReflectionBox& box) noexcept {
    const auto p=box.center,h=box.halfExtent;
    const auto c=std::cos(box.yaw),s=std::sin(box.yaw);
    // DXR expects three row vectors. This is the inverse of the atlas
    // world-to-local yaw followed by translation into city coordinates.
    m[0][0]=c*h.x; m[0][1]=0.f; m[0][2]=s*h.z; m[0][3]=p.x;
    m[1][0]=0.f; m[1][1]=h.y; m[1][2]=0.f; m[1][3]=p.y;
    m[2][0]=-s*h.x; m[2][1]=0.f; m[2][2]=c*h.z; m[2][3]=p.z;
}

inline bool supportsQueries(const Capabilities& c) noexcept {
    return c.nativeDirect3D12 && !c.nativeDirect3D11 && c.hardwareRayTracing &&
        c.rayTracingTier>=11u && c.shaderModel>=0x66 && c.bindlessTextures;
}

inline bool requestQuality(const GraphicsSettings& s,bool available,bool temporalUpscaling) noexcept {
    return available && temporalUpscaling && !s.wireframe &&
        s.antiAliasing==AntiAliasing::TAA && s.upscaler==Upscaler::Temporal &&
        s.textureQuality==TextureQuality::Ultra && std::abs(s.renderScale-2.f/3.f)<.0001f;
}
} // namespace rf::gfx::dx12::ray_layout
