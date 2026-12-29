#include "../internal.hpp"
#include "../texture_blocks.hpp"
#include <cstring>
#include <string>
#include <utility>

namespace rf::gfx {

using namespace vl;

Renderer::Impl::UniformState &Renderer::Impl::uniformState(unsigned p, std::string_view name) {
    auto &cache = uniforms[p];
    auto found = cache.find(name);
    if (found != cache.end()) return found->second;
    std::string owned(name);
    UniformState value;
    value.location = gl.GetUniformLocation(p, owned.c_str());
    return cache.emplace(std::move(owned), std::move(value)).first->second;
}
int Renderer::Impl::uniform(unsigned p, std::string_view name) { return uniformState(p, name).location; }
bool Renderer::Impl::updateUniform(unsigned p, std::string_view name, unsigned type,
                                  const void *data, size_t bytes, int &location) {
    auto &state = uniformState(p, name);
    location = state.location;
    if (location < 0) return false;
    unsigned char *cached = state.bytes.data();
    if (bytes > state.bytes.size()) {
        if (!state.matrix) state.matrix = std::make_unique<std::array<unsigned char, 64>>();
        cached = state.matrix->data();
    }
    if (state.type == type && std::memcmp(cached, data, bytes) == 0) return false;
    state.type = type;
    std::memcpy(cached, data, bytes);
    return true;
}
void Renderer::Impl::sampler(unsigned p, const char *name, unsigned tex, int unit) {
    // Inactive shader inputs need neither a uniform update nor a resource binding.
    int location;
    bool changed = updateUniform(p, name, 3, &unit, sizeof(unit), location);
    if (location < 0) return;
    gl.ActiveTexture(GL_TEXTURE0 + unit);
    gl.BindTexture(GL_TEXTURE_2D, tex);
    if (changed) gl.Uniform1i(location, unit);
}
void Renderer::Impl::matrix(unsigned p, const char *name, const Mat4 &m) {
    int location;
    if (updateUniform(p, name, 1, m.m.data(), sizeof(float) * 16, location))
        gl.UniformMatrix4fv(location, 1, 0, m.m.data());
}
void Renderer::Impl::scalar(unsigned p, const char *name, float value) {
    int location;
    if (updateUniform(p, name, 2, &value, sizeof(value), location)) gl.Uniform1f(location, value);
}
void Renderer::Impl::integer(unsigned p, const char *name, int value) {
    int location;
    if (updateUniform(p, name, 3, &value, sizeof(value), location)) gl.Uniform1i(location, value);
}
void Renderer::Impl::vector(unsigned p, const char *name, V3 value) {
    const float data[] = {value.x, value.y, value.z};
    int location;
    if (updateUniform(p, name, 4, data, sizeof(data), location))
        gl.Uniform3f(location, value.x, value.y, value.z);
}
void Renderer::Impl::common(unsigned p, const Mat4 &m) {
    gl.UseProgram(p);
    matrix(p, "vp", m);
    // A combined world-to-clip multiply rounds z and w independently.
    // Kilometres from the origin that is enough to invert millimetre gaps.
    // The main camera and its prepass can instead project view depth once.
    // Leave shadow frusta and oblique planar captures in their own space.
    const bool projectDepth=!probeCapture && m.m==vp.m && projection.m[11]==-1.f &&
                            projection.m[2]==0.f && projection.m[6]==0.f;
    vector(p,"cameraDepthPlane",projectDepth?V3{-projection.m[10],projection.m[14],1.f}:V3{});
    scalar(p, "overlayNear", camera.nearPlane);
    scalar(p, "overlayBias", 0.f);
    if (environment.inspectionStage<InspectionStage::Lighting) {
        vector(p,"eye",camera.position);
        scalar(p,"viewDistance",settings().viewDistance);
        if (environment.inspectionStage>=InspectionStage::Vertex) {
            scalar(p,"windTime",environment.atmosphere.time);
            scalar(p,"waveStep",environment.deltaSeconds);
            bind(p,"panelMarks",surfaceDamageTexture,16,0x8C2A);
        }
        if (environment.inspectionStage==InspectionStage::Surface) {
            bind(p,"materialNoise",noiseVolume,12,0x806F);
            scalar(p,"rainFilmTime",environment.atmosphere.time);
            vector(p,"sun",normalized(environment.sunDirection));
            scalar(p,"emissionPresentationScale",std::max(1.f,float(height)/float(std::max(1,outputHeight))));
        }
        return;
    }
    scalar(p, "emissionPresentationScale", std::max(1.f,float(height)/float(std::max(1,outputHeight))));
    // Panel deformation and per-pixel wear share the same local-space impacts.
    bind(p,"panelMarks",surfaceDamageTexture,16,0x8C2A);
    if (p == shadowProgram || p == reactiveProgram || p == visibilityProgram) {
        scalar(p, "windTime", environment.atmosphere.time);
        vector(p, "eye", camera.position);
        return;
    }
    matrix(p, "lightVP", lightVP);
    vector(p, "eye", camera.position);
    vector(p, "sun", normalized(environment.sunDirection));
    vector(p, "sunColor", {environment.sunColor.r, environment.sunColor.g, environment.sunColor.b});
    vector(p, "skyColor", {environment.skyColor.r, environment.skyColor.g, environment.skyColor.b});
    vector(p, "groundColor",
           {environment.groundColor.r, environment.groundColor.g, environment.groundColor.b});
    scalar(p, "sunIntensity", environment.sunIntensity);
    scalar(p, "sunAngularRadius", environment.sunAngularRadius);
    integer(p, "physicalLighting", physicalLighting);
    scalar(p, "ambientIntensity", environment.ambientIntensity);
    scalar(p, "viewDistance", settings().viewDistance);
    scalar(p, "storm", environment.storm);
    scalar(p,"fogDensity",environment.aerial.extinctionPerMetre>0.f || (!probeCapture && hasVolumeFog())?
        0.f:environment.fogDensity);
    integer(p, "shadowQuality", int(settings().shadows));
    scalar(p, "windTime", environment.atmosphere.time);
    scalar(p, "rainIntensity", std::clamp(environment.rainIntensity,0.f,1.f));
    scalar(p, "rainFilmTime", environment.atmosphere.time);
    scalar(p,"travelBlur",!probeCapture && historyValid && settings().motionBlur!=Quality::Off &&
        environment.motionBlurScale>0.f?environment.speedEffects.travel:0.f);
    vector(p, "windVector", environment.atmosphere.wind);
    scalar(p, "waveStep", environment.deltaSeconds);
    integer(p, "giMode", int(settings().globalIllumination));
    sampler(p, "shadowMap", shadowDepth, 4);
    sampler(p, "shadowPcf", shadowDepth, 13);
    gl.BindSampler(13, shadowSampler);
    matrix(p, "previousVP", previousVP);
    matrix(p, "view", view);
    matrix(p, "previousView", previousView);
    for(int i=0;i<4;i++)matrix(p,("shadowMatrices["+std::to_string(i)+"]").c_str(),shadowMatrices[i]);
    gl.Uniform4f(uniform(p,"shadowSplits"),shadowSplits[0],shadowSplits[1],shadowSplits[2],shadowSplits[3]);
    gl.Uniform4f(uniform(p,"shadowBlendStarts"),shadowBlendStarts[0],shadowBlendStarts[1],shadowBlendStarts[2],shadowBlendStarts[3]);
    integer(p,"cascadeCount",cascadeCount);
    bindLocalShadows(p);
    integer(p,"deferIndirect",!compactScene && !probeCapture && !customMaterialShader);
    integer(p,"hybridReflection",!probeCapture&&settings().reflections!=Quality::Off);
    sampler(p,"contactDepth",contactDepthValid&&!probeCapture?contactDepth:0,15);
    matrix(p,"contactVP",vp);matrix(p,"contactInvVP",invVp);
    integer(p,"contactShadows",contactDepthValid&&!probeCapture&&settings().shadows!=Quality::Off);
    integer(p,"directSamples",!probeCapture&&settings().stochasticLighting?settings().directLightSamples:0);
    const bool reservoirs=restirActive() && samplesDirectLights();
    integer(p,"restir",reservoirs);
    integer(p,"restirValid",reservoirs && previousReservoirLightCount>0);
    integer(p,"restirHistoryLimit",20);
    integer(p,"restirPreviousLights",int(previousReservoirLightCount));
    integer(p,"restirFrame",int(frameIndex&0x7fffffffu));
    // Unit 18 holds the ray-traced sun mask; settings resolution guarantees the unit exists when it is active.
    const bool rayShadows=stats.rayTracedShadows && !probeCapture;
    integer(p,"rtShadows",rayShadows);
    if(rayShadows)sampler(p,"rtShadowMask",rtShadowMask.texture,18);
    // Unit 17 sits beyond the 16 every program already uses; the allocation gate guarantees it exists.
    if(reservoirs)sampler(p,"reservoirHistory",reservoirHistory.texture,17);
    // Unit 19 holds the refraction snapshot, which only exists when settings resolution found twenty units.
    const bool refracting=refractionActive();
    integer(p,"refraction",refracting);
    if(refracting){
        sampler(p,"refractionMap",refraction.texture,19);
        gl.Uniform2f(uniform(p,"projectionScale"),projection.m[0],projection.m[5]);
    }
    integer(p,"stochasticFrame",int(lightSamplePhase));
    if (caps.gpuVirtualTexturing && p==virtualSceneProgram)
        integer(p,"vtFeedbackPhase",vt.recording<0 || probeCapture?0:1+int((frameIndex/3u*37u)%64u));
    bindAdvanced(p);bindProbe(p);
}
void Renderer::Impl::material(unsigned p, const Material &m) {
    scalar(p, "overlayBias", p==shadowProgram || probeCapture?0.f:m.depthBias);
    if (environment.inspectionStage<InspectionStage::Vertex) {
        vector(p,"diagnosticTint",{m.emissive.r,m.emissive.g,m.emissive.b});
        return;
    }
    integer(p, "waterMotion", int(m.waterMotion));
    integer(p, "windWeightFromAlpha", m.windWeightFromAlpha);
    scalar(p, "waveStrength", m.waveStrength);
    if (environment.inspectionStage==InspectionStage::Vertex) {
        scalar(p,"windStrength",m.windStrength);
        return;
    }
    if (p == reactiveProgram) {
        scalar(p, "windStrength", m.windStrength);
        scalar(p, "textureScale", m.textureScale);
        scalar(p, "grazingOpacity", m.grazingOpacity);
        scalar(p, "glassIOR", m.glassIOR);
        scalar(p, "glassReflectance", m.glassReflectance);
        integer(p, "alphaMode", int(m.alphaMode));
        auto texture=textures.find(m.albedoTexture.value);
        const bool textured=m.surface==SurfaceKind::Textured && texture!=textures.end();
        integer(p,"textured",textured);
        if (textured) sampler(p,"albedoMap",texture->second.object,0);
        return;
    }
    if (p == shadowProgram || p == visibilityProgram) {
        scalar(p, "windStrength", m.windStrength);
        scalar(p, "alphaCutoff", m.alphaCutoff);
        integer(p, "alphaMode", int(m.alphaMode));
        bool masked = m.alphaMode == AlphaMode::Mask && m.surface == SurfaceKind::Textured;
        auto texture = masked ? textures.find(m.albedoTexture.value) : textures.end();
        integer(p, "textured", texture != textures.end());
        if (texture != textures.end())
            sampler(p, "albedoMap", texture->second.object, 0);
        return;
    }
    V3 constantOrm{1,1,1};if(settings().textureQuality==TextureQuality::Lowest){auto orm=textures.find(m.ormTexture.value);if(orm!=textures.end()&&orm->second.averageReady)constantOrm={orm->second.average[0],orm->second.average[1],orm->second.average[2]};}
    vector(p,"paintData",{m.refinish[0],m.refinish[1],m.refinish[2]});
    scalar(p,"paintFlags",m.refinish[3]);
    integer(p,"celShaded",m.celShaded);
    integer(p,"surfaceKind",int(m.surface));integer(p,"surfaceSeed",int(m.surfaceSeed));integer(p,"surfaceWorld",m.surfaceWorld);integer(p,"surfaceUV",m.surfaceUV);
    const bool procedural=m.surface!=SurfaceKind::Textured;
    scalar(p,"grazingOpacity",m.grazingOpacity);
    scalar(p,"glassIOR",m.glassIOR);
    scalar(p,"glassReflectance",m.glassReflectance);
    scalar(p,"glassThickness",m.glassThickness);
    integer(p,"refraction",refractionActive() && refractsGlass(m));
    scalar(p,"diffuseWrap",m.diffuseWrap);
    integer(p,"filterDistantEmission",m.filterDistantEmission);
    if (compactScene) scalar(p,"compactClearcoat",m.clearcoat);
    if (p==minimalProgram || p==minimalOpaqueProgram) {
        scalar(p,"wetness",m.wetness);
        scalar(p,"clearcoatRoughness",m.clearcoatRoughness);
        scalar(p,"indirectSpecular",m.indirectSpecular);
        integer(p,"surfaceWaterFilm",m.surfaceWaterFilm);
        scalar(p,"normalScale",m.normalScale);
        scalar(p,"windStrength",m.windStrength);
        scalar(p,"alphaCutoff",m.alphaCutoff);
        integer(p,"alphaMode",int(m.alphaMode));
        integer(p,"doubleSided",m.doubleSided);
        integer(p,"textureProjection",int(m.projection));
        scalar(p,"textureScale",m.textureScale);
        scalar(p,"roughness",std::clamp(m.roughness*(procedural?1:constantOrm.y),.06f,1.f));
        scalar(p,"metallic",std::clamp(m.metallic*(procedural?1:constantOrm.z),0.f,1.f));
        vector(p,"emissive",{m.emissive.r,m.emissive.g,m.emissive.b});
        const auto color=textures.find(m.albedoTexture.value),emission=textures.find(m.emissiveTexture.value);
        integer(p,"textured",!procedural && color!=textures.end());
        integer(p,"hasEmissive",emission!=textures.end());
        sampler(p,"albedoMap",color==textures.end()?0:color->second.object,0);
        sampler(p,"emissiveMap",emission==textures.end()?0:emission->second.object,1);
        return;
    }
    scalar(p,"wetness",m.wetness);scalar(p,"dust",m.dust);scalar(p,"sheen",m.sheen);scalar(p,"anisotropy",m.anisotropy);
    const bool scattering=settings().subsurfaceScattering!=Quality::Off && !customMaterialShader;
    scalar(p,"subsurface",scattering?m.subsurface:0.f);
    scalar(p,"subsurfaceRadius",m.subsurfaceRadius);
    vector(p,"subsurfaceColor",{m.subsurfaceColor.r,m.subsurfaceColor.g,m.subsurfaceColor.b});
    const bool lowest=settings().textureQuality==TextureQuality::Lowest;
    scalar(p,"parallaxDepthMetres",!lowest && m.alphaMode==AlphaMode::Opaque && m.projection==TextureProjection::UV &&
        !m.virtualTexture.value && m.interiorDepthMetres==0.f?m.parallaxDepthMetres:0.f);
    scalar(p,"thinTransmission",lowest?0.f:m.thinTransmission);
    integer(p,"tireDecalOffset",m.receivesTireDecals && m.alphaMode==AlphaMode::Opaque && !probeCapture ?
        tireDecalOffset:-1);
    scalar(p,"transmissionRadius",m.subsurfaceRadius);
    vector(p,"transmissionTint",{m.subsurfaceColor.r,m.subsurfaceColor.g,m.subsurfaceColor.b});
    scalar(p,"shadingFootprint",std::max(1.f,std::max(float(width)/float(std::max(outputWidth,1)),
        float(height)/float(std::max(outputHeight,1)))));
    scalar(p,"detailCellsPerMetre",lowest?0.f:m.detail.cellsPerMetre);
    vector(p,"detailStrength",{m.detail.color,m.detail.relief,m.detail.roughness});
    scalar(p,"wetnessVariation",m.wetnessVariation);
    integer(p,"surfaceWaterFilm",m.surfaceWaterFilm?(settings().reflections==Quality::Ultra?2:1):0);
    scalar(p,"indirectSpecular",m.indirectSpecular);
    integer(p,"probeReflectionsOnly",m.probeReflectionsOnly);
    scalar(p,"interiorDepth",settings().textureQuality==TextureQuality::Lowest?0.f:m.interiorDepthMetres);
    integer(p,"planarSurface",m.planarReflection);
    integer(p,"lowestTextures",lowest);vector(p,"constantOrm",procedural?V3{1,1,1}:constantOrm);
    scalar(p, "roughness", clamp(m.roughness, .04f, 1));
    scalar(p, "metallic", clamp(m.metallic));
    vector(p, "emissive", {m.emissive.r, m.emissive.g, m.emissive.b});
    integer(p, "receiveShadow", m.receiveShadow);
    const bool virtualMaterial=m.virtualTexture.value && p==virtualSceneProgram;
    const bool bindless=p==bindlessSceneProgram;
    // A bindless material hands the shader 64-bit handles, so no texture unit is bound for any of the four maps.
    const auto handle=[&](TextureId id,int slot) {
        const auto found=textures.find(id.value);
        const auto resident=found==textures.end()?0ull:bindlessHandleFor(found->second);
        const auto value=resident?resident:bindlessFallbackHandle[slot];
        int location;
        const char* const names[]={"albedoMap","normalMap","ormMap","emissiveMap"};
        if(updateUniform(p,names[slot],5,&value,sizeof(value),location))gl.UniformHandleui64(location,value);
    };
    if (virtualMaterial) {
        bindVirtualMaterial(p,m);
    } else if (bindless) {
        const auto base=textures.find(m.albedoTexture.value);
        integer(p,"textured",!procedural&&base!=textures.end());
        handle(m.albedoTexture,0);handle(m.normalTexture,1);handle(m.ormTexture,2);
    } else {
        const auto base=textures.find(m.albedoTexture.value);
        integer(p,"textured",!procedural&&base!=textures.end());
        sampler(p,"albedoMap",base==textures.end()?0:base->second.object,0);
        const auto normal=textures.find(m.normalTexture.value),orm=textures.find(m.ormTexture.value);
        sampler(p,"normalMap",normal==textures.end()?0:normal->second.object,1);
        sampler(p,"ormMap",orm==textures.end()?0:orm->second.object,2);
    }
    const auto emission=textures.find(m.emissiveTexture.value);
    if (bindless) handle(m.emissiveTexture,3);
    else sampler(p,"emissiveMap",emission==textures.end()?0:emission->second.object,3);
    const auto normalMap=textures.find(m.normalTexture.value);
    integer(p,"bc5Normal",!virtualMaterial && normalMap!=textures.end() && normalMap->second.compression==detail::glBc5Normal);
    integer(p, "hasNormal", !procedural&&!lowest&&(virtualMaterial?m.normalScale>0.f:m.normalTexture.value!=0));
    integer(p, "hasOrm", !procedural&&!lowest&&m.ormTexture.value != 0);
    integer(p, "hasEmissive", m.emissiveTexture.value != 0);
    scalar(p, "normalScale", m.normalScale);
    scalar(p, "alphaCutoff", m.alphaCutoff);
    integer(p, "alphaMode", int(m.alphaMode));
    integer(p, "doubleSided", m.doubleSided);
    integer(p, "reactive", m.temporalReactive);
    integer(p, "textureProjection", int(m.projection));
    scalar(p, "textureScale", m.textureScale);
    scalar(p, "macroVariation", lowest?0:m.macroVariation);
    scalar(p, "clearcoat", lowest?0:m.clearcoat);
    scalar(p, "clearcoatRoughness", m.clearcoatRoughness);
    scalar(p, "windStrength", m.windStrength);
    scalar(p, "occlusionStrength", m.occlusionStrength);
}

} // namespace rf::gfx
