#pragma once
#include <algorithm>
#include <array>

namespace rf::gfx::detail {
// Permit longer road streaks without stretching the shutter on a still
// camera or increasing the per-pixel tap budget. Units are pixels at 1080p.
inline constexpr float shutterPixels(unsigned tier,float travel) {
    constexpr std::array radii{0.f,18.f,32.f,48.f,65.f};
    return radii[std::min(tier,4u)]*(1.f+.30f*std::clamp(travel,0.f,1.f));
}
inline constexpr float shutterFractionLimit(float travel) {
    return 1.35f+.25f*std::clamp(travel,0.f,1.f);
}
} // namespace rf::gfx::detail
