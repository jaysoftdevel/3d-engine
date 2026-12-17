#include "scene_state.hpp"

#include <algorithm>
#include <functional>

namespace rf::gfx::dx12 {

void prepareFroxelFog(Frame& frame,FrameScratch& scratch,std::span<const FogVolume> regions,
    const CullingFrustum& frustum,const GraphicsSettings& settings,const SceneTargets& targets,
    float farPlane) {
    if (settings.volumetricFog<Quality::Medium) return;
    const auto quality=static_cast<unsigned>(settings.volumetricFog);
    const auto qualityOffset=quality-static_cast<unsigned>(Quality::Medium);
    const float range=std::min(farPlane,std::array{105.f,140.f,180.f}[qualityOffset]);
    auto& visible=scratch.queue.fogRegions;
    const V3 eye{frame.eyeTime[0],frame.eyeTime[1],frame.eyeTime[2]};
    using RankedRegion=std::pair<float,const FogVolume*>;
    std::array<RankedRegion,8> closest;
    closest.fill({std::numeric_limits<float>::max(),nullptr});
    for (const auto& region:regions) {
        const auto half=region.halfExtent;
        const float reach=distance(eye,region.position)-length(half);
        if (reach>=range || !frustum.intersects({region.position,half})) continue;
        const float score=reach/std::max(.01f,region.density);
        const auto insertion=std::ranges::lower_bound(closest,score,{},&RankedRegion::first);
        if (insertion==closest.end()) continue;
        std::move_backward(insertion,std::prev(closest.end()),closest.end());
        *insertion={score,&region};
    }
    for (const auto& entry:closest) {
        if (!entry.second) break;
        const auto& region=*entry.second;
        const auto positive=[](Color color,float w) {
            return Float4{std::clamp(color.r,0.f,20.f),std::clamp(color.g,0.f,20.f),std::clamp(color.b,0.f,20.f),w};
        };
        visible.push_back({vector4(region.position,std::min(.75f,region.density)),
            vector4(region.halfExtent,std::clamp(region.noiseScale,0.f,30.f)),
            positive(region.albedo,std::clamp(region.anisotropy,-.6f,.6f)),positive(region.emission,0.f),
            vector4(region.velocity)});
    }
    if (range<=.1f || (frame.aerial[0]<=0.f && visible.empty())) return;
    const auto cell=std::array{36u,30u,24u}[qualityOffset];
    const auto columns=std::min(144u,(targets.width+cell-1u)/cell);
    const auto rows=std::min(84u,(targets.height+cell-1u)/cell);
    frame.froxelGrid={columns,rows,std::array{24u,32u,48u}[qualityOffset],noIndex};
    const float probeScattering=settings.volumetricFog>=Quality::High && frame.irradianceResources[0]!=noIndex?
        (settings.volumetricFog==Quality::Ultra?.66f:.44f):0.f;
    frame.froxelOptions={range,6.f,static_cast<float>(visible.size()),probeScattering};
}

void addSprites(FrameScratch& scratch,std::span<const ParticleSprite> sprites,const Camera& camera,
    const CullingFrustum& frustum,Statistics& stats) {
    auto& queue=scratch.queue;
    auto& transparent=scratch.transparentSprites;
    auto& additive=scratch.additiveSprites;
    transparent.clear();
    additive.clear();
    for (const auto& event:sprites) {
        if (!(event.size>0.f && event.color.a>0.f)) continue;
        auto position=event.position,velocity=event.velocity;
        float opacity=event.color.a;
        float size=event.size;
        if (event.flight) {
            const auto& flight=*event.flight;
            const V3 gravity{0.f,flight.gravity,0.f};
            const float t=std::max(0.f,flight.time);
            if (flight.drag<.015f) {
                position+=(velocity+gravity*(.5f*t))*t;
                velocity+=gravity*t;
            } else {
                const auto drift=flight.wind+gravity/flight.drag;
                const auto initial=velocity-drift;
                position+=drift*t+initial*(-std::expm1(-flight.drag*t)/flight.drag);
                velocity=drift+initial*std::exp(-flight.drag*t);
            }
            if (dot(flight.surfaceNormal,flight.surfaceNormal)>.5f) {
                const float ground=clamp((dot(position,flight.surfaceNormal)-flight.surfaceHeight-.006f)/.020f);
                opacity*=ground*ground*(3.f-2.f*ground);
            }
            const float life=std::max(0.f,1.f-event.age);
            opacity*=event.style==ParticleStyle::Spark?std::sqrt(life):life*std::sqrt(life);
            if (event.style==ParticleStyle::WaterMist) size*=1.f+event.age*1.65f;
            if (event.style==ParticleStyle::Smoke) size*=1.f+event.age*2.65f;
            if (opacity<.001f) continue;
        }
        const float extent=size*(1.f+std::min(32.f,length(velocity)*std::max(0.f,event.stretch)));
        if (!frustum.intersects({position,{extent,extent,extent}})) {
            ++stats.culledSprites;
            continue;
        }
        Sprite sprite{vector4(event.position,event.size),vector4(event.velocity,event.rotation),color4(event.color),
            {event.stretch,event.softness,float(event.style),event.age},{},{},{}};
        if (event.flight) {
            const auto& flight=*event.flight;
            sprite.flight={std::max(0.f,flight.time),flight.gravity,flight.drag,1.f};
            sprite.windHeight=vector4(flight.wind,flight.surfaceHeight);
            sprite.groundNormal=vector4(flight.surfaceNormal);
            ++stats.ballisticParticleSprites;
        }
        if (event.style==ParticleStyle::Light || event.style==ParticleStyle::Spark) {
            additive.push_back(sprite);
            if (event.style==ParticleStyle::Light) {
                ++stats.lightSprites;
                stats.farthestLightSpriteMetres=std::max(stats.farthestLightSpriteMetres,distance(position,camera.position));
            }
        } else transparent.emplace_back(dot(position-camera.position,camera.direction),sprite);
    }
    std::ranges::sort(transparent,std::greater{},[](const auto& pair) { return pair.first; });
    queue.sprites.reserve(transparent.size()+additive.size());
    for (const auto& [distance,sprite]:transparent) queue.sprites.push_back(sprite);
    queue.lightSpriteStart=static_cast<unsigned>(queue.sprites.size());
    queue.sprites.insert(queue.sprites.end(),additive.begin(),additive.end());
    stats.particleSprites=static_cast<unsigned>(queue.sprites.size());
}

} // namespace rf::gfx::dx12
