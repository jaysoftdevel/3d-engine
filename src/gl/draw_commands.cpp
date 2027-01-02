#include "../internal.hpp"
#include <frontier/detail/camera_depth.hpp>
#include "../instance_packing.hpp"
#include "../queue_order.hpp"
#include "../shadow_work.hpp"
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

namespace rf::gfx {

using namespace vl;

Mat4 Renderer::Impl::model(const Transform &t) const {
    if (t.yaw == 0 && t.pitch == 0 && t.roll == 0) return compose(t.position, Quat{}, t.scale);
    auto axis = [](V3 v, float a) {
        return Quat{v.x * std::sin(a * .5f), v.y * std::sin(a * .5f), v.z * std::sin(a * .5f),
                    std::cos(a * .5f)};
    };
    auto mul = [](Quat a, Quat b) {
        return Quat{
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    };
    return compose(t.position,
                   mul(axis({0, 0, 1}, t.roll), mul(axis({1, 0, 0}, t.pitch), axis({0, 1, 0}, t.yaw))),
                   t.scale);
}
unsigned Renderer::Impl::lodLevel(const GpuMesh &m, const GpuInstance &instance) const {
    if (m.lods.empty())
        return 0;
    const float focal = height / (2 * std::tan(camera.fovDegrees * pi / 360));
    const auto center = transformPoint(instance.model, m.center);
    float scale = 0;
    for (int c = 0; c < 3; c++)
        scale = std::max(scale, length(V3{instance.model.m[c * 4], instance.model.m[c * 4 + 1], instance.model.m[c * 4 + 2]}));
    const float distanceToSurface = std::max(camera.nearPlane, distance(center, camera.position) - m.radius * scale);
    unsigned selected = 0;
    for (size_t i = 0; i < m.lods.size(); i++)
        if (m.lods[i].lodError * scale * focal / distanceToSurface <= m.lodPixelError)
            selected = unsigned(i + 1);
    return selected;
}
void Renderer::Impl::mesh(const GpuMesh &m, std::span<const GpuInstance> batch, bool patches,
                          std::span<const unsigned> selectedLods) {
    if (batch.empty())
        return;
    if(!patches&&!m.lods.empty()){
        if (!selectedLods.empty() && selectedLods.size() != batch.size())
            throw std::logic_error("LOD selections must match the instance batch");
        auto &groups=lodInstanceScratch;
        for (auto &group:groups) group.clear();
        for(size_t i=0;i<batch.size();++i){
            const unsigned selected=selectedLods.empty()?lodLevel(m,batch[i]):selectedLods[i];
            if (selected>=groups.size() || selected>m.lods.size())
                throw std::logic_error("LOD selection is out of range");
            groups[selected].push_back(batch[i]);
            if(countDraws&&selected){stats.lodInstances++;stats.lodTrianglesSaved+=(m.count-m.lods[selected-1].count)/3;}
        }
        drawInstances(m, groups[0], false);
        for (size_t i = 0; i < m.lods.size(); ++i)
            drawInstances(m.lods[i], groups[i + 1], false);
        return;
    }
    drawInstances(m, batch, patches);
}
void Renderer::Impl::uploadPreparedInstances() {
    if (!caps.instanceStreaming || prepared.empty() || gpuDrivenActive()) {
        preparedInstances.clear();
        return;
    }
    preparedInstanceSlots.resize(prepared.size());
    // Keep off-screen casters out of visible runs. Workers populate CPU
    // storage and the inverse slot map before the single context upload.
    instanceOrder.clear();
    instanceOrder.reserve(opaqueOrder.size()+transparentOrder.size());
    instanceOrder.insert(instanceOrder.end(),cameraOpaqueOrder.begin(),cameraOpaqueOrder.end());
    instanceOrder.insert(instanceOrder.end(),transparentOrder.begin(),transparentOrder.end());
    if (cameraOpaqueOrder.size()!=opaqueOrder.size())
        for (auto i:opaqueOrder) if (!prepared[i].cameraVisible) instanceOrder.push_back(i);
    detail::packInstances(jobs,prepared,instanceOrder,preparedInstances,preparedInstanceSlots);
    if (preparedInstances.empty()) return;
    instanceCapacity=std::max({std::size_t{8192},instanceCapacity,preparedInstances.size()*2+4096});
    gl.BindBuffer(GL_ARRAY_BUFFER,instanceBuffer);
    gl.BufferData(GL_ARRAY_BUFFER,instanceCapacity*sizeof(GpuInstance),nullptr,GL_STREAM_DRAW);
    const auto bytes=preparedInstances.size()*sizeof(GpuInstance);
    gl.BufferSubData(GL_ARRAY_BUFFER,0,bytes,preparedInstances.data());
    instanceOffset=preparedInstances.size();
    preparedInstanceSerial=++instanceSerial;
    ++stats.instanceBufferAllocations;
    ++stats.instanceUploads;
    stats.instanceUploadBytes+=bytes;
}
void Renderer::Impl::drawInstances(const GpuMesh &m, std::span<const GpuInstance> batch, bool patches,
                                   std::optional<unsigned> preloaded) {
    if (batch.empty())
        return;
    constexpr GLenum unsignedInt = 0x1405, patchMode = 0x000E, patchVertices = 0x8E72;
    const GLenum mode = patches ? patchMode : GL_TRIANGLES;
    if (patches)
        gl.PatchParameteri(patchVertices, 4);
    bindMesh(m);
    gl.BindBuffer(GL_ARRAY_BUFFER, instanceBuffer);
    if (caps.instanceStreaming) {
        if (!preloaded) {
            // Each draw owns a distinct slice until storage is orphaned at wrap or next frame.
            if (batch.size() > instanceCapacity - instanceOffset) {
                instanceCapacity = std::max({std::size_t{8192}, instanceCapacity, batch.size()});
                gl.BufferData(GL_ARRAY_BUFFER, instanceCapacity * sizeof(GpuInstance), nullptr, GL_STREAM_DRAW);
                instanceOffset = 0;
                ++instanceSerial;
                ++stats.instanceBufferAllocations;
            }
            constexpr GLenum write = 0x0002, unsynchronized = 0x0020;
            const auto offset = instanceOffset * sizeof(GpuInstance);
            if (auto *mapped = gl.MapBufferRange(GL_ARRAY_BUFFER, offset, batch.size_bytes(), write | unsynchronized)) {
                std::memcpy(mapped, batch.data(), batch.size_bytes());
                if (!gl.UnmapBuffer(GL_ARRAY_BUFFER))
                    throw std::runtime_error("Instance upload storage became invalid");
            } else {
                gl.BufferSubData(GL_ARRAY_BUFFER, offset, batch.size_bytes(), batch.data());
            }
            preloaded=static_cast<GLuint>(instanceOffset);
            instanceOffset+=batch.size();
            ++stats.instanceUploads;
            stats.instanceUploadBytes+=batch.size_bytes();
        }
        const auto base=*preloaded;
        if (m.ibo)
            gl.DrawElementsInstancedBaseInstance(mode, m.count, unsignedInt, nullptr, batch.size(), base);
        else
            gl.DrawArraysInstancedBaseInstance(mode, 0, m.count, batch.size(), base);
    } else {
        gl.BufferData(GL_ARRAY_BUFFER, batch.size_bytes(), batch.data(), GL_STREAM_DRAW);
        ++stats.instanceBufferAllocations;
        ++stats.instanceUploads;
        stats.instanceUploadBytes+=batch.size_bytes();
        if (m.ibo)
            gl.DrawElementsInstanced(mode, m.count, unsignedInt, nullptr, batch.size());
        else
            gl.DrawArraysInstanced(mode, 0, m.count, batch.size());
    }
    if (countDraws) {
        ++stats.drawCalls;
        stats.triangles += patches
            ? m.count / 4 * stats.terrainSubdivisions * stats.terrainSubdivisions * 2
            : m.count / 3 * batch.size();
    }
}
void Renderer::Impl::prepareCommands(const std::optional<PlanarView>& mirror) {
    // Keep constructed storage across frames instead of initializing every instance twice.
    opaqueOrder.clear();
    cameraOpaqueOrder.clear();
    transparentOrder.clear();
    const auto started = std::chrono::steady_clock::now();
    prepared.resize(commands.size());
    const float farPlane=camera.farPlane>0.f?camera.farPlane:settings().viewDistance;
    const CullingFrustum cameraFrustum(vp,camera.position,camera.direction,farPlane);
    const float rangeSquared=settings().viewDistance*settings().viewDistance;
    const bool shadowSun=shadowFbo && environment.sunIntensity>0.f;
    // A single streetlamp used to keep every off-camera local caster
    // alive. Test just the finite influence volumes before packing instances.
    // Fall back conservatively if an unusually large light list fills the array.
    std::array<const Light*,32> shadowLights{};
    unsigned shadowCount=0;
    if (shadowFbo) for (const auto& light:lights) {
        if (!light.castShadow || light.shadowStrength<=0.f || light.intensity<=0.f) continue;
        if (shadowCount==shadowLights.size()) { ++shadowCount; break; }
        shadowLights[shadowCount++]=&light;
    }
    const auto affectsLocal=[&](const Draw& draw,const DrawBounds& bounds) {
        if (!draw.material.castLocalShadow || !shadowCount) return false;
        if (shadowCount>shadowLights.size()) return true;
        for (unsigned i=0;i<shadowCount;++i) {
            const auto& light=*shadowLights[i];
            if (draw.shadowLightId && draw.shadowLightId!=light.shadowId) continue;
            const float reach=light.radius+length(light.sourceSpan)+.10f;
            if (bounds.distanceSquared(light.position)<=reach*reach) return true;
        }
        return false;
    };
    const auto probePositions=environment.inspectionStage>=InspectionStage::Lighting?
        probeCapturePositions():std::array<std::optional<V3>,2>{};
    const auto mirrorFrustum=mirror && !mirror->reuse?
        std::optional<CullingFrustum>(std::in_place,mirror->viewProjection):std::nullopt;
    // A receiver in the camera frustum can see an off-camera caster along
    // the sun direction. Do not restrict cached pages or auxiliary views to
    // today's camera. Their receivers can lie outside this frame.
    std::optional<detail::SunReceiverHull> sunReceivers;
    if (shadowSun && !mirrorFrustum && !probePositions[0] && !probePositions[1] &&
        !pagedShadowsActive() && length(environment.sunDirection)>.1f && shadowSize>=32) {
        const float reach=environment.shadowDistance>0.f?std::clamp(environment.shadowDistance,16.f,250.f):
            std::min(settings().viewDistance*.7f,180.f);
        const float w=reach/std::abs(projection.m[0]),h=reach/std::abs(projection.m[5]);
        const float radius=std::sqrt(w*w+h*h+reach*reach*.25f)+2.25f;
        sunReceivers.emplace(vp,normalized(environment.sunDirection),2.f*radius/float(shadowSize/2));
    }
    const auto reflectionCandidate=[&](const Draw& draw,const DrawBounds& bounds) {
        if (!draw.captureInReflections || draw.material.planarReflection) return false;
        if (mirrorFrustum && bounds.distanceSquared(mirror->camera.position)<=rangeSquared &&
            mirrorFrustum->intersects(bounds)) return true;
        return draw.captureInProbes && std::any_of(probePositions.begin(),probePositions.end(),[&](const auto& position) {
            return position && bounds.distanceSquared(*position)<=rangeSquared;
        });
    };
    auto bits = [](float f) {
        unsigned u;
        std::memcpy(&u, &f, 4);
        return u;
    };
    auto key = [&](const Draw &c) {
        auto &a = c.material;
        return BatchKey{a.virtualTexture.value!=0,
                        a.virtualTexture.value,
                        a.albedoTexture.value,
                        a.normalTexture.value,
                        a.ormTexture.value,
                        a.emissiveTexture.value,
                        bits(a.roughness),
                        bits(a.metallic),
                        bits(a.emissive.r),
                        bits(a.emissive.g),
                        bits(a.emissive.b),
                        unsigned(a.filterDistantEmission)|(unsigned(a.celShaded)<<1u),
                        unsigned(a.receiveShadow),
                        c.fragmentMode(),
                        bits(a.alphaCutoff),
                        bits(a.normalScale),
                        unsigned(a.doubleSided),
                        unsigned(a.temporalReactive),
                        unsigned(a.projection),
                        bits(a.textureScale),
                        bits(a.macroVariation),
                        bits(a.clearcoat),
                        bits(a.clearcoatRoughness),
                        bits(a.windStrength),unsigned(a.windWeightFromAlpha),
                        bits(a.occlusionStrength),unsigned(a.surface),a.surfaceSeed,unsigned(a.surfaceWorld),bits(a.wetness),bits(a.dust),bits(a.sheen),bits(a.anisotropy),unsigned(a.surfaceUV),
                        bits(a.detail.cellsPerMetre),bits(a.detail.color),bits(a.detail.relief),bits(a.detail.roughness),
                        bits(a.wetnessVariation),bits(a.grazingOpacity),bits(a.glassIOR),bits(a.glassReflectance),bits(a.glassThickness),
                        unsigned(a.waterMotion),bits(a.waveStrength),bits(a.indirectSpecular),bits(a.diffuseWrap),
                        bits(a.subsurface),bits(a.subsurfaceRadius),bits(a.subsurfaceColor.r),bits(a.subsurfaceColor.g),bits(a.subsurfaceColor.b),
                        bits(a.interiorDepthMetres),unsigned(a.planarReflection),bits(a.depthBias),
                        unsigned(a.probeReflectionsOnly),bits(a.parallaxDepthMetres),bits(a.thinTransmission),
                        unsigned(a.receivesTireDecals),bits(a.refinish[0]),bits(a.refinish[1]),
                        bits(a.refinish[2]),bits(a.refinish[3]),c.mesh.value};
    };
    const auto &meshLookup = std::as_const(meshes);
    const auto &motionLookup = std::as_const(previousModels);
    const bool trackMotion=!compactScene && environment.inspectionStage>=InspectionStage::Screen;
    auto prepare = [&](size_t lo, size_t hi) {
      for (size_t index = lo; index < hi; ++index) {
        const auto &c = commands[index];
        prepared[index].source = nullptr;
        auto mesh = meshLookup.find(c.mesh.value);
        if (mesh == meshLookup.end())
            continue;
        Mat4 x = c.modelMatrix ? *c.modelMatrix : model(c.transform);
        const auto &geometry=mesh->second;
        const auto extent=geometry.halfExtent;
        const unsigned mark=c.surfaceDamage.marks.value;
        const DamageRange damage=mark?surfaceDamageRanges[mark-1]:DamageRange{};
        // The vertex shader applies wind in world X/Z, after the affine model transform.
        const float windWeight=c.material.windWeightFromAlpha?1.f:geometry.maxAbsV;
        const float sway=std::abs(c.material.windStrength)*windWeight*windWeight;
        const auto support=[&](int row) {
            return std::abs(x.m[row])*(extent.x+damage.padding)+std::abs(x.m[row+4])*(extent.y+damage.padding)+
                   std::abs(x.m[row+8])*(extent.z+damage.padding)+c.tireContact.compression+.003f;
        };
        const float waves=c.material.waveStrength*(c.material.waterMotion==WaterMotion::Swell?.127f:
            c.material.waterMotion==WaterMotion::Ripple?.0037f:0.f);
        const DrawBounds bounds{transformPoint(x,geometry.center),{support(0)+sway,support(1)+waves,support(2)+sway}};
        const float distanceSquared=bounds.distanceSquared(camera.position);
        const float cameraRangeSquared=c.viewDistanceOverride>0.f?c.viewDistanceOverride*c.viewDistanceOverride:rangeSquared;
        const bool inCamera=c.drawInCamera && distanceSquared<=cameraRangeSquared && cameraFrustum.intersects(bounds);
        if (!inCamera) {
            const bool solid=c.material.alphaMode==AlphaMode::Opaque || c.material.alphaMode==AlphaMode::Mask;
            if (!solid) continue;
            const bool shadow=distanceSquared<=rangeSquared && c.material.castShadow &&
                ((shadowSun && !c.shadowLightId && (!sunReceivers || sunReceivers->contributes(bounds))) ||
                    affectsLocal(c,bounds));
            if (!shadow && !reflectionCandidate(c,bounds)) continue;
        }
        const auto old=!trackMotion || !c.objectId || c.staticTransform?motionLookup.end():motionLookup.find(c.objectId);
        const bool hasHistory=historyValid && old!=motionLookup.end();
        GpuInstance instance{x,hasHistory?old->second.model:x,c.material.albedo,c.tireContact,
                             hasHistory?old->second.tireCompression:c.tireContact.compression};
        if (mark) {
            // Negative values mark a buffer range. Positive values are tire radii.
            instance.normal[3]=-float(damage.first+1u);
            instance.normal[7]=c.surfaceDamage.brittle?1.f:0.f;
            instance.normal[11]=0.f;
        }
        const unsigned selectedLod=lodLevel(geometry,instance);
        // Contacts attenuate the opaque road before glass, particles and
        // emissive halos. Sorting them first also keeps one instance run.
        const float sortDepth=c.fragmentMode()==4u?std::numeric_limits<float>::max():
            dot(bounds.center-camera.position,camera.direction);
        prepared[index] =
            {&c, &mesh->second,
             instance,
             key(c),bounds,distanceSquared,sortDepth,damage.stamp,
             selectedLod,inCamera};
      }
    };
    stats.preparationWorkers = jobs.parallelFor(commands.size(), 2048, prepare);
    // All workers have finished reading the previous frame. Record the
    // next history during the existing traversal, in submission order.
    previousModels.clear();
    const bool considerDepth=!compactScene && !settings().wireframe && !customMaterialShader &&
        !terrainRequested && scatterCommands.empty() && prepared.size()>=16;
    detail::CameraDepthCost depthCost{projection.m[0]*projection.m[5]};
    for (size_t index = 0; index < prepared.size(); ++index) {
        if (!prepared[index].source) continue;
        const auto &c = *prepared[index].source;
        const auto& item=prepared[index];
        if (considerDepth && item.cameraVisible && c.material.alphaMode==AlphaMode::Opaque) {
            const auto& geometry=item.lodLevel?item.mesh->lods[item.lodLevel-1]:*item.mesh;
            depthCost.add(item.bounds.halfExtent,item.sortDepth,static_cast<unsigned>(geometry.count));
        }
        if (trackMotion && c.objectId && !c.staticTransform)
            previousModels[c.objectId]={prepared[index].instance.model,c.tireContact.compression};
        const bool blend = c.material.alphaMode == AlphaMode::Blend || c.material.alphaMode == AlphaMode::Additive;
        (blend ? transparentOrder : opaqueOrder).push_back(index);
    }
    adaptiveCameraDepth=depthCost.worthwhile(width,height);
    // The merge scratch becomes the instance gather order after sorting.
    detail::orderQueue(jobs,opaqueOrder,instanceOrder,[&](size_t a,size_t b) {
        const auto& left=prepared[a].key;
        const auto& right=prepared[b].key;
        const int compare=std::memcmp(left.data(),right.data(),(left.size()-1u)*sizeof(left[0]));
        if (compare) return compare<0;
        if (left.back()!=right.back()) return left.back()<right.back();
        // Pack camera instances into contiguous ranges. Keep each level
        // together even when the submission alternates near and far copies.
        if (prepared[a].lodLevel!=prepared[b].lodLevel)
            return prepared[a].lodLevel<prepared[b].lodLevel;
        return prepared[a].cameraVisible && !prepared[b].cameraVisible;
    });
    detail::orderQueue(jobs,transparentOrder,instanceOrder,[&](size_t a, size_t b) {
        return prepared[a].sortDepth > prepared[b].sortDepth;
    });
    for (auto index:opaqueOrder) if (prepared[index].cameraVisible) cameraOpaqueOrder.push_back(index);
    if (compactScene && !gpuDrivenActive() && !customMaterialShader && !settings().wireframe)
        detail::foregroundFirst(prepared,cameraOpaqueOrder,instanceOrder);
    stats.sceneDraws=unsigned(cameraOpaqueOrder.size()+transparentOrder.size());
    stats.culledDraws=unsigned(commands.size())-stats.sceneDraws;
    if (gpuDrivenActive())
        prepareGpuDriven();
    else {
        gpuBatches.clear();
        meshletBatches.clear();
        cpuOpaqueOrder.clear();
        cameraCpuOpaqueOrder.clear();
    }
    stats.preparationMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
}
void Renderer::Impl::drawCommands(unsigned p, const Mat4 &matrix, bool shadow, bool transparent,
                                  bool depthOnly,std::span<const std::size_t> subset) {
    // A paged shadow update can cull to a smaller frustum than it rasterizes.
    const auto &rasterMatrix = shadow ? lightVP : matrix;
    common(p, rasterMatrix);
    if (transparent) {
        integer(p,"deferIndirect",0);
        integer(p,"hybridReflection",0);
        integer(p,"restir",0);
        integer(p,"rtShadows",0);
        if (p!=reactiveProgram) bindLayerFog(p);
    }
    const bool cameraPass=!shadow && !probeCapture;
    // Camera visibility was resolved when the orders were built.
    std::optional<CullingFrustum> passFrustum;
    if (!cameraPass) passFrustum.emplace(matrix);
    const PreparedDraw *first = nullptr;
    const PreparedDraw *boundMaterial = nullptr;
    instanceScratch.clear();
    lodLevelScratch.clear();
    // After the depth prepass, opaque surfaces only shade the visible fragment; masked ones still resolve alpha.
    const bool lateDepth = depthPrepassed && p == sceneProgram && !transparent;
    const bool useVirtual=!vt.sources.empty() && !transparent && !shadow && !depthOnly &&
        !customMaterialShader && p==sceneProgram && textureEdgeLimit(settings().textureQuality)>64;
    const bool useCompactOpaque=compactScene && cameraPass && !transparent && !depthOnly && p==minimalProgram;
    unsigned active=p;
    // Alternate programs initialise their shared uniforms once per pass.
    std::array<bool, 3> alternateReady{};
    // Eligible opaque batches are culled and compacted by a compute shader; the rest keep the CPU path.
    const bool gpuPass = !transparent && gpuDrivenActive() && (!gpuBatches.empty() || !meshletBatches.empty());
    const auto planes=gpuPass?frustumPlanes(matrix):FrustumPlanes{};
    const bool bindlessPass = p == sceneProgram && bindlessActive() && !shadow && !depthOnly;
    const bool refractionPass = transparent && p == surfaceProgram() && refractionActive();
    unsigned runStart=0,runLength=0;
    const auto sameDepthState=[](const Material& a,const Material& b) {
        return a.alphaMode==AlphaMode::Opaque && b.alphaMode==AlphaMode::Opaque &&
            a.windStrength==b.windStrength && a.windWeightFromAlpha==b.windWeightFromAlpha &&
            a.waterMotion==b.waterMotion && a.waveStrength==b.waveStrength &&
            a.depthBias==b.depthBias;
    };
    auto flush = [&](int command = -1, const MeshletBatch *meshlet = nullptr) {
        if (!first)
            return;
        if (refractionPass && refractsGlass(first->source->material)) {
            // Each glass batch sees the scene as drawn so far, including panes behind it.
            snapshotRefraction();
            gl.UseProgram(active);
            boundMaterial=nullptr;
            if (countDraws)
                ++stats.refractedGlassBatches;
        }
        if (lateDepth) {
            bool opaque = first->source->material.alphaMode == AlphaMode::Opaque;
            gl.DepthFunc(opaque ? 0x0202 : 0x0201);
            gl.DepthMask(!opaque);
        }
        const auto& surface=first->source->material;
        unsigned shader=useVirtual && surface.virtualTexture.value?unsigned(virtualSceneProgram):p;
        if (useCompactOpaque && surface.alphaMode==AlphaMode::Opaque) {
            // Only solid fragments may write depth before shading. Masked leaves and grilles
            // still discard before depth writes, and blended surfaces retain their own pass.
            shader=minimalOpaqueProgram;
        }
        if (shader==p && bindlessPass && bindlessEligible(surface)) {
            shader=bindlessSceneProgram;
            if (countDraws) ++stats.bindlessBatches;
        }
        if (shader!=active) {
            active=shader;
            boundMaterial=nullptr;
            const int slot=shader==virtualSceneProgram?0:shader==bindlessSceneProgram?1:shader==minimalOpaqueProgram?2:-1;
            if (slot>=0 && !alternateReady[slot]) {
                common(shader,rasterMatrix);
                alternateReady[slot]=true;
            } else gl.UseProgram(shader);
        }
        if (!boundMaterial || (!std::equal(first->key.begin(),first->key.end()-1,boundMaterial->key.begin()) &&
            !((depthOnly || shadow) && sameDepthState(surface,boundMaterial->source->material)))) {
            material(shader,surface);
            if (transparent && !customMaterialShader && first->source->fragmentMode()==4u && p==surfaceProgram())
                integer(shader,"alphaMode",4);
            if (depthOnly && shader==shadowProgram && !shadow && !probeCapture)
                scalar(shader,"overlayBias",surface.depthBias);
            boundMaterial=first;
        }
        if (transparent && p == surfaceProgram())
            gl.BlendFunci(0,GL_SRC_ALPHA,first->source->material.alphaMode == AlphaMode::Additive
                                           ? GL_ONE
                                           : GL_ONE_MINUS_SRC_ALPHA);
        if (meshlet) {
            drawMeshlets(*meshlet, planes, shadow, active);
            return;
        }
        if (command >= 0) {
            bindMesh(*first->mesh);
            const auto offset=reinterpret_cast<const void *>(std::uintptr_t(command) * 5 * sizeof(unsigned));
            if (first->mesh->ibo) gl.DrawElementsIndirect(GL_TRIANGLES, 0x1405, offset);
            else gl.DrawArraysIndirect(GL_TRIANGLES, offset);
            if (countDraws)
                ++stats.drawCalls;
            ++stats.indirectDraws;
            return;
        }
        if (runLength) {
            const auto level=first->lodLevel;
            const auto& geometry=level?first->mesh->lods[level-1]:*first->mesh;
            if (level && countDraws) {
                stats.lodInstances+=runLength;
                stats.lodTrianglesSaved+=runLength*((first->mesh->count-geometry.count)/3u);
            }
            // drawInstances falls back to uploading this span if a previous
            // pass orphaned the shared buffer and changed its serial.
            const auto range=std::span<const GpuInstance>(preparedInstances).subspan(runStart,runLength);
            if (preparedInstanceSerial==instanceSerial) drawInstances(geometry,range,false,runStart);
            else drawInstances(geometry,range,false);
            runLength=0;
        } else
            mesh(*first->mesh,instanceScratch,false,probeCapture?std::span<const unsigned>{}:std::span<const unsigned>{lodLevelScratch});
        instanceScratch.clear();
        lodLevelScratch.clear();
    };
    const auto& opaque=gpuPass?(cameraPass?cameraCpuOpaqueOrder:cpuOpaqueOrder):
        (cameraPass?cameraOpaqueOrder:opaqueOrder);
    const auto order=subset.empty()?std::span<const std::size_t>(transparent?transparentOrder:opaque):subset;
    const float rangeSquared=settings().viewDistance*settings().viewDistance;
    for (auto index : order) {
        const auto &draw = prepared[index];
        if (probeCapture && (!draw.source->captureInReflections || draw.source->material.planarReflection ||
            (!planarCapture && !draw.source->captureInProbes)))
            continue;
        if (shadow) {
            const auto& caster=*draw.source;
            if (!caster.material.castShadow ||
                (localShadowDrawLight && !caster.material.castLocalShadow) ||
                (caster.shadowLightId && caster.shadowLightId!=localShadowDrawLight))
                continue;
        }
        if (depthOnly && draw.source->material.alphaMode != AlphaMode::Opaque)
            continue;
        if (!cameraPass && ((probeCapture?draw.bounds.distanceSquared(camera.position):draw.distanceSquared)>rangeSquared ||
            !passFrustum->intersects(draw.bounds)))
            continue;
        if (p==oitSceneProgram)
            ++stats.orderIndependentDraws;
        // Opaque depth draws can merge when their geometry and displacement match.
        bool same=false;
        if (first && first->mesh==draw.mesh) {
            const auto& a=first->source->material;
            const auto& b=draw.source->material;
            same=(first->key==draw.key && !(refractionPass && refractsGlass(a))) ||
                ((depthOnly || shadow) && sameDepthState(a,b));
        }
        // Preserve the shared instance slice across level changes. The
        // general fallback still covers clipped shadow lists and probes.
        if (same && !transparent && !probeCapture && runLength && first->lodLevel!=draw.lodLevel)
            same=false;
        if (first && !same) {
            flush();
            first = nullptr;
        }
        if (!first)
            first = &draw;
        if (instanceScratch.empty() && !preparedInstances.empty() &&
            (!probeCapture || draw.mesh->lods.empty())) {
            const auto slot=preparedInstanceSlots[index];
            if (!runLength) runStart=slot;
            if (slot==runStart+runLength && first->lodLevel==draw.lodLevel) {
                ++runLength;
                continue;
            }
            // A filtered caster list or mixed LOD batch can have gaps.
            // Repack only those batches, preserving their instance order.
            const auto begin=preparedInstances.begin()+runStart;
            instanceScratch.insert(instanceScratch.end(),begin,begin+runLength);
            lodLevelScratch.assign(runLength,first->lodLevel);
            runLength=0;
        }
        instanceScratch.push_back(draw.instance);
        lodLevelScratch.push_back(draw.lodLevel);
    }
    flush();
    if (gpuPass) {
        const auto eligible=[&](unsigned flags,bool cameraVisible,const DrawBounds& bounds) {
            if (depthOnly && !(flags&8u)) return false;
            if (cameraPass) return cameraVisible;
            if (probeCapture && (!(flags&4u) || (!planarCapture && !(flags&128u)))) return false;
            if (shadow && (!(flags&1u) || (localShadowDrawLight && !(flags&2u)))) return false;
            // Unions can round inwards by a few ulps. Leave a small margin around each group;
            // the GPU still applies the exact per-instance and per-cluster bounds.
            constexpr V3 margin{.004f,.004f,.004f};
            const DrawBounds padded{bounds.center,bounds.halfExtent+margin};
            return padded.distanceSquared(camera.position)<=rangeSquared && passFrustum->intersects(padded);
        };
        indirectPassOrder.clear();
        meshletPassOrder.clear();
        for (size_t b=0;b<gpuBatches.size();++b) {
            const auto& batch=gpuBatches[b];
            if (eligible(batch.flags,batch.cameraVisible,batch.bounds)) indirectPassOrder.push_back(b);
        }
        for (size_t b=0;b<meshletBatches.size();++b) {
            const auto& batch=meshletBatches[b];
            if (eligible(batch.flags,batch.cameraVisible,batch.bounds) &&
                (!shadow || !batch.shadowLight || batch.shadowLight==localShadowDrawLight))
                meshletPassOrder.push_back(b);
        }
        if (!indirectPassOrder.empty() || !meshletPassOrder.empty()) {
            // CPU fallback draws can orphan the shared buffer. Reserve its GPU slice afterwards.
            cullOnGpu(planes,shadow,depthOnly,active,!indirectPassOrder.empty());
            for (const auto b:indirectPassOrder) {
                first=gpuBatches[b].sample;
                flush(int(b));
            }
            for (const auto b:meshletPassOrder) {
                const auto& batch=meshletBatches[b];
                first=batch.sample;
                flush(-1,&batch);
            }
        }
        first = nullptr;
    }
    if (lateDepth) {
        gl.DepthFunc(0x0201);
        gl.DepthMask(1);
    }
}

} // namespace rf::gfx
