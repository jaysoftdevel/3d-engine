#pragma once

#include <frontier/math.hpp>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace jsd {
struct SurfacePoint {
    rf::V3 position;
    float u{},v{};
};
using SurfacePolygon=std::vector<SurfacePoint>;

// Subtract a convex XZ footprint. A footprint's winding must face up.
// The remaining convex polygons retain the height and UVs of the subject.
void subtractFootprint(std::vector<SurfacePolygon>& subject,std::span<const rf::V3> footprint);
bool footprintsOverlap(std::span<const rf::V3> a,std::span<const rf::V3> b);
// The interval along the segment lying in or on the convex footprint, in [0,1].
std::optional<std::pair<float,float>> footprintInterval(rf::V3 from,rf::V3 to,std::span<const rf::V3> footprint);
}
