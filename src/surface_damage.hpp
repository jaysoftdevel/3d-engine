#pragma once

#include "frontier/renderer.hpp"
#include <cstdint>

namespace rf::gfx::detail {

struct SurfaceMarkBounds {
    float padding{};
    std::uint64_t stamp=1469598103934665603ull;
};

// Validate registered marks and derive render-culling and shadow-cache data.
SurfaceMarkBounds surfaceMarkBounds(std::span<const SurfaceMark> marks);

} // namespace rf::gfx::detail
