#include "surface_damage.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace rf::gfx {

namespace detail {
SurfaceMarkBounds surfaceMarkBounds(std::span<const SurfaceMark> marks) {
    SurfaceMarkBounds bounds;
    for (const auto& mark:marks) {
        for (const float value:{mark.center.x,mark.center.y,mark.center.z,mark.offset.x,mark.offset.y,
                mark.offset.z,mark.travel.x,mark.travel.y,mark.travel.z,mark.radius,mark.crumple}) {
            if (!std::isfinite(value)) throw std::invalid_argument("Nonfinite surface damage");
            bounds.stamp=(bounds.stamp^std::bit_cast<unsigned>(value))*1099511628211ull;
        }
        const float displacement=length(mark.offset);
        if (mark.radius<=0.f || mark.radius>5.f || displacement>mark.radius*.48f ||
            !std::isfinite(mark.abrasion) || mark.abrasion<0.f || mark.abrasion>1.f ||
            mark.crumple<0.f || mark.crumple>1.f)
            throw std::invalid_argument("Invalid surface mark radius, offset, abrasion or crumple");
        bounds.padding+=displacement*(1.f+.28f*mark.crumple);
    }
    return bounds;
}
} // namespace detail

V3 deformSurfacePoint(V3 point, std::span<const SurfaceMark> marks) {
    V3 result=point;
    for (const auto& mark:marks) {
        const auto relative=point-mark.center;
        if (mark.radius<=0.f) continue;
        const float radiusSquared=std::max(1e-12f,mark.radius*mark.radius);
        const float rangeSquared=dot(relative,relative)/radiusSquared;
        if (rangeSquared>=2.9f) continue;
        const float narrow=std::max(0.f,1.f-rangeSquared);
        float weight=narrow*narrow;
        const float depthSquared=dot(mark.offset,mark.offset);
        if (mark.crumple>0.f && depthSquared>=1e-10f) {
            const auto inward=mark.offset/std::sqrt(depthSquared);
            const auto travel=normalized(mark.travel);
            const auto projected=travel-inward*dot(travel,inward);
            const float tangentSquared=dot(projected,projected);
            if (tangentSquared>=1e-6f) {
                const auto tangent=projected/std::sqrt(tangentSquared);
                const auto across=cross(inward,tangent);
                const float span=dot(relative,across);
                // Match panelBend on all three rendering paths so the
                // mounted lights and plate move with the folded metal.
                const float along=dot(relative,tangent);
                const auto metric=relative-tangent*(.51f*along)-across*(.30f*span)
                    -inward*(.40f*dot(relative,inward));
                const float broad=std::max(0.f,1.f-dot(relative,metric)/radiusSquared);
                const float stripe=(span+.12f*along*along/mark.radius)/(.44f*mark.radius);
                const float crease=std::max(0.f,1.f-stripe*stripe);
                const float shoulder=(stripe*stripe-1.10f)*1.12f;
                const float fold=std::max(0.f,1.f-shoulder*shoulder);
                const float ridge=.84f+.44f*crease*crease-.18f*fold*fold;
                weight=std::lerp(weight,broad*broad*ridge,mark.crumple);
            }
        }
        result+=mark.offset*weight;
    }
    return result;
}

} // namespace rf::gfx
