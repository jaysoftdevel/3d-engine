#include "scene_state.hpp"
#include "frontier/detail/light_shape.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace rf::gfx::dx12 {

void tileLights(FrameScratch& scratch,Frame& frame,std::span<const Light> lights,const Mat4& view,
    const Mat4& projection,float nearPlane,float farPlane,const SceneTargets& targets,Statistics* stats) {
    auto& queue=scratch.queue;
    auto& bounds=scratch.projectedLights;
    bounds.clear();
    frame.lightGrid={};
    queue.lights.reserve(lights.size());
    bounds.reserve(lights.size());
    for (const auto& light:lights) {
        if (light.intensity<=0.f) continue;
        const auto direction=normalized(light.direction);
        const auto position=transformPoint(view,light.position);
        const auto volume=light.type==LightType::Spot?
            detail::spotlightBounds(position,transformVector(view,direction),light.radius,light.outerCone):
            VisibilityBounds{position,{light.radius,light.radius,light.radius}};
        const auto index=static_cast<unsigned>(queue.lights.size());
        const auto projected=detail::projectLightVolume(index,volume,projection,nearPlane,farPlane);
        if (!projected) continue;
        bounds.push_back(*projected);
        const float emitterRadius=std::min(light.radius,std::max(.015f,light.sourceRadiusMetres));
        queue.lights.push_back({vector4(light.position,light.radius),color4(light.color,light.intensity),
            vector4(direction,std::cos(light.outerCone)),
            {std::cos(light.innerCone),float(detail::packedLightShape(light)),
                float(light.falloff==LightFalloff::InverseSquare),emitterRadius},
            vector4(light.sourceSpan,light.contactShadowReach),vector4(light.sourceCrossSpan,light.fogScattering)});
    }
    if (bounds.empty()) return;
    const bool depthSlices=projection.m[11]!=0.f && bounds.size()>3u;
    const auto grid=detail::buildLightGrid(bounds,targets.width,targets.height,5u,depthSlices?12u:1u,true,
        1u<<20u,queue.tileRanges,queue.tileLights);
    frame.lightGrid={grid.columns,grid.rows,1u<<grid.shift,grid.slices};
    if (stats) {
        stats->lightClusterDepthSlices=grid.slices;
        stats->lightTileReferences=static_cast<unsigned>(grid.references);
        stats->lightClusters=static_cast<unsigned>(queue.tileRanges.size());
        for (const auto& range:queue.tileRanges)
            stats->maxLightsPerCluster=std::max(stats->maxLightsPerCluster,range[1]);
    }
}

Mat4 shadowMatrix(const Camera& camera,const Environment& env,float range,unsigned edge,
    Float4& filter) {
    const auto sun=normalized(env.sunDirection);
    auto center=camera.position+camera.direction*(range*.25f);
    const auto axes=lookAt(sun,{});
    const auto right=matrixRow(axes,0),up=matrixRow(axes,1);
    const float texelSize=2.f*range/float(edge);
    constexpr float nearPlane=.1f;
    const float farPlane=range*3.f+64.f;
    filter={1.f/float(edge),.9f,texelSize/(farPlane-nearPlane),texelSize};
    for (const auto axis:{right,up}) {
        const float coordinate=dot(center,axis);
        center+=axis*(std::round(coordinate/texelSize)*texelSize-coordinate);
    }
    const auto view=lookAt(center+sun*(range+32.f),center);
    return orthographic(-range,range,-range,range,nearPlane,farPlane)*view;
}

} // namespace rf::gfx::dx12
