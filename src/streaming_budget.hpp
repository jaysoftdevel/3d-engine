#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace rf::gfx::detail {

inline constexpr std::size_t streamMiB=1024u*1024u;
struct StreamingBudget {
    std::size_t meshes=96u*streamMiB, textureDetail=384u*streamMiB;
    std::size_t meshUpload=3u*streamMiB, directMipUpload=2u*streamMiB, copyMipUpload=0u;
};

inline constexpr StreamingBudget streamingBudget(std::uint64_t dedicated,std::uint64_t localBudget,
    std::uint64_t localUse,std::size_t residentMeshes,std::size_t textureDetail) {
    StreamingBudget out;
    // Missing process memory data is common on software or integrated devices.
    if (dedicated<6ull*1024ull*streamMiB || !localBudget) return out;
    const auto capacity=std::min(dedicated,localBudget);
    const auto free=localBudget>localUse?localBudget-localUse:0u;
    const auto reserve=std::max<std::uint64_t>(512u*streamMiB,capacity/6u);
    const auto room=free>reserve?free-reserve:0u;
    const std::size_t meshCap=std::max(out.meshes,static_cast<std::size_t>(std::min<std::uint64_t>(capacity/16u,768u*streamMiB)));
    const std::size_t textureCap=std::max(out.textureDetail,
        static_cast<std::size_t>(std::min<std::uint64_t>(capacity/6u,2048u*streamMiB)));
    // Allocate at most seven eighths of the remaining headroom across both caches.
    // Already resident assets retain their budget when headroom temporarily drops.
    out.meshes=std::clamp(std::min(residentMeshes,meshCap)+static_cast<std::size_t>(room/4u),out.meshes,meshCap);
    out.textureDetail=std::clamp(std::min(textureDetail,textureCap)+static_cast<std::size_t>(room/8u*5u),
        out.textureDetail,textureCap);
    if (room>=128u*streamMiB) {
        out.meshUpload=capacity>=8ull*1024ull*streamMiB?8u*streamMiB:5u*streamMiB;
        out.directMipUpload=3u*streamMiB;
        out.copyMipUpload=capacity>=8ull*1024ull*streamMiB?24u*streamMiB:12u*streamMiB;
    }
    return out;
}

} // namespace rf::gfx::detail
