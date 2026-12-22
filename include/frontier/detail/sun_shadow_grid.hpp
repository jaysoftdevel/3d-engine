#pragma once

#include "frontier/math.hpp"
#include <algorithm>

namespace rf::gfx::detail {

// A tower behind the camera can shade a receiver in the nearest split.
// Expand only the light-depth interval, leaving the texel grid unchanged.
inline constexpr float sunCasterReach(float range) {
    return std::max(156.f,range*1.52f);
}

// Keep the shadow axes independent of camera position. Constructing a look-at
// target one metre from an eye kilometres from the origin loses enough precision
// to rotate the projection between cached pages.
struct SunShadowGrid {
    V3 right, up, sun;

    explicit SunShadowGrid(V3 direction) : sun(normalized(direction)) {
        if (length(sun) < .5f) sun = {0, 1, 0};
        // Rotate the overhead frame onto the sun by the shortest arc. This
        // also avoids a sudden change of up vector as the sun crosses zenith.
        if (sun.y > -.9f) {
            const float k = sun.x / (1.f + sun.y);
            right = normalized({1.f - sun.x * k, -sun.x, -sun.z * k});
        } else {
            right = normalized(cross(sun, {0, 0, 1}));
        }
        up = cross(sun, right);
    }

    Mat4 aligned(float x, float y, float depth) const {
        return {{right.x, up.x, sun.x, 0, right.y, up.y, sun.y, 0,
                 right.z, up.z, sun.z, 0, -x, -y, -depth, 1}};
    }

    // Pivot the moving daylight around a nearby fixed point. Otherwise a single
    // clock tick can sweep the grid several texels over a parked car far from
    // the world origin. At a sector seam blend only the sub-texel difference
    // between adjacent pivots, so camera vibration cannot switch whole grids.
    static float phase(V3 camera, V3 axis, float texel, double sector = 128.) {
        const auto shift = [texel, sector](float position, float component) {
            const double pivot = sector * std::round(double(position) / sector);
            const double distance = position - pivot;
            double offset = pivot * component;
            const double seam = std::abs(distance) - (sector * .5 - 1.);
            if (seam > 0.) {
                // Four steps over two metres bound cache invalidations on
                // a slow crossing and keep each change within 1/8 texel.
                const double blend = std::round(seam * 2.) / 4.;
                offset += blend * std::remainder(std::copysign(sector, distance) * component, texel);
            }
            return offset;
        };
        return float(std::remainder(shift(camera.x, axis.x) + shift(camera.z, axis.z), texel));
    }

    Mat4 snapped(V3 center, float texel, float toEye, V3 camera) const {
        const auto snap = [&](V3 axis, double offset) {
            const double distance = double(center.x) * axis.x + double(center.y) * axis.y + double(center.z) * axis.z;
            return float(std::round((distance - offset) / texel) * texel + offset);
        };
        return aligned(snap(right, phase(camera, right, texel)), snap(up, phase(camera, up, texel)), snap(sun, 0.) + toEye);
    }
};

} // namespace rf::gfx::detail
