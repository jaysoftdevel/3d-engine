#include "scene_state.hpp"
#include "frontier/detail/light_shape.hpp"
#include "frontier/detail/sun_shadow_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace rf::gfx::dx12 {

void tileLights(FrameScratch& scratch,Frame& frame,std::span<const Light> lights,const Mat4& view,
    const Mat4& projection,float nearPlane,float farPlane,const SceneTargets& targets,Statistics* stats) {
    auto& queue=scratch.queue;
    auto& bounds=scratch.projectedLights;
    bounds.clear();
    auto& clips=scratch.lightClips;
    clips.clear();
    const bool clip=projection.m[11]==-1.f && lights.size()>3u;
    if (clip) clips.reserve(lights.size());
    frame.lightGrid={};
    queue.lights.reserve(lights.size());
    bounds.reserve(lights.size());
    for (const auto& light:lights) {
        if (light.intensity<=0.f) continue;
        const auto direction=normalized(light.direction);
        const auto position=transformPoint(view,light.position);
        const auto index=static_cast<unsigned>(queue.lights.size());
        const auto projected=detail::projectEmitter(index,projection,nearPlane,farPlane,
                                                     position,transformVector(view,direction),light);
        if (!projected) continue;
        bounds.push_back(*projected);
        if (clip) clips.emplace_back(*projected,light,direction,view,projection);
        queue.contactLight|=light.contactShadowReach>=.08f;
        const float emitterRadius=std::min(light.radius,std::max(.015f,light.sourceRadiusMetres));
        // Invariant across all receivers. For KHR strips, bound the near
        // field from ribbonReceiverVector, padding for CPU/GPU rounding.
        // For finite inverse-square lamps, fold the area into the soft core.
        const float span2=dot(light.sourceSpan,light.sourceSpan)+dot(light.sourceCrossSpan,light.sourceCrossSpan);
        const float sourceMetric=punctual(light)?256.01f*span2:
            light.falloff==LightFalloff::Legacy?-1.f:emitterRadius*emitterRadius+span2/3.f;
        queue.lights.push_back({vector4(light.position,light.radius),color4(light.color,light.intensity),
            vector4(direction,std::cos(light.outerCone)),
            {std::cos(light.innerCone),float(detail::packedLightShape(light)),
                sourceMetric,punctual(light)?0.f:emitterRadius},
            vector4(light.sourceSpan,light.contactShadowReach),vector4(light.sourceCrossSpan,light.fogScattering)});
    }
    if (bounds.empty()) return;
    const bool depthSlices=projection.m[11]!=0.f && bounds.size()>3u;
    const auto grid=detail::buildLightGrid(bounds,targets.width,targets.height,5u,depthSlices?12u:1u,true,
        1u<<20u,queue.tileRanges,queue.tileLights,&projection,clips);
    frame.lightGrid={grid.columns,grid.rows,1u<<grid.shift,grid.slices};
    if (stats) {
        stats->lightClusterDepthSlices=grid.slices;
        stats->lightTileReferences=static_cast<unsigned>(grid.references);
        stats->lightClusters=static_cast<unsigned>(queue.tileRanges.size());
        stats->maxLightsPerCluster=std::max(stats->maxLightsPerCluster,grid.peakLights);
    }
}

Mat4 shadowMatrix(const Camera& camera,const Environment& env,float range,unsigned edge,
    Float4& filter) {
    const auto center=camera.position+camera.direction*(range*.25f);
    const float texelSize=2.f*range/float(edge);
    constexpr float nearPlane=.1f;
    // A far tower may shade the near split. Both splits need to reach
    // the same upstream casters even though their texel pitches differ.
    const float receivers=std::max(range,std::min(env.shadowDistance,250.f));
    const float lightDepth=range+detail::sunCasterReach(receivers);
    const float farPlane=lightDepth+range;
    filter={1.f/float(edge),.9f,texelSize/(farPlane-nearPlane),texelSize};
    const auto view=detail::SunShadowGrid(env.sunDirection).snapped(center,texelSize,lightDepth,camera.position);
    return orthographic(-range,range,-range,range,nearPlane,farPlane)*view;
}

} // namespace rf::gfx::dx12
