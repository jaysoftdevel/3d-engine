#include "jsd/surface_clip.hpp"

#include <algorithm>
#include <utility>

namespace jsd {
namespace {
float edgeDistance(rf::V3 point,rf::V3 a,rf::V3 b) {
    return rf::cross(b-a,point-a).y;
}

bool hasArea(const SurfacePolygon& polygon) {
    if (polygon.size()<3) return false;
    const auto origin=polygon.front().position;
    float twiceArea=0.f;
    for (std::size_t i=2;i<polygon.size();++i)
        twiceArea+=rf::cross(polygon[i-1].position-origin,polygon[i].position-origin).y;
    return std::abs(twiceArea)>1.e-6f;
}
}

bool footprintsOverlap(std::span<const rf::V3> a,std::span<const rf::V3> b) {
    if (a.size()<3 || b.size()<3) return false;
    const auto separated=[](std::span<const rf::V3> subject,std::span<const rf::V3> clip) {
        for (std::size_t edge=0;edge<clip.size();++edge) {
            if (std::ranges::none_of(subject,[&](rf::V3 p){
                return edgeDistance(p,clip[edge],clip[(edge+1)%clip.size()])>0.f;
            })) return true;
        }
        return false;
    };
    return !separated(a,b) && !separated(b,a);
}

std::optional<std::pair<float,float>> footprintInterval(rf::V3 from,rf::V3 to,std::span<const rf::V3> footprint) {
    if (footprint.size()<3) return {};
    float start=0.f,end=1.f;
    for (std::size_t edge=0;edge<footprint.size();++edge) {
        const auto a=footprint[edge],b=footprint[(edge+1)%footprint.size()];
        const float s=edgeDistance(from,a,b),t=edgeDistance(to,a,b);
        if (s<0.f && t<0.f) return {};
        if (s<0.f) start=std::max(start,s/(s-t));
        if (t<0.f) end=std::min(end,s/(s-t));
        if (end<=start) return {};
    }
    return std::pair{start,end};
}

void subtractFootprint(std::vector<SurfacePolygon>& subject,std::span<const rf::V3> footprint) {
    if (footprint.size()<3) return;
    std::vector<SurfacePolygon> result;
    for (auto& polygon:subject) {
        bool disjoint=false;
        for (std::size_t edge=0;edge<footprint.size() && !disjoint;++edge) {
            const auto a=footprint[edge],b=footprint[(edge+1)%footprint.size()];
            disjoint=std::ranges::none_of(polygon,[&](const SurfacePoint& p) {
                return edgeDistance(p.position,a,b)>0.f;
            });
        }
        if (disjoint) {
            result.push_back(std::move(polygon));
            continue;
        }
        auto inside=std::move(polygon);
        for (std::size_t edge=0;edge<footprint.size() && !inside.empty();++edge) {
            const auto a=footprint[edge],b=footprint[(edge+1)%footprint.size()];
            SurfacePolygon next,outside;
            auto previous=inside.back();
            float s=edgeDistance(previous.position,a,b);
            for (const auto& current:inside) {
                const float t=edgeDistance(current.position,a,b);
                if ((s<0.f && t>0.f) || (s>0.f && t<0.f)) {
                    const float cut=s/(s-t);
                    const SurfacePoint intersection{rf::mix(previous.position,current.position,cut),
                        rf::mix(previous.u,current.u,cut),rf::mix(previous.v,current.v,cut)};
                    next.push_back(intersection);
                    outside.push_back(intersection);
                }
                if (t>=0.f) next.push_back(current);
                if (t<=0.f) outside.push_back(current);
                previous=current;
                s=t;
            }
            if (hasArea(outside)) result.push_back(std::move(outside));
            inside=std::move(next);
        }
    }
    subject=std::move(result);
}
}
