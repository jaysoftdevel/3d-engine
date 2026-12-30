#include <frontier/detail/driving_shutter.hpp>
#include "scene_state.hpp"
#include "dxr_layout.hpp"
#include "driving_budget.hpp"
#include <frontier/detail/reflection_extent.hpp>
#include <frontier/detail/camera_depth.hpp>
#include "../tire_decals.hpp"
#include "../shadow_work.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>
#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace rf::gfx {

namespace {
using namespace dx12;

Mat4 modelMatrix(const Draw& draw) {
    if (draw.modelMatrix) return *draw.modelMatrix;
    const auto& t=draw.transform;
    if (t.yaw==0.f && t.pitch==0.f && t.roll==0.f) return compose(t.position,{},t.scale);
    const auto axis=[](V3 v,float angle) {
        return Quat{v.x*std::sin(angle*.5f),v.y*std::sin(angle*.5f),v.z*std::sin(angle*.5f),std::cos(angle*.5f)};
    };
    const auto mul=[](Quat a,Quat b) {
        return Quat{a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
    };
    return compose(t.position,mul(axis({0,0,1},t.roll),mul(axis({1,0,0},t.pitch),axis({0,1,0},t.yaw))),t.scale);
}
Mat4 normalMatrix(const Mat4& m) {
    const V3 a=matrixColumn(m,0),b=matrixColumn(m,1),c=matrixColumn(m,2);
    const V3 bc=cross(b,c),ca=cross(c,a),ab=cross(a,b);
    const float determinant=dot(a,bc);
    if (std::abs(determinant)<1.e-10f) return Mat4::identity();
    const auto x=bc/determinant,y=ca/determinant,z=ab/determinant;
    return {{x.x,x.y,x.z,0,y.x,y.y,y.z,0,z.x,z.y,z.z,0,0,0,0,1}};
}
VisibilityBounds worldBounds(const Mesh& mesh,const Mat4& model,float padding=0.f,float localPadding=0.f) {
    const auto extent=[&](int row) {
        const auto axis=matrixRow(model,row);
        return dot({std::abs(axis.x),std::abs(axis.y),std::abs(axis.z)},mesh.halfExtent+V3{localPadding,localPadding,localPadding})+padding;
    };
    return {transformPoint(model,mesh.center),{extent(0),extent(1),extent(2)}};
}
Mat4 depthConversion(bool reversed) {
    auto matrix=Mat4::identity();
    matrix.m[10]=reversed?-.5f:.5f;
    matrix.m[14]=.5f;
    return matrix;
}

const Texture* sceneTexture(const auto& impl,TextureId id) {
    if (!id.value) return nullptr;
    const auto found=impl.textures.find(id.value);
    return found==impl.textures.end()?nullptr:&found->second;
}
unsigned textureIndex(const Texture* texture) {
    return texture?texture->srv.index:noIndex;
}

Instance packInstance(const auto& impl,const Candidate& candidate,std::span<const Uint4> marks,
    const GraphicsSettings& settings,const TemporalState* temporalState,bool decals,InspectionStage stage) {
    const auto& draw=*candidate.draw;
    const auto& m=draw.material;
    const bool lowest=settings.textureQuality==TextureQuality::Lowest;
    const unsigned anisotropy=std::bit_width(static_cast<unsigned>(std::max(1,settings.anisotropy)))-1u;
    unsigned flags=(m.doubleSided?1u:0u)|(m.receiveShadow?2u:0u)|(m.surfaceWorld?4u:0u)|
        (m.surfaceUV?8u:0u)|(m.interiorDepthMetres>0.f && !lowest?16u:0u)|(std::min(anisotropy,4u)<<5u)|
        (m.windWeightFromAlpha?1024u:0u)|(m.surfaceWaterFilm?2048u:0u)|
        (m.surfaceWaterFilm && settings.reflections==Quality::Ultra?4096u:0u)|(m.celShaded?8192u:0u)|
        (m.probeReflectionsOnly?16384u:0u)|(m.planarReflection?32768u:0u);
    Uint4 damage{};
    if (draw.surfaceDamage.marks.value && draw.surfaceDamage.marks.value<=marks.size())
        damage=marks[draw.surfaceDamage.marks.value-1];
    damage[2]=draw.surfaceDamage.brittle?1u:0u;
    damage[3]=m.surfaceSeed;
    const Float4 movement={m.windStrength,m.waveStrength,float(m.waterMotion),m.depthBias};
    const Float4 tire={draw.tireContact.radius,draw.tireContact.compression,m.dust,m.wetnessVariation};
    if (stage<InspectionStage::Surface) {
        Instance instance{};
        instance.model=candidate.model;
        instance.emission=color4(m.emissive);
        instance.movement=movement;
        if (stage==InspectionStage::Vertex) {
            instance.normalModel=normalMatrix(candidate.model);
            instance.modes[3]=flags;
            instance.tire=tire;
            instance.damage=damage;
        }
        return instance;
    }
    if (!candidate.inCamera && m.alphaMode==AlphaMode::Opaque) {
        // The position-only shadow shader still needs deformation and damage.
        // Normal matrices, lighting fields and texture descriptors are unused.
        Instance instance{};
        instance.model=candidate.model;
        instance.movement=movement;
        instance.modes[3]=flags;
        instance.tire=tire;
        instance.damage=damage;
        return instance;
    }
    Mat4 previous{};
    if (temporalState && m.alphaMode<=AlphaMode::Mask) {
        if (draw.staticTransform || !draw.objectId) previous=candidate.model;
        else if (const auto found=temporalState->models.find(draw.objectId);found!=temporalState->models.end())
            previous=found->second;
        if (m.temporalReactive || m.windStrength>0.f || m.waveStrength>0.f)
            previous.m[15]=0.f;
    }
    const auto* normal=lowest?nullptr:sceneTexture(impl,m.normalTexture);
    if (normal && normal->normalXY) flags|=512u;
    return {candidate.model,normalMatrix(candidate.model),color4(m.albedo),color4(m.emissive,float(m.filterDistantEmission)),
        {m.roughness,m.metallic,m.occlusionStrength,m.alphaCutoff},
        {m.clearcoat,m.clearcoatRoughness,m.wetness,m.normalScale},
        {m.textureScale,lowest?0.f:m.macroVariation,m.diffuseWrap,m.indirectSpecular},
        movement,
        {m.glassIOR,m.glassReflectance,m.grazingOpacity,m.interiorDepthMetres},
        {lowest?0.f:m.detail.cellsPerMetre,m.detail.color,m.detail.relief,m.detail.roughness},
        tire,
        {(!lowest && m.alphaMode==AlphaMode::Opaque && m.projection==TextureProjection::UV &&
              m.interiorDepthMetres==0.f)?m.parallaxDepthMetres:0.f,
            lowest?0.f:m.anisotropy,lowest?0.f:std::max(m.thinTransmission,
                impl.report.requested.subsurfaceScattering==Quality::Off?0.f:m.subsurface),m.subsurfaceRadius},
        color4(m.subsurfaceColor,decals && m.receivesTireDecals && m.alphaMode==AlphaMode::Opaque?1.f:0.f),
        m.refinish,
        {textureIndex(sceneTexture(impl,m.albedoTexture)),textureIndex(normal),
            lowest?noIndex:textureIndex(sceneTexture(impl,m.ormTexture)),textureIndex(sceneTexture(impl,m.emissiveTexture))},
        {draw.fragmentMode(),static_cast<unsigned>(m.projection),
            lowest?0u:static_cast<unsigned>(m.surface),flags},
        damage,previous};
}

unsigned style(const Material& material,bool wireframe) {
    const auto alpha=material.alphaMode;
    const unsigned mode=alpha==AlphaMode::Additive?3u:alpha==AlphaMode::Blend?2u:alpha==AlphaMode::Mask?1u:0u;
    return 2u*mode+(material.doubleSided?1u:0u)+(wireframe?8u:0u);
}
bool transparent(AlphaMode alpha) {
    return alpha==AlphaMode::Blend || alpha==AlphaMode::Additive;
}
void accumulateBatch(std::vector<Batch>& batches,const Mesh* mesh,unsigned first,unsigned pipeline,float nearDepth) {
    if (!batches.empty()) {
        auto& current=batches.back();
        if (current.mesh==mesh && current.pipeline==pipeline && current.first+current.count==first) {
            ++current.count;
            current.nearDepth=std::min(current.nearDepth,nearDepth);
            return;
        }
    }
    batches.push_back({mesh,first,1,pipeline,nearDepth});
}

#if defined(__SSE2__) || defined(_M_X64)
// After grouping by mesh, adjacent slots often reference unrelated city
// blocks. Fetch the candidate first, then its draw, ahead of the linear
// instance writes. Both distances refer to the current frame's index list.
void prefetchInstance(const FrameScratch& scratch,std::size_t slot) {
    const auto& order=scratch.order.indices;
    constexpr std::size_t lead=16u;
    if (slot+2u*lead>=order.size()) return;
    const auto& candidate=scratch.candidates[order[slot+2u*lead]];
    _mm_prefetch(reinterpret_cast<const char*>(&candidate),_MM_HINT_T0);
    _mm_prefetch(reinterpret_cast<const char*>(&candidate.pipeline),_MM_HINT_T0);
    const auto& draw=*scratch.candidates[order[slot+lead]].draw;
    for (std::size_t offset=0;offset<sizeof(Material);offset+=64u)
        _mm_prefetch(reinterpret_cast<const char*>(&draw.material)+offset,_MM_HINT_T0);
    _mm_prefetch(reinterpret_cast<const char*>(&draw.objectId),_MM_HINT_T0);
    _mm_prefetch(reinterpret_cast<const char*>(&draw.tireContact),_MM_HINT_T0);
}
#endif

void prepare(FrameScratch& scratch,Jobs& jobs,const auto& impl,std::span<const Draw> draws,const Camera& camera,
    const GraphicsSettings& settings,const CullingFrustum* cameraFrustum,
    const CullingFrustum* shadowFrustum,unsigned renderWidth,unsigned renderHeight,Statistics* stats,const TemporalState* temporalState=nullptr,
    const CullingFrustum* farShadowFrustum=nullptr,float minFarCaster=0.f,
    const detail::SunReceiverHull* receivers=nullptr) {
    auto& queue=scratch.queue;
    queue.reset();
    bool decals=false;
    if (cameraFrustum && settings.textureQuality!=TextureQuality::Lowest && !impl.projectedTires.empty()) {
        auto& packed=scratch.packedDecals;
        detail::binTireDecals(camera.position,impl.projectedTires,packed);
        queue.damage.reserve(packed.size());
        for (const auto& words:packed) queue.damage.push_back({words[0],words[1],words[2]});
        decals=!packed.empty();
    }
    auto& damage=scratch.damage;
    damage.assign(impl.damageMarks.size(),{});
    const float focal=float(renderHeight)/(2.f*std::tan(camera.fovDegrees*pi/360.f));
    const bool considerDepth=cameraFrustum && impl.environment.inspectionStage>=InspectionStage::Lighting && !settings.wireframe &&
        settings.textureQuality!=TextureQuality::Lowest && draws.size()>=16;
    detail::CameraDepthCost depthCost{4.f*focal*focal/(float(renderWidth)*float(renderHeight))};
    const float cameraRange=camera.farPlane>0?camera.farPlane:settings.viewDistance;
    const auto cameraAxis=V3{std::abs(camera.direction.x),std::abs(camera.direction.y),std::abs(camera.direction.z)};
    auto& candidates=scratch.candidates;
    candidates.resize(draws.size());
    auto& decisions=scratch.decisions;
    scratch.movingCandidates.clear();
    // Frozen mesh and damage maps permit concurrent reads. The owner
    // compacts in source order so ties and temporal IDs never depend on lane.
    const auto select=[&](std::size_t index,VisibilityDecision& decision,Candidate& output) {
        decision={};
        output.draw=nullptr;
        const auto& draw=draws[index];
        const auto found=impl.meshes.find(draw.mesh.value);
        if (found==impl.meshes.end() || !found->second.count) return;
        const auto& mesh=found->second;
        const auto& material=draw.material;
        const bool cameraPass=!cameraFrustum || draw.drawInCamera;
        const bool blended=transparent(material.alphaMode);
        const bool shadowPass=(shadowFrustum || farShadowFrustum) && material.castShadow &&
            draw.shadowLightId==0 && !blended;
        if (!cameraPass && !shadowPass) {
            decision.culled=true;
            return;
        }
        const auto model=modelMatrix(draw);
        const auto mark=draw.surfaceDamage.marks.value;
        const float crumplePadding=mark && mark<=impl.damageMarks.size()?impl.damageMarks[mark-1].padding:0.f;
        const auto bounds=worldBounds(mesh,model,std::max(0.f,material.windStrength)+
            0.1f*material.waveStrength+draw.tireContact.compression,crumplePadding);
        const float drawRange=draw.viewDistanceOverride>0.f?std::min(cameraRange,draw.viewDistanceOverride):cameraRange;
        const float distanceSquared=cameraPass?bounds.distanceSquared(camera.position):0.f;
        const bool inCamera=!cameraFrustum || (cameraPass &&
            distanceSquared<=drawRange*drawRange && cameraFrustum->intersects(bounds));
        // screenContactVisibility has fully faded by 28 m on every tier.
        decision.nearby=inCamera && material.receiveShadow && distanceSquared<=29.f*29.f;
        // Do this before LOD, packing and command generation. A hidden caster
        // may still shadow visible geometry, so camera culling alone is insufficient.
        const bool eligible=shadowPass && (inCamera || !receivers || receivers->contributes(bounds));
        const bool casts=eligible && shadowFrustum && shadowFrustum->intersects(bounds);
        // Keep tall, thin casters, but skip tiny trim that cannot cover a texel in the distant map.
        const auto half=bounds.halfExtent;
        const bool castsFar=eligible && farShadowFrustum &&
            std::max({half.x,half.y,half.z})>=minFarCaster && farShadowFrustum->intersects(bounds);
        decision.culled=!inCamera;
        if (!inCamera && !casts && !castsFar) return;
        auto* selected=&mesh;
        const float viewDepth=dot(bounds.center-camera.position,camera.direction);
        const float nearDepth=std::max(camera.nearPlane,viewDepth-dot(bounds.halfExtent,cameraAxis));
        if (cameraFrustum && !mesh.lods.empty()) {
            const float scale=std::max({length(matrixColumn(model,0)),length(matrixColumn(model,1)),length(matrixColumn(model,2))});
            for (const auto& level:mesh.lods)
                if (level.lodError*scale*focal<=mesh.lodPixelError*nearDepth) selected=&level;
            if (inCamera && selected!=&mesh) {
                decision.lod=true;
                decision.trianglesSaved=(mesh.count-selected->count)/3u;
            }
        }
        // Keep the serial compaction pass off the much larger Draw stream.
        // Selection already has the material, transform and chosen LOD hot.
        if (considerDepth && inCamera && material.alphaMode==AlphaMode::Opaque) {
            decision.halfExtent=half;
            decision.depthElements=selected->count;
        }
        decision.moving=temporalState && inCamera && !blended && !draw.staticTransform && draw.objectId;
        const float sortDepth=draw.fragmentMode()==4u?std::numeric_limits<float>::max():viewDepth;
        output={&draw,selected,model,sortDepth,nearDepth,style(material,settings.wireframe),inCamera,casts,castsFar,blended};
    };
    unsigned lanes=1;
    // Keep small passes local. At roughly two thousand draws the cost of
    // waking and joining two groups can exceed the remaining CPU work.
    const bool split=draws.size()>=3072;
    if (split) {
        decisions.resize(draws.size());
        lanes=jobs.parallelFor(draws.size(),1024,[&](std::size_t first,std::size_t end) {
            for (auto i=first;i<end;++i) select(i,decisions[i],candidates[i]);
        });
    }
    std::size_t kept=0;
    for (std::size_t i=0;i<draws.size();++i) {
        VisibilityDecision local;
        if (!split) select(i,local,candidates[kept]);
        const auto& decision=split?decisions[i]:local;
        if (stats) {
            stats->culledDraws+=unsigned(decision.culled);
            stats->lodInstances+=unsigned(decision.lod);
            stats->lodTrianglesSaved+=decision.trianglesSaved;
        }
        const auto& candidate=candidates[split?i:kept];
        if (!candidate.draw) continue;
        queue.nearbyReceiver|=decision.nearby;
        if (decision.depthElements)
            depthCost.add(decision.halfExtent,candidate.viewDepth,decision.depthElements);
        if (decision.moving)
            scratch.movingCandidates.push_back(static_cast<unsigned>(kept));
        if (split && kept!=i) candidates[kept]=candidate;
        ++kept;
    }
    candidates.resize(kept);
    queue.earlyDepth=depthCost.worthwhile(renderWidth,renderHeight);
    scratch.order.build(std::span<const Candidate>(candidates));
    // Let capacity grow geometrically while driving into dense cells. Reserving
    // exactly the current count would reallocate on every new high-water mark.
    const auto capacity=queue.instances.capacity();
    if (candidates.size()>capacity)
        queue.instances.reserve(std::max(candidates.size(),capacity+capacity/2u));
    queue.instances.resize(kept);
    // Preview atlases are independent of the driving camera's inspection mode.
    const auto stage=cameraFrustum?impl.environment.inspectionStage:InspectionStage::Full;
    const bool splitPacking=kept>=2048;
    unsigned slot=0;
    for (const auto index:scratch.order.indices) {
#if defined(__SSE2__) || defined(_M_X64)
        if (!splitPacking) prefetchInstance(scratch,slot);
#endif
        const auto& candidate=candidates[index];
        const auto& draw=*candidate.draw;
        // Sorted slots can jump between unrelated city blocks. With no
        // damage groups, only the packing workers need those Draw records.
        const auto markId=damage.empty()?0u:draw.surfaceDamage.marks.value;
        if (markId && markId<=damage.size() && damage[markId-1][1]==0u) {
            const auto& group=impl.damageMarks[markId-1];
            damage[markId-1]={static_cast<unsigned>(queue.damage.size()),group.count,0u,0u};
            for (const auto& mark:std::span(group.marks).first(group.count))
                queue.damage.push_back({vector4(mark.center,mark.radius),vector4(mark.offset,mark.abrasion),
                    vector4(normalized(mark.travel),mark.crumple)});
        }
        if (!splitPacking) queue.instances[slot]=packInstance(impl,candidate,damage,settings,temporalState,decals,stage);
        if (candidate.castsShadow || candidate.castsFarShadow) {
            // style() stores the two-sided and mask bits in the low pair.
            // Only opaque and masked materials enter the shadow passes.
            const unsigned pipeline=candidate.pipeline&3u;
            if (candidate.castsShadow) accumulateBatch(queue.shadows,candidate.mesh,slot,pipeline,0.f);
            if (candidate.castsFarShadow) accumulateBatch(queue.farShadows,candidate.mesh,slot,pipeline,0.f);
        }
        if (candidate.inCamera) {
            auto& target=candidate.blended?queue.transparent:queue.opaque;
            accumulateBatch(target,candidate.mesh,slot,candidate.pipeline,candidate.nearDepth);
            if (stats) ++stats->sceneDraws;
        }
        ++slot;
    }
    // All mark indices and group offsets are final. Write only disjoint
    // slots and join before the owner can advance temporal model history.
    const auto pack=[&](std::size_t first,std::size_t end) {
        for (auto i=first;i<end;++i) {
#if defined(__SSE2__) || defined(_M_X64)
            prefetchInstance(scratch,i);
#endif
            const auto& item=candidates[scratch.order.indices[i]];
            queue.instances[i]=packInstance(impl,item,damage,settings,temporalState,decals,stage);
        }
    };
    if (splitPacking) lanes=std::max(lanes,jobs.parallelFor(kept,1024,pack));
    if (stats) stats->preparationWorkers=lanes;
    // Keep each instanced batch intact. Nearer batches build up depth coverage for the far scene.
    if (cameraFrustum) scratch.opaqueOrder.sort(queue.opaque);
}

Frame makeFrame(const auto& impl,const Camera& camera,const Environment& env,const GraphicsSettings& settings,
    const Mat4& glViewProjection,const Mat4& view,const SceneTargets& targets,bool preview,float presentationScale=1.f) {
    Frame frame{};
    // Spare lane, shared with every native shader. No root layout change.
    frame.exposureResources[3]=static_cast<unsigned>(env.inspectionStage);
    frame.viewProjection=depthConversion(true)*glViewProjection;
    frame.eyeTime=vector4(camera.position,env.atmosphere.time);
    frame.skyAmbient=color4(env.skyColor,env.ambientIntensity);
    frame.groundFog=color4(env.groundColor,env.fogDensity);
    auto sun=normalized(env.sunDirection);
    if (length(sun)<.01f) sun={0.f,1.f,0.f};
    frame.sunDirection=vector4(sun,std::max(0.f,env.sunAngularRadius));
    frame.sunColorIntensity=color4(env.sunColor,env.sunIlluminanceLux?*env.sunIlluminanceLux/95000.f:env.sunIntensity);
    const float twilight=env.atmosphere.enabled?std::clamp((sun.y+.14f)/.22f,0.f,1.f):0.f;
    const float starVisibility=1.f-twilight*twilight*(3.f-2.f*twilight);
    frame.atmosphere={env.atmosphere.enabled?1.f:0.f,env.storm,env.atmosphere.clouds!=Quality::Off?
        env.atmosphere.cloudCoverage:0.f,env.stars.enabled?std::clamp(env.stars.intensity,0.f,20.f)*starVisibility:0.f};
    frame.horizonLight=color4(env.horizonGlow,std::clamp(env.rainIntensity,0.f,1.f));
    const auto& grade=env.daylightGrade;
    frame.daylightGrade={grade.strength,grade.wetness,grade.lowSun,grade.finish};
    frame.horizonDirection=vector4(env.horizonGlowDirection,std::clamp(env.exposureKey,.06f,.35f));
    frame.cloudLayer={env.atmosphere.cloudBase,env.atmosphere.cloudThickness,env.atmosphere.wind.x,env.atmosphere.wind.z};
    const V3 moon=normalized(env.moon.direction);
    frame.moonDirectionRadius=vector4(moon,std::clamp(env.moon.angularRadius,.00025f,.2f));
    frame.celestialOptions={moon.y>0.f?std::clamp(env.moon.intensity,0.f,20.f):0.f,
        env.explicitSunDisc?1.f:0.f,float(env.stars.seed&0xffffffu),env.atmosphere.cloudDensity};
    frame.starBasisX=vector4(matrixRow(env.stars.orientation,0),env.atmosphere.turbidity);
    frame.starBasisY=vector4(matrixRow(env.stars.orientation,1),float(env.atmosphere.clouds));
    frame.starBasisZ=vector4(matrixRow(env.stars.orientation,2));
    const auto& volume=env.diffuseIrradiance;
    if (volume.active()) {
        if (const auto texture=impl.textures.find(volume.image.value);texture!=impl.textures.end()) {
            frame.irradianceResources={texture->second.srv.index,volume.cells[0],volume.cells[1],volume.cells[2]};
            frame.irradianceOrigin=vector4(volume.origin,volume.strength);
            frame.irradianceInvSpacing={1.f/volume.spacing.x,1.f/volume.spacing.y,1.f/volume.spacing.z,volume.packedWidth()};
        }
    }
    frame.resources={noIndex,noIndex,targets.srv.index,noIndex};
    const auto panorama=impl.environments.find(env.image.value);
    if (panorama!=impl.environments.end()) {
        if (const auto texture=impl.textures.find(panorama->second.value);texture!=impl.textures.end()) {
            frame.resources[0]=texture->second.srv.index;
            frame.panorama={env.imageRotation,env.imageBackgroundWeight,
                settings.globalIllumination==GlobalIllumination::Off?0.f:env.imageLightingWeight,
                float(texture->second.resource->GetDesc().MipLevels-1u)};
        }
    }
    const bool authoredFog=env.aerial.extinctionPerMetre>0.f;
    const bool analyticFog=settings.volumetricFog!=Quality::Off && env.fogDensity>0.f;
    const float extinction=authoredFog?env.aerial.extinctionPerMetre:analyticFog?settings.fogDensity*.18f:0.f;
    const float scaleHeight=authoredFog?env.aerial.scaleHeightMetres:5.76f/std::max(.0001f,settings.fogHeightFalloff);
    frame.aerial={extinction,env.aerial.referenceHeightMetres,scaleHeight,env.aerial.skyInfluence};
    frame.aerialColor=color4(env.aerial.albedo,1.f/(camera.farPlane>0.f?camera.farPlane:settings.viewDistance));
    frame.rightVector=vector4(matrixRow(view,0),2.f*std::tan(camera.fovDegrees*pi/360.f)/float(targets.height));
    frame.upVector=vector4(matrixRow(view,1),std::max(1.f,presentationScale));
    const float opticalExposure=camera.optics && camera.optics->physicalExposure?
        float(camera.optics->exposureMultiplier()):1.f;
    frame.outputOptions={std::exp2(settings.exposureCompensation+env.exposureBiasEV)*opticalExposure,settings.contrast,
        settings.saturation,settings.temperature};
    if (!preview && !settings.wireframe) {
        frame.exposureControls={std::clamp(env.deltaSeconds,0.f,.1f)*settings.exposureAdaptation,
            settings.minExposureEV,settings.maxExposureEV,settings.localExposure};
        frame.exposureResources[2]=(settings.autoExposure?1u:0u)|(settings.localExposure>0.f?2u:0u);
        frame.occlusionResources[0]=static_cast<unsigned>(settings.ambientOcclusion);
    }
    // The driving shutter also needs metric depth with depth of field off.
    frame.postLensRange[0]=camera.nearPlane;
    frame.postLens[3]=camera.nearPlane/(camera.farPlane>0.f?camera.farPlane:settings.viewDistance);
    const float defocus=camera.optics?camera.optics->defocusScale:1.f;
    if (!preview && !settings.wireframe && settings.depthOfField!=Quality::Off && settings.maximumBlur*defocus>.58f &&
        (camera.optics || settings.aperture>0.f)) {
        const float farPlane=camera.farPlane>0.f?camera.farPlane:settings.viewDistance;
        const float nearPlane=camera.nearPlane;
        float focus=std::max(settings.focusDistance,nearPlane*2.f);
        float circleScale=settings.aperture*settings.maximumBlur;
        if (camera.optics) {
            const auto& optics=*camera.optics;
            focus=std::max(optics.focusDistanceMetres.value_or(focus),optics.focalLengthMetres+.001f);
            circleScale=.5f*optics.focalLengthMetres*optics.focalLengthMetres /
                (optics.fNumber*(focus-optics.focalLengthMetres)*optics.sensorHeightMetres);
        }
        frame.postLens={focus,circleScale*defocus,settings.maximumBlur*defocus,nearPlane/farPlane};
        frame.postLensRange={nearPlane,std::array{0.f,8.f,12.f,16.f,24.f}[int(settings.depthOfField)],
            camera.optics?1.f:0.f,camera.optics?camera.optics->distanceBlurPixels*defocus:0.f};
    }
    frame.bloomOptions={settings.bloomThreshold,settings.bloom==Quality::Off?0.f:settings.bloomStrength*env.bloomScale,
        settings.vignette,settings.sharpening};
    frame.sourceSize={float(targets.width),float(targets.height),1.f/float(targets.width),1.f/float(targets.height)};
    frame.temporalOptions[3]=camera.nearPlane;
    frame.speedOptions={env.speedEffects.radialBlur,env.speedEffects.peripheralStreaks,
        env.speedEffects.stretch,env.speedEffects.phase};
    auto subject=env.speedEffects.subject;
    if (subject[2]<=0 || subject[3]<=0) subject={.5f,.39f,.21f,.23f};
    subject[1]=1.f-subject[1];
    frame.speedSubject=subject;
    frame.effects={env.speedEffects.vignette,preview || env.inspectionStage<InspectionStage::Lighting?0.f:1.f,
        preview?1.f:0.f,float(settings.bloom)};
    if (env.inspectionStage<InspectionStage::Lighting) frame.skyAmbient={};
    if (!preview && env.contactShadows && !settings.wireframe && settings.shadows>=Quality::High)
        frame.sceneFeatures[1]=static_cast<unsigned>(settings.shadows);
    if (!preview && !settings.wireframe)
        frame.reflectionOptions[0]=static_cast<unsigned>(settings.reflections);
    // The projected mirror uses spare frame constants. No per-water draw
    // allocations or additional scene colour copies are required.
    if (!preview && env.reflectionPlaneHeight && std::isfinite(*env.reflectionPlaneHeight) &&
        camera.position.y>*env.reflectionPlaneHeight+.18f) {
        frame.localReflectionHeight[1]=*env.reflectionPlaneHeight;
        frame.localReflectionHeight[2]=1.f;
    }
    if (frame.reflectionOptions[0]>=static_cast<unsigned>(Quality::Medium) && env.useReflectionGeometry) {
        const auto& local=impl.localReflections;
        if (const auto texture=impl.textures.find(local.image.value);texture!=impl.textures.end()) {
            frame.localReflectionResources={texture->second.srv.index,local.columns,local.rows,0u};
            frame.localReflectionGrid={local.originX,local.originZ,local.spacing,local.heightBase};
            frame.localReflectionHeight[0]=local.heightRange;
        }
    }
    const auto& rain=camera.windshield;
    frame.windshieldOptions={preview?0.f:rain.coverage,rain.flowPhase,rain.crosswind,rain.airSpeed};
    frame.windshieldUpper=rain.upper;
    frame.windshieldLower=rain.lower;
    frame.windshieldWiper={rain.wiperPhase,0.f,0.f,0.f};
    frame.displayModes={static_cast<unsigned>(settings.toneMapper),settings.antiAliasing==AntiAliasing::FXAA?1u:0u,
        0u,settings.sharpening>.001f?1u:0u};
    return frame;
}
}

void Renderer::Impl::drawScene() {
    using namespace dx12;
    auto& state=*sceneState;
    const auto& settings=report.effective;
    using Clock=std::chrono::steady_clock;
    const auto preparationStart=settings.gpuProfiling?Clock::now():Clock::time_point{};
    const auto [outputWidth,outputHeight]=gpu.outputSize();
    const auto [width,height]=detail::direct3DSceneExtent(static_cast<unsigned>(outputWidth),
        static_cast<unsigned>(outputHeight),settings.renderScale,static_cast<unsigned>(caps.maxTextureSize),
        environment.inspectionReflectionExtent || (settings.reflections!=Quality::Off && !settings.wireframe));
    auto& temporal=state.temporal;
    const auto displayWidth=static_cast<unsigned>(outputWidth),displayHeight=static_cast<unsigned>(outputHeight);
    const bool belowNative=width<displayWidth || height<displayHeight;
    const bool temporalActive=settings.antiAliasing==AntiAliasing::TAA;
    const float shutter=camera.optics?camera.optics->shutterSeconds:settings.motionBlurStrength/60.f;
    const float shutterFraction=std::clamp(shutter*environment.motionBlurScale /
        std::max(1.f/360.f,environment.deltaSeconds),0.f,detail::shutterFractionLimit(environment.speedEffects.travel));
    const bool blurActive=!settings.wireframe && settings.motionBlur!=Quality::Off && shutterFraction>.001f;
    const bool motionActive=temporalActive || blurActive;
    if (settings.wireframe || settings.motionBlur==Quality::Off) state.motionFiltered.release(gpu);
    // A lower preset must release the previous preset's attachments,
    // including display-sized histories after changing to spatial scaling.
    // Keep resources for temporarily inactive passes (e.g. a dark sun).
    if (!temporalActive)
        for (auto& history:temporal.history) history.release(gpu);
    if (settings.shadows==Quality::Off) state.sun.release(gpu);
    if (settings.bloom==Quality::Off) {
        state.bloomPrefilterTarget.release(gpu);
        state.bloomTarget.release(gpu);
    }
    if (settings.ambientOcclusion==Quality::Off) {
        for (auto& target:state.occlusion.targets) target.release(gpu);
        state.occlusion.valid=false;
    }
    if (settings.volumetricFog<Quality::Medium) state.froxels.release(gpu);
    const bool temporalUpscaling=belowNative && settings.upscaler==Upscaler::Temporal;
    state.dlssFrame=!state.preferFsr && ray_layout::requestQuality(settings,caps.vendorUpscaling,temporalUpscaling) &&
        state.prepareDlssPipelines() && state.dlss.prepare(width,height,displayWidth,displayHeight);
    state.fsrFrame=!state.dlssFrame && caps.fsr2Available && temporalActive && temporalUpscaling &&
        !settings.wireframe && state.prepareDlssPipelines() &&
        state.fsr2.prepare(gpu,width,height,displayWidth,displayHeight,environment.deltaSeconds,
            camera.fovDegrees*pi/180.f,camera.nearPlane,
            cameraRasterFar(camera.nearPlane,camera.farPlane>0.f?camera.farPlane:settings.viewDistance));
    if (!state.fsrFrame) state.fsr2.disable();
    if (!state.dlssFrame) state.dlss.disable();
    if (state.dlssFrame || state.fsrFrame)
        state.dlssMotionTarget.ensure(gpu,width,height,DXGI_FORMAT_R16G16_FLOAT);
    else state.dlssMotionTarget.release(gpu);
    // At native size the motion resolve is TAA. If the player chose spatial
    // scaling, filter the smaller scene first and keep the scaler separate.
    const bool internalHistory=belowNative && !temporalUpscaling;
    const unsigned historyWidth=internalHistory?width:displayWidth;
    const unsigned historyHeight=internalHistory?height:displayHeight;
    const bool historyResized=temporal.history.front().width!=historyWidth ||
        temporal.history.front().height!=historyHeight;
    const bool motionResized=temporal.motion.width!=width || temporal.motion.height!=height;
    if (!motionActive || motionResized || (temporalActive && historyResized) ||
        distance(camera.position,temporal.previousCamera.position)>10.f ||
        dot(normalized(camera.direction),normalized(temporal.previousCamera.direction))<.5f ||
        std::abs(camera.fovDegrees-temporal.previousCamera.fovDegrees)>18.f)
        temporal.valid=false;
    state.scene.ensure(gpu,width,height);
    const float farPlane=camera.farPlane>0.f?camera.farPlane:settings.viewDistance;
    const auto view=lookAt(camera.position,camera.position+camera.direction);
    const auto cameraProjection=perspective(camera.fovDegrees*pi/180.f,float(outputWidth)/float(outputHeight),
        camera.nearPlane,cameraRasterFar(camera.nearPlane,farPlane));
    const float presentationScale=std::max(float(width)/float(outputWidth),float(height)/float(outputHeight));
    auto frame=makeFrame(*this,camera,environment,settings,cameraProjection*view,view,state.scene,false,presentationScale);
    const auto tier=drivingTier(settings,caps);
    const auto budget=drivingBudget(tier);
    frame.shadowResources[2]=tier;
    frame.shadowResources[3]=budget.reflectionSteps;
    frame.occlusionResources[0]=std::min(frame.occlusionResources[0],budget.aoQuality);
    frame.postLensRange[1]=std::min(frame.postLensRange[1],budget.lensTaps);
    if ((!settings.worldRayReflections && !settings.worldRayShadows) || state.dxrBlocked)
        state.dxrCity.suspend(gpu);
    else if (environment.useReflectionGeometry && !settings.wireframe && caps.hardwareRayTracing) {
        const unsigned mask=(settings.worldRayReflections && frame.reflectionOptions[0]?1u:0u) |
            (settings.worldRayShadows && settings.shadows!=Quality::Off && frame.sunColorIntensity[3]>.005f?2u:0u);
        if (mask && state.dxrCity.ensure(gpu))
            frame.rayResources={state.dxrCity.sceneIndex(),state.dxrCity.surfaceIndex(),mask,budget.rayRange};
    }
    stats.dxrBytes=state.dxrCity.bytes();
    stats.dxrInstances=state.dxrCity.instances();
    if (gpu.hdr10()) frame.displayModes[0]|=0x100u;
    frame.displayModes[2]=belowNative && settings.upscaler==Upscaler::Spatial?1u:0u;
    bool stationaryShutter=false;
    if (motionActive) {
        temporal.motion.ensure(gpu,width,height);
        const auto unjittered=frame.viewProjection;
        if (!temporal.valid) {
            temporal.models.clear();
            temporal.sequence=0;
        }
        frame.temporalResources[0]=temporal.motion.srv.index;
        if (temporalActive) {
            for (auto& history:temporal.history) history.ensure(gpu,historyWidth,historyHeight);
            const auto direction=normalized(camera.direction);
            if (!temporal.valid || distance(camera.position,temporal.jitterAnchor.position)>.002f ||
                distance(direction,temporal.jitterAnchor.direction)>.00022f ||
                std::abs(camera.fovDegrees-temporal.jitterAnchor.fovDegrees)>.012f) {
                temporal.jitterAnchor=camera;
                temporal.jitterAnchor.direction=direction;
                temporal.stationaryFrames=0;
            } else if (temporal.stationaryFrames<16)
                ++temporal.stationaryFrames;
            const auto halton=[](unsigned n,unsigned radix) {
                float value=0.f;
                for (float weight=1.f;n;n/=radix) {
                    weight/=float(radix);
                    value+=float(n%radix)*weight;
                }
                return value;
            };
            if (state.dlssFrame || state.fsrFrame || temporal.stationaryFrames<16) {
                const unsigned sample=temporal.sequence++%16u+1u;
                auto projection=cameraProjection;
                frame.temporalOptions[0]=(.5f-halton(sample,2))/float(width);
                frame.temporalOptions[1]=(.5f-halton(sample,3))/float(height);
                projection.m[8]-=2.f*frame.temporalOptions[0];
                projection.m[9]+=2.f*frame.temporalOptions[1];
                frame.viewProjection=depthConversion(true)*projection*view;
            }
            frame.temporalOptions[2]=settings.temporalWeight;
            frame.temporalResources[1]=temporal.valid?temporal.history[temporal.slot].srv.index:noIndex;
            // Nonzero enables TAA. Ultra also filters HDR history per tap.
            frame.temporalResources[3]=settings.textureQuality==TextureQuality::Ultra?2u:1u;
        }
        if (blurActive && temporal.valid) {
            // The native motion buffer subtracts jitter. Camera and model
            // transforms are the only sources of reusable opaque velocity.
            // Keep the sharp-subject restore path intact during nitrous.
            stationaryShutter=frame.speedOptions[0]<=.0001f &&
                unjittered.m==temporal.previousViewProjection.m;
            const auto quality=static_cast<unsigned>(settings.motionBlur);
            frame.postMotion={shutterFraction,detail::shutterPixels(unsigned(quality),environment.speedEffects.travel),
                std::min(budget.blurTaps,std::array{0.f,7.f,11.f,19.f,25.f}[quality]),
                environment.speedEffects.travel};
        }
        frame.previousViewProjection=temporal.valid?temporal.previousViewProjection:unjittered;
        temporal.previousViewProjection=unjittered;
        temporal.previousCamera=camera;
    } else {
        temporal.motion.release(gpu);
        temporal.models.clear();
    }
    // Resolve only the final projection, including any temporal jitter.
    frame.inverseViewProjection=inverse(frame.viewProjection);
    const auto quality=static_cast<unsigned>(settings.shadows);
    auto shadowEdge=std::array{0u,512u,1024u,2048u,3072u}[quality];
    if (tier) shadowEdge=std::min(shadowEdge,2048u);
    const float shadowRange=std::clamp(environment.shadowDistance>0.f?environment.shadowDistance:
        settings.viewDistance*.55f,28.f,250.f);
    const bool splitSun=settings.shadows>=Quality::High && shadowRange>=(state.sunFar.depth?88.f:96.f);
    if (!splitSun) state.sunFar.release(gpu);
    std::optional<CullingFrustum> sunFrustum,sunFarFrustum;
    stats.shadowResolution=0;
    stats.shadowCascades=0;
    if (shadowEdge && (frame.sunColorIntensity[3]>.005f) && length(environment.sunDirection)>.001f) {
        if (splitSun) {
            // The two depth targets together use fewer texels than the old single High/Ultra map.
            const bool ultra=settings.shadows==Quality::Ultra;
            const unsigned farEdge=ultra?budget.farEdge:1024u;
            shadowEdge=ultra?budget.nearEdge:1536u;
            state.sunFar.ensure(gpu,farEdge);
            const auto matrix=shadowMatrix(camera,environment,shadowRange,farEdge,frame.sunFarShadow);
            sunFarFrustum.emplace(matrix);
            frame.sunFarViewProjection=depthConversion(false)*matrix;
            frame.shadowResources[0]=state.sunFar.srv.index;
        }
        state.sun.ensure(gpu,shadowEdge);
        // A fixed near texel pitch keeps small road shadows stable as the sun changes far reach.
        const float reach=splitSun?(settings.shadows==Quality::Ultra?budget.nearRange:48.f):shadowRange;
        const auto sunMatrix=shadowMatrix(camera,environment,reach,shadowEdge,frame.shadow);
        sunFrustum.emplace(sunMatrix);
        frame.sunViewProjection=depthConversion(false)*sunMatrix;
        frame.resources[1]=state.sun.srv.index;
        frame.shadowResources[1]=splitSun?quality:0u;
    }
    const auto rasterView=cameraVisibilityMatrix(camera.position,camera.direction,camera.fovDegrees,
        float(outputWidth)/float(outputHeight),camera.nearPlane,farPlane,rasterGuardScale(width,height));
    const CullingFrustum cameraFrustum(rasterView,camera.position,camera.direction,farPlane);
    // Reflection rays can light off-camera hits with either cascade. Keep
    // both complete for DXR and use the extrusion for on-screen receivers.
    std::optional<detail::SunReceiverHull> receivers;
    if (sunFrustum && !(frame.rayResources[2]&1u) && width>=16u && height>=16u)
        receivers.emplace(rasterView,normalized(environment.sunDirection),
            std::max(frame.shadow[3],frame.sunFarShadow[3]));
    prepare(state.scratch,jobs,*this,draws,camera,settings,&cameraFrustum,sunFrustum?&*sunFrustum:nullptr,width,height,&stats,
        motionActive?&temporal:nullptr,sunFarFrustum?&*sunFarFrustum:nullptr,frame.sunFarShadow[3]*.28f,
        receivers?&*receivers:nullptr);
    if (motionActive) {
        if (stationaryShutter) {
            const bool moving=std::any_of(state.scratch.movingCandidates.begin(),state.scratch.movingCandidates.end(),
                [&](unsigned index) {
                    const auto& c=state.scratch.candidates[index];
                    const auto previous=temporal.models.find(c.draw->objectId);
                    // A newly visible model emits invalid (zero) motion.
                    return previous!=temporal.models.end() && previous->second.m!=c.model.m;
                });
            if (!moving) frame.postMotion={};
        }
        temporal.models.clear();
        for (auto index:state.scratch.movingCandidates) {
            const auto& candidate=state.scratch.candidates[index];
            temporal.models.try_emplace(candidate.draw->objectId,candidate.model);
        }
    }
    auto& queue=state.scratch.queue;
    if (queue.shadows.empty()) frame.resources[1]=noIndex;
    else {
        ++stats.shadowCascades;
        stats.shadowResolution=shadowEdge;
    }
    if (queue.farShadows.empty()) frame.shadowResources[0]=noIndex;
    else {
        ++stats.shadowCascades;
        stats.shadowResolution=std::max(stats.shadowResolution,state.sunFar.edge);
    }
    // prepare() has reset all queues, including tiles, sprites and fog.
    if (environment.inspectionStage>=InspectionStage::Lighting)
        tileLights(state.scratch,frame,lights,view,cameraProjection,camera.nearPlane,farPlane,state.scene,&stats);
    if (environment.inspectionStage>=InspectionStage::Effects) {
        addSprites(state.scratch,sprites,camera,cameraFrustum,frame.rightVector[3],stats);
        prepareFroxelFog(frame,state.scratch,fogRegions,cameraFrustum,settings,state.scene,farPlane);
    }
    if (tier) {
        // Preserve the full aerial range and the grid shape. Only the number
        // of integration steps changes with the sustained GPU load.
        frame.froxelGrid[2]=std::min(frame.froxelGrid[2],budget.fogSlices);
    }
    // With no visible receiver or light, disable the contact shader.
    // A dense scene can still benefit from early depth independently.
    if (!queue.nearbyReceiver || (frame.sunColorIntensity[3]==0.f && !queue.contactLight))
        frame.sceneFeatures[1]=0u;
    stats.localLights=static_cast<unsigned>(queue.lights.size());
    stats.renderWidth=width;
    stats.renderHeight=height;
    stats.sceneColorAttachments=1;
    stats.lightweightRendering=settings.textureQuality==TextureQuality::Lowest;
    const bool simpleSky=settings.textureQuality<=TextureQuality::Medium || settings.textureQuality==TextureQuality::Lowest;
    if (settings.gpuProfiling)
        stats.preparationMilliseconds=std::chrono::duration<double,std::milli>(Clock::now()-preparationStart).count();
    renderScene(state,state.scene,frame,queue,gpu.outputView(),0,0,outputWidth,outputHeight,
        gpu.supportsVrs() && simpleSky && !motionActive,&stats);
    temporal.valid=motionActive;
}

TextureId Renderer::createMeshPreviews(int tileWidth,int tileHeight,V3 viewFrom,std::span<const MeshPreview> previews) {
    using namespace dx12;
    auto& i=*impl;
    constexpr int columns=2;
    if (tileWidth<16 || tileHeight<16 || tileWidth>512 || tileHeight>512 || previews.empty() || previews.size()>4 ||
        !std::isfinite(dot(viewFrom,viewFrom)) || length(viewFrom)<.001f)
        throw std::invalid_argument("Invalid mesh preview atlas");
    const int width=tileWidth*columns,height=tileHeight*((static_cast<int>(previews.size())+columns-1)/columns);
    if (width>i.caps.maxTextureSize || height>i.caps.maxTextureSize)
        throw std::invalid_argument("Mesh preview atlas exceeds texture limit");
    const auto eye=normalized(viewFrom);
    const auto view=lookAt(eye,{});
    constexpr float limit=std::numeric_limits<float>::infinity();
    V3 lo{limit,limit,limit},hi{-limit,-limit,-limit};
    for (const auto& preview:previews) for (const auto& draw:preview.parts) {
        const auto& mesh=i.meshes.at(draw.mesh.value);
        const auto bounds=worldBounds(mesh,view*modelMatrix(draw));
        const auto a=bounds.center-bounds.halfExtent,b=bounds.center+bounds.halfExtent;
        lo={std::min(lo.x,a.x),std::min(lo.y,a.y),std::min(lo.z,a.z)};
        hi={std::max(hi.x,b.x),std::max(hi.y,b.y),std::max(hi.z,b.z)};
    }
    if (!std::isfinite(dot(hi-lo,hi-lo))) return {};
    auto& state=*i.sceneState;
    state.preview.ensure(i.gpu,static_cast<unsigned>(tileWidth),static_cast<unsigned>(tileHeight));
    auto atlas=target(i.gpu,static_cast<unsigned>(width),static_cast<unsigned>(height),outputFormat,outputFormat,
        D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,D3D12_RESOURCE_STATE_RENDER_TARGET,{0,0,0,1});
    const auto heap=viewHeap(i.gpu,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const auto atlasView=heap->GetCPUDescriptorHandleForHeapStart();
    i.gpu.device()->CreateRenderTargetView(atlas.Get(),nullptr,atlasView);
    constexpr float empty[]={.038f,.062f,.095f,1.f};
    i.gpu.commands()->ClearRenderTargetView(atlasView,empty,0,nullptr);
    const float aspect=float(tileWidth)/float(tileHeight);
    const auto center=(lo+hi)*.5f;
    const float radius=std::max({.015f,(hi.y-lo.y)*.59f,(hi.x-lo.x)*.59f/aspect});
    const auto projection=orthographic(center.x-radius*aspect,center.x+radius*aspect,center.y-radius,
        center.y+radius,-hi.z-.10f,-lo.z+.10f);
    const Camera camera{transformPoint(inverse(view),{center.x,center.y,hi.z+std::max(2.f,length(hi-lo))}),eye*-1.f};
    Environment studio;
    studio.skyColor={.035f,.055f,.085f,1.f};
    studio.groundColor={.20f,.24f,.32f,1.f};
    studio.sunDirection=normalized(eye+V3{-.42f,.6f,.2f});
    studio.sunIntensity=3.0f;
    studio.ambientIntensity=.8f;
    studio.fogDensity=0.f;
    const std::array fill{Light{camera.position+V3{1.1f,.8f,-.5f},32.f,{.55f,.72f,1.f,1.f},11.f}};
    auto settings=GraphicsSettings::high();
    settings.antiAliasing=AntiAliasing::FXAA;
    settings.bloom=Quality::Off;
    settings.upscaler=Upscaler::Off;
    settings.vignette=0.f;
    auto frame=makeFrame(i,camera,studio,settings,projection*view,view,state.preview,true);
    frame.inverseViewProjection=inverse(frame.viewProjection);
    for (unsigned n=0;n<previews.size();++n) {
        prepare(state.scratch,i.jobs,i,previews[n].parts,camera,settings,nullptr,nullptr,
            static_cast<unsigned>(tileWidth),static_cast<unsigned>(tileHeight),nullptr);
        auto& queue=state.scratch.queue;
        tileLights(state.scratch,frame,fill,view,projection,-hi.z-.10f,-lo.z+.10f,state.preview,nullptr);
        renderScene(state,state.preview,frame,queue,atlasView,int(n%columns)*tileWidth,int(n/columns)*tileHeight,
            tileWidth,tileHeight,false,nullptr);
    }
    i.gpu.transition(atlas.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return i.addRenderTexture(std::move(atlas),width,height);
}

} // namespace rf::gfx
