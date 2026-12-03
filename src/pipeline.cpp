#include "internal.hpp"
#include <utility>
#include <chrono>
#include <cstring>
#include <stdexcept>

namespace rf::gfx {
using namespace vl;
TargetBuffer Renderer::Impl::target(unsigned internal, unsigned format, int w, int h) {
    if (!w)
        w = width;
    if (!h)
        h = height;
    TargetBuffer t;
    t.texture = texture(w, h, internal, format, GL_FLOAT);
    gl.GenFramebuffers(1, &t.fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.texture, 0);
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Incomplete postprocess target");
    return t;
}
void Renderer::Impl::destroy(TargetBuffer &t) {
    if (t.fbo)
        gl.DeleteFramebuffers(1, &t.fbo);
    if (t.texture)
        gl.DeleteTextures(1, &t.texture);
    t = {};
}
void Renderer::Impl::releaseTargets() {
    releaseUpscale();
    releaseDenoise();
    releaseSubsurface();
    releaseRtShadows();
    releaseRefraction();
    releaseVisibility();
    releaseWorldGi();
    releasePagedShadows();
    destroy(reservoirHistory);
    for (auto *t : {&aoRaw, &aoA, &aoB, &lit, &dof, &display, &edges, &weights, &fogTarget, &fogScattering, &aerialTarget, &motionTarget})
        destroy(*t);
    for (auto &t : directHistory)destroy(t);directHistoryValid=false;
    releaseLightingHistory();
    for (auto &t : temporal)
        destroy(t);
    for (auto &t : focus)
        destroy(t);
    focusValid = false;
    for (auto &t : exposure)
        destroy(t);
    destroy(luminance);
    for (auto &t : bloomPyramid)
        destroy(t);
    for (auto &t : bloomScratch)
        destroy(t);
    bloomPyramid.clear();
    bloomScratch.clear();
    for (auto *tex :
         {&sceneColor, &sceneNormal, &sceneSurface, &sceneAlbedo, &sceneDirect, &sceneDepth, &shadowDepth, &sceneMotion, &particleDepth,
          &oitAccum, &oitReveal, &sceneReservoir})
        if (*tex) {
            gl.DeleteTextures(1, tex);
            *tex = 0;
        }
    for (auto *fbo : {&sceneFbo, &msaaFbo, &shadowFbo, &transparentFbo, &particleDepthFbo, &oitFbo})
        if (*fbo) {
            gl.DeleteFramebuffers(1, fbo);
            *fbo = 0;
        }
    gl.DeleteRenderbuffers(7, msaaBuffers.data());
    msaaBuffers.fill(0);
    shadowSize = 0;
    sunShadowsValid = false;
    localShadows={};
}
void Renderer::Impl::allocate() {
    auto [w, h] = context.dimensions();
    w = std::clamp(w, 1, std::min(caps.maxTextureSize, 8192));
    h = std::clamp(h, 1, std::min(caps.maxTextureSize, 8192));
    int ow = w, oh = h;
    w = std::min(caps.maxTextureSize, int(std::round(w * settings().renderScale)));
    h = std::min(caps.maxTextureSize, int(std::round(h * settings().renderScale)));
    int samples = settings().antiAliasing == AntiAliasing::MSAA ? settings().msaaSamples : 1;
    if (!buffersDirty && w == width && h == height && samples == allocatedSamples && ow == outputWidth &&
        oh == outputHeight && compactScene==minimalFrame())
        return;
    releaseTargets();
    compactScene=minimalFrame();
    width = w;
    outputWidth = ow;
    outputHeight = oh;
    historyValid = false;
    height = h;
    allocatedSamples = samples;
    buffersDirty = false;
    sceneColor = texture(w, h, GL_RGBA16F, GL_RGBA, GL_FLOAT);
    if(!compactScene){sceneNormal = texture(w, h, GL_RGBA16F, GL_RGBA, GL_FLOAT);
    sceneMotion = texture(w, h, GL_RGBA16F, GL_RGBA, GL_FLOAT);
    sceneSurface = texture(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
    sceneAlbedo=texture(w,h,GL_RGBA8,GL_RGBA,GL_UNSIGNED_BYTE);
    if (settings().stochasticLighting || settings().subsurfaceScattering != Quality::Off)
        sceneDirect=texture(w,h,GL_RGBA16F,GL_RGBA,GL_FLOAT);
    }
    sceneDepth = texture(w, h, 0x81A6, 0x1902, GL_FLOAT);
    gl.BindTexture(GL_TEXTURE_2D, sceneDepth);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2600);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, 0x2600);
    gl.GenFramebuffers(1, &sceneFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
    const bool reservoirs = settings().reservoirLighting && settings().stochasticLighting && !compactScene &&
                            samples == 1 && sceneDirect && caps.maxFragmentTextureUnits >= 18;
    if (reservoirs) {
        // Light index, contribution weight, packed normal and view depth per pixel; read back one frame later.
        sceneReservoir = texture(w, h, 0x8814, GL_RGBA, GL_FLOAT);
        reservoirHistory = target(0x8814, GL_RGBA, w, h);
        gl.BindFramebuffer(GL_FRAMEBUFFER, reservoirHistory.fbo);
        gl.ClearColor(0, 0, 0, 0);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        gl.BindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
    }
    unsigned colorTextures[] = {sceneColor, sceneNormal, sceneSurface, sceneMotion, sceneAlbedo, sceneDirect, sceneReservoir};
    unsigned attachments[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1, GL_COLOR_ATTACHMENT0 + 2,
                              GL_COLOR_ATTACHMENT0 + 3,GL_COLOR_ATTACHMENT0 + 4,GL_COLOR_ATTACHMENT0 + 5,
                              GL_COLOR_ATTACHMENT0 + 6};
    const int colorCount=sceneColorCount();
    for (int n = 0; n < colorCount; n++)
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, attachments[n], GL_TEXTURE_2D, colorTextures[n], 0);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, sceneDepth, 0);
    gl.DrawBuffers(colorCount, attachments);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Incomplete scene framebuffer");
    if (samples > 1) {
        gl.GenFramebuffers(1, &msaaFbo);
        gl.BindFramebuffer(GL_FRAMEBUFFER, msaaFbo);
        gl.GenRenderbuffers(7, msaaBuffers.data());
        unsigned formats[] = {GL_RGBA16F, GL_RGBA16F, GL_RGBA8, GL_RGBA16F, GL_RGBA8, GL_RGBA16F, 0x81A6};
        for (int n = 0; n < 7; n++) {
            if (n==5 && !sceneDirect) continue;
            gl.BindRenderbuffer(0x8D41, msaaBuffers[n]);
            gl.RenderbufferStorageMultisample(0x8D41, samples, formats[n], w, h);
            gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, n == 6 ? 0x8D00 : attachments[n], 0x8D41,
                                       msaaBuffers[n]);
        }
        gl.DrawBuffers(colorCount, attachments);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Driver could not allocate requested MSAA framebuffer");
    }
    if (settings().shadows != Quality::Off) {
        shadowSize =
            std::min(caps.maxTextureSize/2, std::array{0, 512, 1024, 2048, 4096}[int(settings().shadows)]);
        // Share one depth atlas/sampler with local lights to stay within the
        // OpenGL 3.3 minimum of sixteen fragment texture units.
        shadowDepth = texture(shadowSize, shadowSize*2, 0x81A6, 0x1902, GL_FLOAT);
        gl.BindTexture(GL_TEXTURE_2D, shadowDepth);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2600);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, 0x2600);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812D);
        gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812D);
        float border[] = {1, 1, 1, 1};
        gl.TexParameterfv(GL_TEXTURE_2D, 0x1004, border);
        gl.GenFramebuffers(1, &shadowFbo);
        gl.BindFramebuffer(GL_FRAMEBUFFER, shadowFbo);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, shadowDepth, 0);
        gl.DrawBuffer(0);
        gl.ReadBuffer(0);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Incomplete shadow framebuffer");
    }
    if (settings().ambientOcclusion >= Quality::Medium) {
        aoRaw = target(0x822D, 0x1903);
        aoA = target(0x822D, 0x1903);
        aoB = target(0x822D, 0x1903);
    }
    lit = target();
    if (settings().depthOfField != Quality::Off)
        dof = target();
    display = target(settings().antiAliasing==AntiAliasing::TAA?GL_RGBA16F:GL_RGBA8);
    gl.GenFramebuffers(1, &transparentFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, transparentFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, lit.texture, 0);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, sceneDepth, 0);
    gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("transparent framebuffer incomplete");
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + 1, GL_TEXTURE_2D, sceneSurface, 0);
    if (!compactScene && settings().orderIndependentTransparency && caps.perAttachmentBlend) {
        oitAccum = texture(w, h, GL_RGBA16F, GL_RGBA, GL_FLOAT);
        oitReveal = texture(w, h, 0x822D, 0x1903, GL_FLOAT);
        gl.GenFramebuffers(1, &oitFbo);
        gl.BindFramebuffer(GL_FRAMEBUFFER, oitFbo);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, oitAccum, 0);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + 1, GL_TEXTURE_2D, oitReveal, 0);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, sceneDepth, 0);
        const unsigned oitOutputs[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1};
        gl.DrawBuffers(2, oitOutputs);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("order-independent transparency framebuffer incomplete");
    }
    particleDepth = texture(w, h, 0x81A6, 0x1902, GL_FLOAT);
    gl.GenFramebuffers(1, &particleDepthFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, particleDepthFbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, particleDepth, 0);
    gl.DrawBuffer(0);
    gl.ReadBuffer(0);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("particle depth framebuffer incomplete");
    allocateAdvanced();
    allocateLightingHistory();
    allocateDenoise();
    allocateSubsurface();
    allocateRtShadows();
    allocateRefraction();
    allocateVisibility();
    allocateWorldGi();
    allocatePagedShadows();
    allocateUpscale();
    if (settings().antiAliasing == AntiAliasing::SMAA) {
        edges = target(GL_RGBA8);
        weights = target(GL_RGBA8);
    }
    gl.BindFramebuffer(GL_FRAMEBUFFER, outputFramebuffer());
}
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
    // Only the vertex and shadow stages read this buffer.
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
    scalar(p, "fogDensity", environment.aerial.extinctionPerMetre>0?0.f:environment.fogDensity);
    integer(p, "shadowQuality", int(settings().shadows));
    scalar(p, "windTime", environment.atmosphere.time);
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
    sampler(p,"contactDepth",contactDepthValid&&!probeCapture?particleDepth:0,15);
    matrix(p,"contactVP",vp);matrix(p,"contactInvVP",invVp);
    integer(p,"contactShadows",contactDepthValid&&!probeCapture&&settings().shadows!=Quality::Off);
    integer(p,"directSamples",!probeCapture&&settings().stochasticLighting?settings().directLightSamples:0);
    const bool reservoirs=restirActive();
    integer(p,"restir",reservoirs);
    integer(p,"restirValid",reservoirs&&historyValid);
    integer(p,"restirHistoryLimit",20);
    integer(p,"restirFrame",int(frameIndex&0x7fffffffu));
    // Unit 18 holds the ray-traced sun mask; settings resolution guarantees the unit exists when it is active.
    const bool rayShadows=rtShadowsActive();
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
    integer(p,"stochasticFrame",settings().antiAliasing==AntiAliasing::TAA?int(frameIndex%1024):0);
    if (caps.gpuVirtualTexturing && p==virtualSceneProgram)
        integer(p,"vtFeedbackPhase",vt.recording<0 || probeCapture?0:1+int((frameIndex/3u*37u)%64u));
    bindAdvanced(p);bindProbe(p);
}
void Renderer::Impl::material(unsigned p, const Material &m) {
    integer(p, "waterMotion", int(m.waterMotion));
    scalar(p, "waveStrength", m.waveStrength);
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
    integer(p,"surfaceKind",int(m.surface));integer(p,"surfaceSeed",int(m.surfaceSeed));integer(p,"surfaceWorld",m.surfaceWorld);integer(p,"surfaceUV",m.surfaceUV);
    const bool procedural=m.surface!=SurfaceKind::Textured;
    scalar(p,"grazingOpacity",m.grazingOpacity);
    scalar(p,"glassIOR",m.glassIOR);
    scalar(p,"glassReflectance",m.glassReflectance);
    scalar(p,"glassThickness",m.glassThickness);
    integer(p,"refraction",refractionActive() && refractsGlass(m));
    scalar(p,"diffuseWrap",m.diffuseWrap);
    if(p==minimalProgram){scalar(p,"normalScale",m.normalScale);scalar(p,"windStrength",m.windStrength);scalar(p,"alphaCutoff",m.alphaCutoff);integer(p,"alphaMode",int(m.alphaMode));integer(p,"doubleSided",m.doubleSided);integer(p,"textureProjection",int(m.projection));scalar(p,"textureScale",m.textureScale);scalar(p,"roughness",std::clamp(m.roughness*(procedural?1:constantOrm.y),.06f,1.f));scalar(p,"metallic",std::clamp(m.metallic*(procedural?1:constantOrm.z),0.f,1.f));vector(p,"emissive",{m.emissive.r,m.emissive.g,m.emissive.b});auto a=textures.find(m.albedoTexture.value),e=textures.find(m.emissiveTexture.value);integer(p,"textured",!procedural&&a!=textures.end());integer(p,"hasEmissive",e!=textures.end());sampler(p,"albedoMap",a==textures.end()?0:a->second.object,0);sampler(p,"emissiveMap",e==textures.end()?0:e->second.object,1);return;}
    scalar(p,"wetness",m.wetness);scalar(p,"dust",m.dust);scalar(p,"sheen",m.sheen);scalar(p,"anisotropy",m.anisotropy);
    const bool scattering=settings().subsurfaceScattering!=Quality::Off && !customMaterialShader;
    scalar(p,"subsurface",scattering?m.subsurface:0.f);
    scalar(p,"subsurfaceRadius",m.subsurfaceRadius);
    vector(p,"subsurfaceColor",{m.subsurfaceColor.r,m.subsurfaceColor.g,m.subsurfaceColor.b});
    const bool lowest=settings().textureQuality==TextureQuality::Lowest;
    scalar(p,"detailCellsPerMetre",lowest?0.f:m.detail.cellsPerMetre);
    vector(p,"detailStrength",{m.detail.color,m.detail.relief,m.detail.roughness});
    scalar(p,"wetnessVariation",m.wetnessVariation);
    scalar(p,"indirectSpecular",m.indirectSpecular);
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
bool Renderer::Impl::visible(const GpuMesh &m, const Transform &t, const Mat4 &matrix,
                             const Mat4 *overrideModel) const {
    Mat4 x = overrideModel ? *overrideModel : model(t);
    V3 p = transformPoint(x, m.center);
    float bound = 0;
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++)
            bound += x.m[c * 4 + r] * x.m[c * 4 + r];
    float radius = m.radius * std::sqrt(bound);
    if (distance(p, camera.position) > settings().viewDistance + radius)
        return false;
    for (int row = 0; row < 3; row++)
        for (float sign : {-1.f, 1.f}) {
            V3 n{matrix.m[3] + sign * matrix.m[row], matrix.m[7] + sign * matrix.m[4 + row],
                 matrix.m[11] + sign * matrix.m[8 + row]};
            float d = matrix.m[15] + sign * matrix.m[12 + row];
            if (dot(n, p) + d < -radius * length(n))
                return false;
        }
    return true;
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
void Renderer::Impl::mesh(const GpuMesh &m, std::span<const GpuInstance> batch, bool patches) {
    if (batch.empty())
        return;
    if(!patches&&!m.lods.empty()){
        std::array<std::vector<GpuInstance>,4> groups;
        for(auto &instance:batch){
            const unsigned selected=lodLevel(m,instance);
            groups[selected].push_back(instance);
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
    preparedInstances.clear();
    if (!caps.instanceStreaming || prepared.size()<64 || gpuDrivenActive()) return;
    preparedInstances.resize(prepared.size());
    for (size_t i=0;i<prepared.size();++i)
        if (prepared[i].source) preparedInstances[i]=prepared[i].instance;
    instanceCapacity=std::max({std::size_t{8192},instanceCapacity,prepared.size()*2+4096});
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
    gl.BindVertexArray(m.vao);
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
void Renderer::Impl::prepareCommands() {
    // Keep constructed storage across frames instead of initializing every instance twice.
    opaqueOrder.clear();
    transparentOrder.clear();
    const auto started = std::chrono::steady_clock::now();
    prepared.resize(commands.size());
    auto bits = [](float f) {
        unsigned u;
        std::memcpy(&u, &f, 4);
        return u;
    };
    auto key = [&](const Draw &c) {
        auto &a = c.material;
        return BatchKey{a.virtualTexture.value!=0, c.mesh.value,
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
                        unsigned(a.receiveShadow),
                        unsigned(a.alphaMode),
                        bits(a.alphaCutoff),
                        bits(a.normalScale),
                        unsigned(a.doubleSided),
                        unsigned(a.temporalReactive),
                        unsigned(a.projection),
                        bits(a.textureScale),
                        bits(a.macroVariation),
                        bits(a.clearcoat),
                        bits(a.clearcoatRoughness),
                        bits(a.windStrength),
                        bits(a.occlusionStrength),unsigned(a.surface),a.surfaceSeed,unsigned(a.surfaceWorld),bits(a.wetness),bits(a.dust),bits(a.sheen),bits(a.anisotropy),unsigned(a.surfaceUV),
                        bits(a.detail.cellsPerMetre),bits(a.detail.color),bits(a.detail.relief),bits(a.detail.roughness),
                        bits(a.wetnessVariation),bits(a.grazingOpacity),bits(a.glassIOR),bits(a.glassReflectance),bits(a.glassThickness),
                        unsigned(a.waterMotion),bits(a.waveStrength),bits(a.indirectSpecular),bits(a.diffuseWrap),
                        bits(a.subsurface),bits(a.subsurfaceRadius),bits(a.subsurfaceColor.r),bits(a.subsurfaceColor.g),bits(a.subsurfaceColor.b)};
    };
    const auto &meshLookup = std::as_const(meshes);
    const auto &motionLookup = std::as_const(previousModels);
    auto prepare = [&](size_t lo, size_t hi) {
      for (size_t index = lo; index < hi; ++index) {
        const auto &c = commands[index];
        prepared[index].source = nullptr;
        auto mesh = meshLookup.find(c.mesh.value);
        if (mesh == meshLookup.end())
            continue;
        Mat4 x = c.modelMatrix ? *c.modelMatrix : model(c.transform);
        auto old = compactScene?motionLookup.end():motionLookup.find(c.objectId);
        const auto &geometry=mesh->second;
        const bool hasHistory=historyValid && c.objectId && old!=motionLookup.end();
        const auto extent=geometry.halfExtent;
        const unsigned mark=c.surfaceDamage.marks.value;
        const DamageRange damage=mark?surfaceDamageRanges[mark-1]:DamageRange{};
        // The vertex shader applies wind in world X/Z, after the affine model transform.
        const float sway=std::abs(c.material.windStrength)*geometry.maxAbsV*geometry.maxAbsV;
        const auto support=[&](int row) {
            return std::abs(x.m[row])*(extent.x+damage.padding)+std::abs(x.m[row+4])*(extent.y+damage.padding)+
                   std::abs(x.m[row+8])*(extent.z+damage.padding)+c.tireContact.compression+.003f;
        };
        const float waves=c.material.waveStrength*(c.material.waterMotion==WaterMotion::Swell?.127f:
            c.material.waterMotion==WaterMotion::Ripple?.0037f:0.f);
        const DrawBounds bounds{transformPoint(x,geometry.center),{support(0)+sway,support(1)+waves,support(2)+sway}};
        GpuInstance instance{x,hasHistory?old->second.model:x,c.material.albedo,c.tireContact,
                             hasHistory?old->second.tireCompression:c.tireContact.compression};
        if (mark) {
            // Negative values mark a buffer range. Positive values are tire radii.
            instance.normal[3]=-float(damage.first+1u);
            instance.normal[7]=c.surfaceDamage.brittle?1.f:0.f;
            instance.normal[11]=0.f;
        }
        prepared[index] =
            {&c, &mesh->second,
             instance,
             key(c), bounds, bounds.distanceSquared(camera.position),
             dot(bounds.center-camera.position,camera.direction),damage.stamp};
      }
    };
    stats.preparationWorkers = jobs.parallelFor(commands.size(), 2048, prepare);
    for (size_t index = 0; index < prepared.size(); ++index) {
        if (!prepared[index].source) continue;
        const auto &c = *prepared[index].source;
        bool blend = c.material.alphaMode == AlphaMode::Blend || c.material.alphaMode == AlphaMode::Additive;
        (blend ? transparentOrder : opaqueOrder).push_back(index);
    }
    std::stable_sort(opaqueOrder.begin(), opaqueOrder.end(),
                     [&](size_t a, size_t b) { return prepared[a].key < prepared[b].key; });
    std::stable_sort(transparentOrder.begin(), transparentOrder.end(), [&](size_t a, size_t b) {
        return prepared[a].sortDepth > prepared[b].sortDepth;
    });
    if (gpuDrivenActive())
        prepareGpuDriven();
    else {
        gpuBatches.clear();
        meshletBatches.clear();
        cpuOpaqueOrder.clear();
    }
    stats.preparationMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
}
void Renderer::Impl::drawCommands(unsigned p, const Mat4 &matrix, bool shadow, bool transparent,
                                  bool depthOnly) {
    common(p, matrix);
    if (transparent) {
        integer(p,"deferIndirect",0);
        integer(p,"hybridReflection",0);
        integer(p,"restir",0);
        integer(p,"rtShadows",0);
    }
    std::array<std::array<float, 4>, 6> planes = frustumPlanes(matrix);
    const PreparedDraw *first = nullptr;
    instanceScratch.clear();
    // After the depth prepass, opaque surfaces only shade the visible fragment; masked ones still resolve alpha.
    const bool lateDepth = depthPrepassed && p == sceneProgram && !transparent;
    const bool useVirtual=!vt.sources.empty() && !transparent && !shadow && !depthOnly &&
        !customMaterialShader && p==sceneProgram && textureEdgeLimit(settings().textureQuality)>64;
    unsigned active=p;
    // Alternate programs for virtual and bindless materials initialise their shared uniforms once per pass.
    std::array<bool, 2> alternateReady{};
    // Eligible opaque batches are culled and compacted by a compute shader; the rest keep the CPU path.
    const bool gpuPass = !transparent && gpuDrivenActive() && (!gpuBatches.empty() || !meshletBatches.empty());
    const bool bindlessPass = p == sceneProgram && bindlessActive() && !shadow && !depthOnly;
    const bool refractionPass = transparent && p == surfaceProgram() && refractionActive();
    auto flush = [&](int command = -1, const MeshletBatch *meshlet = nullptr) {
        if (!first)
            return;
        if (refractionPass && refractsGlass(first->source->material)) {
            // Each glass batch sees the scene as drawn so far, including panes behind it.
            snapshotRefraction();
            gl.UseProgram(active);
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
        if (shader==p && bindlessPass && bindlessEligible(surface)) {
            shader=bindlessSceneProgram;
            if (countDraws) ++stats.bindlessBatches;
        }
        if (shader!=active) {
            active=shader;
            const int slot=shader==virtualSceneProgram?0:shader==bindlessSceneProgram?1:-1;
            if (slot>=0 && !alternateReady[slot]) {
                common(shader,matrix);
                alternateReady[slot]=true;
            } else gl.UseProgram(shader);
        }
        material(shader,surface);
        if (transparent && p == surfaceProgram())
            gl.BlendFunc(GL_SRC_ALPHA, first->source->material.alphaMode == AlphaMode::Additive
                                           ? GL_ONE
                                           : GL_ONE_MINUS_SRC_ALPHA);
        if (meshlet) {
            drawMeshlets(*meshlet, planes, shadow, active);
            return;
        }
        if (command >= 0) {
            gl.BindVertexArray(first->mesh->vao);
            gl.DrawElementsIndirect(GL_TRIANGLES, 0x1405,
                                    reinterpret_cast<const void *>(std::uintptr_t(command) * 5 * sizeof(unsigned)));
            if (countDraws)
                ++stats.drawCalls;
            ++stats.indirectDraws;
            return;
        }
        if (instanceScratch.size()==1 && first->mesh->lods.empty() && !preparedInstances.empty() &&
            preparedInstanceSerial==instanceSerial)
            drawInstances(*first->mesh,instanceScratch,false,unsigned(first-prepared.data()));
        else
            mesh(*first->mesh,instanceScratch);
        instanceScratch.clear();
    };
    for (auto index : transparent ? transparentOrder : gpuPass ? cpuOpaqueOrder : opaqueOrder) {
        const auto &draw = prepared[index];
        if (!(alphaFilter & (1u << unsigned(draw.source->material.alphaMode))))
            continue;
        if (glassFilter && (glassFilter == 1) != (refractsGlass(draw.source->material) && refractionActive()))
            continue;
        if (probeCapture && !draw.source->captureInReflections)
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
        const float range = settings().viewDistance;
        if (draw.distanceSquared > range * range)
            continue;
        if (outsideFrustum(draw.bounds, planes))
            continue;
        // Opaque depth draws can merge when their geometry and displacement match.
        bool same=false;
        if (first && first->mesh==draw.mesh) {
            const auto& a=first->source->material;
            const auto& b=draw.source->material;
            same=first->key==draw.key || ((depthOnly || shadow) && a.windStrength==b.windStrength &&
                a.waterMotion==b.waterMotion && a.waveStrength==b.waveStrength &&
                a.alphaMode==AlphaMode::Opaque && b.alphaMode==AlphaMode::Opaque);
        }
        if (first && !same) {
            flush();
            first = nullptr;
        }
        if (!first)
            first = &draw;
        instanceScratch.push_back(draw.instance);
    }
    flush();
    if (gpuPass) {
        // CPU fallback draws can orphan the shared instance buffer. Populate the GPU slice after those draws.
        cullOnGpu(planes, shadow, depthOnly, active);
        for (size_t b = 0; b < gpuBatches.size(); ++b) {
            first = gpuBatches[b].sample;
            flush(int(b));
        }
        for (const auto &batch : meshletBatches) {
            if (probeCapture && !(batch.flags&4u)) continue;
            if (shadow && (!(batch.flags&1u) || (localShadowDrawLight && !(batch.flags&2u)) ||
                (batch.shadowLight && batch.shadowLight!=localShadowDrawLight))) continue;
            first = batch.sample;
            flush(-1, &batch);
        }
        first = nullptr;
    }
    if (lateDepth) {
        gl.DepthFunc(0x0201);
        gl.DepthMask(1);
    }
}
void Renderer::Impl::projectionTerms(unsigned p, bool xy) {
    // Perspective depth reconstruction needs only these projection entries, not a full inverse matrix multiply.
    if (xy)
        gl.Uniform4f(uniform(p, "projectionXY"), projection.m[0], projection.m[5], projection.m[8],
                     projection.m[9]);
    gl.Uniform2f(uniform(p, "depthTerms"), projection.m[10], projection.m[14]);
}
void Renderer::Impl::fullscreen(unsigned p, unsigned fbo,int targetWidth,int targetHeight) {
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl.Viewport(0, 0, targetWidth?targetWidth:width, targetHeight?targetHeight:height);
    gl.UseProgram(p);
    gl.BindVertexArray(fullscreenVao);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    stats.drawCalls++;
    stats.postPasses++;
}
unsigned Renderer::Impl::antialias(unsigned source) {
    if (settings().antiAliasing == AntiAliasing::TAA) {
        temporalResolve(source);
        return source;
    }
    const bool spatial = spatialUpscaling();

    auto metrics = [&](unsigned p) {
        gl.UseProgram(p);
        gl.Uniform4f(uniform(p, "rtMetrics"), 1.f / width, 1.f / height, width, height);
    };
    if (settings().antiAliasing == AntiAliasing::SMAA) {
        gl.ClearColor(0, 0, 0, 0);
        gl.BindFramebuffer(GL_FRAMEBUFFER, edges.fbo);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        metrics(smaaEdgeProgram);
        sampler(smaaEdgeProgram, "source", source, 0);
        fullscreen(smaaEdgeProgram, edges.fbo);
        gl.BindFramebuffer(GL_FRAMEBUFFER, weights.fbo);
        gl.Clear(GL_COLOR_BUFFER_BIT);
        metrics(smaaWeightProgram);
        sampler(smaaWeightProgram, "edgesTex", edges.texture, 0);
        sampler(smaaWeightProgram, "areaTex", smaaArea, 1);
        sampler(smaaWeightProgram, "searchTex", smaaSearch, 2);
        fullscreen(smaaWeightProgram, weights.fbo);
        metrics(smaaBlendProgram);
        sampler(smaaBlendProgram, "source", source, 0);
        sampler(smaaBlendProgram, "blendTex", weights.texture, 1);
        gl.BindFramebuffer(GL_FRAMEBUFFER, spatial ? upscaleSource.fbo : outputFramebuffer());
        gl.Viewport(0, 0, spatial ? width : outputWidth, spatial ? height : outputHeight);
        gl.UseProgram(smaaBlendProgram);
        gl.BindVertexArray(fullscreenVao);
        gl.DrawArrays(GL_TRIANGLES, 0, 3);
        stats.drawCalls++;
        stats.postPasses++;
        if (spatial)
            spatialUpscale(upscaleSource.texture);
        return source;
    }
    unsigned p = settings().antiAliasing == AntiAliasing::FXAA ? fxaaProgram : upscaleProgram;
    if (spatial && p == upscaleProgram) {
        spatialUpscale(source);
        return source;
    }
    // Spatial upscaling filters at render resolution first so edge detection sees the unscaled image.
    const int targetWidth = spatial ? width : outputWidth, targetHeight = spatial ? height : outputHeight;
    gl.UseProgram(p);
    sampler(p, "source", source, 0);
    gl.Uniform2f(uniform(p, "pixel"), 1.f / width, 1.f / height);
    scalar(p, "sharpening", settings().sharpening);
    integer(p, "sameSize", width == targetWidth && height == targetHeight);
    gl.BindFramebuffer(GL_FRAMEBUFFER, spatial ? upscaleSource.fbo : outputFramebuffer());
    gl.Viewport(0, 0, targetWidth, targetHeight);
    gl.UseProgram(p);
    gl.BindVertexArray(fullscreenVao);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
    stats.drawCalls++;
    stats.postPasses++;
    if (spatial)
        spatialUpscale(upscaleSource.texture);
    return source;
}
void Renderer::Impl::uploadLensFlares(unsigned program) {
    constexpr unsigned maxFlares = 6;
    struct Candidate {
        std::array<float,4> sample, appearance;
    };
    std::array<Candidate,maxFlares> chosen{};
    unsigned count=0;
    const auto smooth=[](float x) {
        const float t=std::clamp(x,0.f,1.f);
        return t*t*(3.f-2.f*t);
    };
    const float aspect=float(outputWidth)/outputHeight;
    for (const auto& light:lights) {
        if (light.type!=LightType::Spot || light.lensFlare<=0.f || light.intensity<=0.f) continue;
        const V3 toEye=camera.position-light.position;
        const float range=length(toEye);
        const float viewDepth=-transformPoint(view,light.position).z;
        if (range<.20f || range>=light.radius || viewDepth<=camera.nearPlane*1.1f) continue;
        const V3 direction=toEye/range;
        const float edge=std::cos(light.outerCone), core=std::cos(light.innerCone);
        const float cone=smooth((dot(normalized(light.direction),direction)-edge)/std::max(.0001f,core-edge));
        if (cone<=0.f) continue;
        const auto clip=transformPoint(vp,light.position);
        const float u=clip.x*.5f+.5f-jitter[0], v=clip.y*.5f+.5f-jitter[1];
        const float screen=smooth(std::min({u,v,1.f-u,1.f-v})/.055f);
        const float distanceFade=smooth((light.radius-range)/(light.radius*.32f));
        const float strength=light.lensFlare*cone*screen*distanceFade/(1.f+.012f*range*range);
        if (strength<.001f || clip.z < -1.f || clip.z>=1.f) continue;
        const float radius=std::clamp(projection.m[5]*light.sourceRadiusMetres/(2.f*viewDepth),.003f,.040f);
        // Keep the occlusion sample in the jittered depth space and the flare
        // origin in display space. Bias by the physical emitter radius.
        const V3 closer=light.position+direction*std::clamp(light.sourceRadiusMetres*.60f,.015f,.075f);
        const float depth=transformPoint(vp,closer).z*.5f+.5f;
        const Candidate c{{u,v,depth,radius},{light.color.r,light.color.g,light.color.b,strength}};
        auto it=chosen.begin();
        while (it!=chosen.begin()+count && it->appearance[3]>=strength) ++it;
        if (it==chosen.end()) continue;
        if (count<maxFlares) ++count;
        std::move_backward(it,chosen.begin()+count-1,chosen.begin()+count);
        *it=c;
    }
    integer(program,"lensFlareCount",int(count));
    stats.lensFlareSources=count;
    if (!count) return;
    std::array<float,maxFlares*4> samples{},appearance{};
    for (unsigned i=0;i<count;++i) {
        std::copy(chosen[i].sample.begin(),chosen[i].sample.end(),samples.begin()+4*i);
        std::copy(chosen[i].appearance.begin(),chosen[i].appearance.end(),appearance.begin()+4*i);
    }
    gl.Uniform4fv(uniform(program,"flareSamples[0]"),count,samples.data());
    gl.Uniform4fv(uniform(program,"flareColor[0]"),count,appearance.data());
    gl.Uniform2f(uniform(program,"flareJitter"),jitter[0],jitter[1]);
    scalar(program,"flareAspect",aspect);
}

void Renderer::Impl::pipeline() {
    auto cpuStart = std::chrono::steady_clock::now();
    instanceOffset = instanceCapacity;
    gpuRegionSerial = ~0u;
    allocate();
    streamVirtualTextures();
    streamResources();
    stats.renderWidth = width;
    stats.renderHeight = height;
    stats.outputWidth = outputWidth;
    stats.outputHeight = outputHeight;
    if (frameIndex && (distance(lastEye, camera.position) > 10 || dot(lastDirection, camera.direction) < .5f)) {
        historyValid = false;
        focusValid = false;directHistoryValid=false;
    }
    bool query = false;
    unsigned qi = queryIndex % 3;
    if (settings().gpuProfiling) collectProfiles();
    if (settings().gpuProfiling || settings().gpuTargetHz>0) {
        int ready = 0;
        if (queryActive[qi])
            gl.GetQueryObjectiv(gpuQueries[qi], 0x8867, &ready);
        if (ready) {
            unsigned long long ns;
            gl.GetQueryObjectui64v(gpuQueries[qi], 0x8866, &ns);
            stats.gpuMilliseconds = lastGpuMilliseconds = ns / 1000000.;
            gpuBudget.observe(stats.gpuMilliseconds,settings().gpuTargetHz);
            queryActive[qi] = false;
        }
        if (!queryActive[qi]) {
            gl.BeginQuery(0x88BF, gpuQueries[qi]);
            query = true;
        }
    }
    stats.gpuBudgetLevel=gpuBudget.level();
    view = lookAt(camera.position, camera.position + camera.direction);
    const float farDistance=camera.farPlane>0?camera.farPlane:settings().viewDistance;
    projection = perspective(camera.fovDegrees * pi / 180, float(outputWidth) / outputHeight,
                             camera.nearPlane, farDistance);
    jitter={};
    if (settings().antiAliasing == AntiAliasing::TAA) {
        auto halton = [](unsigned n, unsigned base) {
            float value = 0, factor = 1;
            for (; n; n /= base) {
                factor /= base;
                value += factor * (n % base);
            }
            return value;
        };
        jitter={(.5f-halton(frameIndex%16+1,2))/width,(.5f-halton(frameIndex%16+1,3))/height};
        // Perspective divides by -z, so these entries move the image by +jitter UV.
        projection.m[8]-=2.f*jitter[0];
        projection.m[9]-=2.f*jitter[1];
    }
    vp = projection * view;
    // vp is invariant for the rest of the frame; cache its inverse instead of recomputing per drawCommands() pass.
    invVp = inverse(vp);
    if (!historyValid) {
        previousVP = vp;
        previousView = view;
        previousJitter=jitter;
    }
    stats.lightweightRendering=compactScene;
    const int colorCount=sceneColorCount();
    stats.sceneColorAttachments=unsigned(colorCount);
    prepareCommands();
    uploadPreparedInstances();
    if (!surfaceDamageTexels.empty()) {
        gl.BindBuffer(0x8C2A,surfaceDamageBuffer);
        gl.BufferData(0x8C2A,surfaceDamageTexels.size()*sizeof(surfaceDamageTexels.front()),
            surfaceDamageTexels.data(),GL_STREAM_DRAW);
    }
    invProjection = inverse(projection);
    stats.msaaSamples = allocatedSamples;
    stats.shadowResolution = shadowSize;
    stats.textureBytes=static_cast<unsigned>(stats.virtualTextureBytes);
    for (auto &[id, t] : textures) {
        (void)id;
        const auto bytes=t.mips.empty()?std::size_t(t.uploadedWidth)*t.uploadedHeight*4*4/3:t.residentBytes;
        stats.textureBytes+=static_cast<unsigned>(std::min(bytes,
            std::size_t(std::numeric_limits<unsigned>::max()-stats.textureBytes)));
        if (t.compression) stats.compressedTextureBytes+=bytes;
    }
    if (terrainRequested)
        streamTerrain();
    gl.Disable(GL_BLEND);gl.Enable(0x0B71);gl.PolygonMode(0x0408,0x1B02);
    const bool timeShadows=shadowFbo && beginProfile(ProfilePass::Shadow);
    drawShadows();
    updateLocalShadows();
    finishProfile(ProfilePass::Shadow,timeShadows);
    const bool timeProbes=requestedProbes[0] && beginProfile(ProfilePass::Probe);
    updateProbe();
    finishProfile(ProfilePass::Probe,timeProbes);
    uploadLights();
    const bool timeGeometry=beginProfile(ProfilePass::Geometry);
    gl.Disable(GL_BLEND);gl.Enable(0x0B71);gl.DepthFunc(0x0201);gl.DepthMask(1);
    gl.PolygonMode(0x0408,settings().wireframe?0x1B01:0x1B02);
    gl.BindFramebuffer(GL_FRAMEBUFFER, msaaFbo ? msaaFbo : sceneFbo);
    gl.Viewport(0, 0, width, height);
    unsigned outputs[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1, GL_COLOR_ATTACHMENT0 + 2,
                          GL_COLOR_ATTACHMENT0 + 3,GL_COLOR_ATTACHMENT0 + 4,GL_COLOR_ATTACHMENT0 + 5,
                          GL_COLOR_ATTACHMENT0 + 6};
    gl.DrawBuffers(colorCount, outputs);
    gl.ClearColor(environment.skyColor.r * .4f, environment.skyColor.g * .4f, environment.skyColor.b * .4f,
                  1);
    gl.Clear(GL_COLOR_BUFFER_BIT | 0x100);
    if (msaaFbo)
        gl.Enable(0x809D);
    else
        gl.Disable(0x809D);
    depthPrepassed = !compactScene && !settings().wireframe && !customMaterialShader;
    if (depthPrepassed) {
        gl.DrawBuffer(0);
        countDraws = false;
        drawCommands(shadowProgram, vp, false, false, true);
        if (terrainRequested)
            drawTerrain(false, true);
        drawScatter(false,true);
        countDraws = true;
        gl.DrawBuffers(colorCount, outputs);
        // Copy the completed opaque prepass to a separate read-only texture.
        // Sampling the attached depth texture during scene drawing would be a GL feedback loop.
        gl.BindFramebuffer(0x8CA8,msaaFbo?msaaFbo:sceneFbo);gl.BindFramebuffer(0x8CA9,particleDepthFbo);
        gl.BlitFramebuffer(0,0,width,height,0,0,width,height,0x100,0x2600);
        gl.BindFramebuffer(GL_FRAMEBUFFER,msaaFbo?msaaFbo:sceneFbo);contactDepthValid=true;
    }
    if (visibilityActive()) {
        drawVisibility();
        gl.BindFramebuffer(GL_FRAMEBUFFER,msaaFbo?msaaFbo:sceneFbo);
        gl.Viewport(0, 0, width, height);
        gl.DrawBuffers(colorCount, outputs);
        gl.DepthFunc(0x0201);
        gl.DepthMask(1);
    } else
        visibilityValid = false;
    if (depthPrepassed && rtShadowsActive()) {
        traceRtShadows();
        gl.BindFramebuffer(GL_FRAMEBUFFER,msaaFbo?msaaFbo:sceneFbo);
        gl.Viewport(0, 0, width, height);
        gl.DrawBuffers(colorCount, outputs);
    }
    stats.stochasticLightSamples=settings().stochasticLighting?settings().directLightSamples:0;
    beginVirtualFeedback();
    drawCommands(surfaceProgram(), vp, false);
    endVirtualFeedback();
    if (terrainRequested)
        drawTerrain(false);
    drawScatter(false);
    drawHair();
    gl.PolygonMode(0x0408, 0x1B02);
    gl.Enable(0x0B71);
    gl.DepthFunc(0x0203);
    gl.DepthMask(0);
    gl.UseProgram(skyProgram);
    matrix(skyProgram, "invProjection", invProjection);
    matrix(skyProgram, "invView", inverse(view));
    matrix(skyProgram, "previousVP", previousVP);
    scalar(skyProgram, "farDistance", farDistance);
    matrix(skyProgram,"starOrientation",environment.stars.orientation);
    const float daylight=std::clamp((normalized(environment.sunDirection).y+.10f)/.22f,0.f,1.f);
    const float visibility=environment.atmosphere.enabled?1.f-daylight*daylight*(3.f-2.f*daylight):1.f;
    scalar(skyProgram,"starIntensity",environment.stars.enabled?std::clamp(environment.stars.intensity,0.f,20.f)*visibility:0.f);
    integer(skyProgram,"starSeed",int(environment.stars.seed&0x7fffffffu));
    integer(skyProgram,"airlessSky",environment.stars.enabled&&!environment.atmosphere.enabled);
    bindSky(skyProgram);
    integer(skyProgram, "cloudSteps", compactScene?0:effectSamples(std::array{0,8,12,20,32}[int(environment.atmosphere.clouds)],8));
    vector(skyProgram, "eye", camera.position);
    vector(skyProgram, "wind", environment.atmosphere.wind);
    scalar(skyProgram, "skyTime", environment.atmosphere.time);
    scalar(skyProgram, "cloudDensity", environment.atmosphere.cloudDensity);
    scalar(skyProgram, "cloudBase", environment.atmosphere.cloudBase);
    scalar(skyProgram, "cloudThickness", environment.atmosphere.cloudThickness);
    bind(skyProgram, "noiseVolume", noiseVolume, 1, 0x806F);
    // The sky shader writes only the first four targets; keep its undefined reservoir output out of the history.
    if (sceneReservoir) gl.ColorMaski(6, 0, 0, 0, 0);
    fullscreen(skyProgram, msaaFbo ? msaaFbo : sceneFbo);
    if (sceneReservoir) gl.ColorMaski(6, 1, 1, 1, 1);
    gl.DepthMask(1);
    gl.DepthFunc(0x0201);
    gl.PolygonMode(0x0408, 0x1B02);
    gl.Disable(0x0B71);
    gl.Disable(0x809D);
    if (msaaFbo) {
        gl.BindFramebuffer(0x8CA8, msaaFbo);
        gl.BindFramebuffer(0x8CA9, sceneFbo);
        for (int n = 0; n < colorCount; n++) {
            gl.ReadBuffer(outputs[n]);
            gl.DrawBuffer(outputs[n]);
            gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, 0x2600);
        }
        gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, 0x100, 0x2600);
    }
    if (restirActive()) {
        // This frame's reservoirs become next frame's reuse candidates.
        gl.BindFramebuffer(0x8CA8, sceneFbo);
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0 + 6);
        gl.BindFramebuffer(0x8CA9, reservoirHistory.fbo);
        gl.BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, 0x2600);
        gl.BindFramebuffer(0x8CA8, sceneFbo);
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
        stats.reservoirLighting = true;
    }
    finishProfile(ProfilePass::Geometry,timeGeometry);
    const bool timeBase=beginProfile(ProfilePass::BaseLighting);
    if (aoRaw.fbo) {
        gl.UseProgram(aoProgram);
        sampler(aoProgram, "depthMap", sceneDepth, 0);
        sampler(aoProgram, "normalMap", sceneNormal, 1);
        projectionTerms(aoProgram);
        const int aoSamples=effectSamples(std::array{0,8,16,32,48}[int(settings().ambientOcclusion)],8);
        std::array<float, 48 * 4> aoTable{};
        for (int i = 0; i < aoSamples; i++) {
            float f = (i + .5f) / aoSamples, z = .2f + .8f * f;
            aoTable[i * 4] = z;
            aoTable[i * 4 + 1] = std::sqrt(1 - z * z);
            aoTable[i * 4 + 2] = .15f + .85f * f * f;
        }
        gl.Uniform4fv(uniform(aoProgram, "sampleTable"), 48, aoTable.data());
        matrix(aoProgram, "view", view);
        integer(aoProgram, "samples", aoSamples);
        scalar(aoProgram, "radius", 1.5f);
        fullscreen(aoProgram, aoRaw.fbo);
        gl.UseProgram(aoBlurProgram);
        sampler(aoBlurProgram, "depthMap", sceneDepth, 1);
        projectionTerms(aoBlurProgram, false);
        sampler(aoBlurProgram, "source", aoRaw.texture, 0);
        gl.Uniform2f(uniform(aoBlurProgram, "direction"), 1.f / width, 0);
        fullscreen(aoBlurProgram, aoA.fbo);
        sampler(aoBlurProgram, "source", aoA.texture, 0);
        gl.Uniform2f(uniform(aoBlurProgram, "direction"), 0, 1.f / height);
        fullscreen(aoBlurProgram, aoB.fbo);
    }
    if(!compactScene&&settings().stochasticLighting&&!customMaterialShader)
        denoiseDirectLight();
    if(compactScene){gl.BindFramebuffer(0x8CA8,sceneFbo);gl.ReadBuffer(GL_COLOR_ATTACHMENT0);gl.BindFramebuffer(0x8CA9,lit.fbo);gl.DrawBuffer(GL_COLOR_ATTACHMENT0);gl.BlitFramebuffer(0,0,width,height,0,0,width,height,GL_COLOR_BUFFER_BIT,0x2600);}else{
    gl.UseProgram(lightingProgram);
    sampler(lightingProgram, "source", sceneColor, 0);
    sampler(lightingProgram, "depthMap", sceneDepth, 1);
    sampler(lightingProgram, "normalMap", sceneNormal, 2);
    sampler(lightingProgram, "surfaceMap", sceneSurface, 3);
    sampler(lightingProgram, "aoMap", aoB.texture, 4);
    sampler(lightingProgram,"directRaw",sceneDirect,7);
    sampler(lightingProgram,"directFiltered",directHistory[directIndex].texture,8);
    integer(lightingProgram,"denoiseDirect",settings().stochasticLighting&&directHistoryValid&&!customMaterialShader);
    projectionTerms(lightingProgram);
    matrix(lightingProgram, "view", view);matrix(lightingProgram,"invView",inverse(view));
    sampler(lightingProgram,"albedoMap",sceneAlbedo,6);
    bindAdvanced(lightingProgram);bindProbe(lightingProgram);
    // The world radiance volume's sampler needs a unit of its own even while unused; unit 17 is beyond the sixteen above.
    if (caps.maxFragmentTextureUnits >= 18) bind(lightingProgram, "giVolume", 0, 17, 0x806F);
    scalar(lightingProgram,"ambientIntensity",environment.ambientIntensity);
    scalar(lightingProgram,"fogDensity",environment.aerial.extinctionPerMetre>0?0.f:environment.fogDensity);
    scalar(lightingProgram,"viewDistance",settings().viewDistance);
    scalar(lightingProgram,"storm",environment.storm);
    integer(lightingProgram,"hybridReflection",settings().reflections!=Quality::Off);integer(lightingProgram,"physicalLighting",physicalLighting);integer(lightingProgram,"customLighting",customMaterialShader);
    vector(lightingProgram,"groundColor",{environment.groundColor.r,environment.groundColor.g,environment.groundColor.b});
    integer(lightingProgram,"giMode",int(settings().globalIllumination));
    const int occlusionMode=aoB.fbo?1:settings().ambientOcclusion==Quality::Low?2:0;
    integer(lightingProgram, "occlusionMode", occlusionMode);
    integer(lightingProgram, "giSamples",
            (settings().globalIllumination == GlobalIllumination::ScreenSpace||settings().globalIllumination==GlobalIllumination::Hybrid)
                ? effectSamples(std::array{0,8,12,24,32}[int(settings().illuminationQuality)],7)
                : 0);
    integer(lightingProgram, "reflectionSteps",effectSamples(std::array{0,16,32,64,96}[int(settings().reflections)],12));
    stats.worldReflectionTracing=environment.useReflectionGeometry && settings().worldRayReflections && rayGeometryNodes>0;
    integer(lightingProgram,"rayGeometryWords",stats.worldReflectionTracing?int(rayGeometryNodes):0);
    integer(lightingProgram,"worldRayVisits",effectSamples(64,34));
    bind(lightingProgram,"rayGeometry",stats.worldReflectionTracing?rayGeometryTexture:0,13,0x8C2A);
    vector(lightingProgram,"worldSun",normalized(environment.sunDirection));
    vector(lightingProgram,"worldSunColor",{environment.sunColor.r,environment.sunColor.g,environment.sunColor.b});
    scalar(lightingProgram,"worldSunIntensity",environment.sunIntensity);
    vector(lightingProgram, "skyColor",
           {environment.skyColor.r, environment.skyColor.g, environment.skyColor.b});
    integer(lightingProgram,"lightingPass",0);
    fullscreen(lightingProgram, lit.fbo);
    if (subsurfaceActive() &&
        ((terrainRequested && terrainSpec.material.subsurface>0.f) ||
         std::any_of(scatterCommands.begin(),scatterCommands.end(),[](const auto& scatter){return scatter.material.subsurface>0.f;}) ||
         std::any_of(opaqueOrder.begin(),opaqueOrder.end(),[&](size_t index){
             return prepared[index].source->material.subsurface>0.f;
         })))
        subsurfaceBlur();
    if (reflectionHistory.raw.fbo || indirectHistory.raw.fbo) {
        gl.ActiveTexture(GL_TEXTURE0);
        gl.BindTexture(GL_TEXTURE_2D,lit.texture);
        gl.GenerateMipmap(GL_TEXTURE_2D);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2703);
        integer(lightingProgram,"denoiseDirect",0);
    }
    }
    finishProfile(ProfilePass::BaseLighting,timeBase);
    const bool hasLighting=reflectionHistory.raw.fbo || indirectHistory.raw.fbo;
    if (hasLighting) resolveLighting();
    if (worldGiActive())
        updateWorldGi();
    const bool timePost=beginProfile(ProfilePass::Post);
    if (!transparentOrder.empty()) {
        gl.BindFramebuffer(GL_FRAMEBUFFER, transparentFbo);
        gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
        gl.Enable(0x0B71);
        gl.DepthMask(0);
        gl.Enable(GL_BLEND);
        stats.orderIndependentTransparency = orderIndependent();
        if (stats.orderIndependentTransparency) {
            // Blended surfaces accumulate without sorting. Additive surfaces already commute and keep the plain path.
            gl.BindFramebuffer(GL_FRAMEBUFFER, oitFbo);
            const float cleared[4]{0, 0, 0, 0}, uncovered[4]{1, 1, 1, 1};
            gl.ClearBufferfv(0x1800, 0, cleared);
            gl.ClearBufferfv(0x1800, 1, uncovered);
            gl.BlendFunci(0, GL_ONE, GL_ONE);
            gl.BlendFunci(1, 0, 0x0301);
            alphaFilter = 1u << unsigned(AlphaMode::Blend);
            // Refracting glass cannot accumulate order-independently; it is drawn sorted after the other surfaces.
            glassFilter = refractionActive() ? 2u : 0u;
            drawCommands(oitSceneProgram, vp, false, true);
            gl.BindFramebuffer(GL_FRAMEBUFFER, transparentFbo);
            gl.DrawBuffer(GL_COLOR_ATTACHMENT0);
            gl.Disable(0x0B71);
            gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            gl.UseProgram(oitCompositeProgram);
            sampler(oitCompositeProgram, "accum", oitAccum, 0);
            sampler(oitCompositeProgram, "reveal", oitReveal, 1);
            fullscreen(oitCompositeProgram, transparentFbo);
            gl.Enable(0x0B71);
            for (auto index : transparentOrder)
                stats.orderIndependentDraws += prepared[index].source->material.alphaMode == AlphaMode::Blend;
            alphaFilter = 1u << unsigned(AlphaMode::Additive);
            glassFilter = 0;
            drawCommands(surfaceProgram(), vp, false, true);
            if (refractionActive()) {
                alphaFilter = 1u << unsigned(AlphaMode::Blend);
                glassFilter = 1;
                drawCommands(surfaceProgram(), vp, false, true);
                glassFilter = 0;
            }
            alphaFilter = ~0u;
        } else
            drawCommands(surfaceProgram(), vp, false, true);
        gl.Disable(GL_BLEND);
        if (settings().antiAliasing == AntiAliasing::TAA) {
            gl.BindFramebuffer(GL_FRAMEBUFFER, sceneFbo);
            unsigned reactiveOutputs[] = {0, 0, GL_COLOR_ATTACHMENT0 + 2, 0,0,0};
            gl.DrawBuffers(6, reactiveOutputs);
            gl.ColorMask(0, 0, 0, 1);
            gl.Enable(GL_BLEND);
            gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            drawCommands(reactiveProgram, vp, false, true);
            gl.Disable(GL_BLEND);
            gl.ColorMask(1, 1, 1, 1);
        }
        gl.DepthMask(1);
        gl.Disable(0x0B71);
    }
    drawParticles();
    unsigned current = postAdvanced(lit.texture);
    if (dof.fbo) {
        const auto subject=camera.optics?camera.optics->focusDistanceMetres:std::nullopt;
        const bool autofocus=settings().autoFocus && !subject;
        if (autofocus) {
            unsigned next = 1 - focusIndex;
            gl.UseProgram(focusProgram);
            sampler(focusProgram, "depthMap", sceneDepth, 0);
            sampler(focusProgram, "previous", focus[focusIndex].texture, 1);
            projectionTerms(focusProgram, false);
            gl.Uniform2f(uniform(focusProgram, "pixel"), 1.f / width, 1.f / height);
            scalar(focusProgram, "farDistance", farDistance);
            scalar(focusProgram, "dt", std::clamp(environment.deltaSeconds, 0.f, .25f));
            scalar(focusProgram, "speed", settings().focusAdaptation);
            integer(focusProgram, "valid", focusValid);
            gl.BindFramebuffer(GL_FRAMEBUFFER, focus[next].fbo);
            gl.Viewport(0, 0, 1, 1);
            gl.BindVertexArray(fullscreenVao);
            gl.DrawArrays(GL_TRIANGLES, 0, 3);
            ++stats.drawCalls;
            ++stats.postPasses;
            focusIndex = next;
            focusValid = true;
        }
        gl.UseProgram(dofProgram);
        sampler(dofProgram, "source", current, 0);
        sampler(dofProgram, "depthMap", sceneDepth, 1);
        projectionTerms(dofProgram, false);
        sampler(dofProgram, "focusMap", focus[focusIndex].texture, 2);
        integer(dofProgram, "autoFocus", autofocus);
        scalar(dofProgram, "focusDistance", subject.value_or(settings().focusDistance));
        integer(dofProgram, "physicalLens", camera.optics.has_value());
        if (camera.optics) {
            scalar(dofProgram, "lensFocalLength", camera.optics->focalLengthMetres);
            scalar(dofProgram, "lensFNumber", camera.optics->fNumber);
            scalar(dofProgram, "lensSensorHeight", camera.optics->sensorHeightMetres);
            scalar(dofProgram, "imageHeight", height);
        }
        scalar(dofProgram, "aperture", settings().aperture);
        scalar(dofProgram,"maxBlur",settings().maximumBlur*float(height)/float(outputHeight));
        integer(dofProgram,"samples",effectSamples(std::array{0,8,16,24,32}[int(settings().depthOfField)],8));
        gl.Uniform2f(uniform(dofProgram, "pixel"), 1.f / width, 1.f / height);
        fullscreen(dofProgram, dof.fbo);
        current = dof.texture;
    }
    gl.UseProgram(tonemapProgram);
    sampler(tonemapProgram, "source", current, 0);
    sampler(tonemapProgram, "depthMap", sceneDepth, 1);
    sampler(tonemapProgram, "normalMap", sceneNormal, 2);
    sampler(tonemapProgram, "bloomMap", bloomPyramid.empty() ? 0 : bloomPyramid.front().texture, 3);
    sampler(tonemapProgram, "exposureMap", exposure[exposureIndex].texture, 4);
    sampler(tonemapProgram,"luminanceMap",luminance.texture,5);scalar(tonemapProgram,"localExposure",settings().localExposure);
    scalar(tonemapProgram, "bloomStrength", settings().bloom == Quality::Off ? 0 : settings().bloomStrength*environment.bloomScale);
    scalar(tonemapProgram, "exposureEV", settings().exposureCompensation +
        (camera.optics && camera.optics->physicalExposure ? float(std::log2(camera.optics->exposureMultiplier())) : 0));
    integer(tonemapProgram, "autoExposure", settings().autoExposure && !(camera.optics && camera.optics->physicalExposure));
    integer(tonemapProgram, "toneMapper", int(settings().toneMapper));
    scalar(tonemapProgram, "contrast", settings().contrast);
    scalar(tonemapProgram, "saturation", settings().saturation);
    scalar(tonemapProgram, "temperature", settings().temperature);
    scalar(tonemapProgram, "vignette", settings().vignette);
    scalar(tonemapProgram, "fusion", std::array{0.f, .15f, .3f, .5f, .7f}[int(settings().edgeFusion)]);
    gl.Uniform2f(uniform(tonemapProgram, "pixel"), 1.f / width, 1.f / height);
    uploadLensFlares(tonemapProgram);
    fullscreen(tonemapProgram, display.fbo);
    antialias(display.texture);
    drawLines();
    finishProfile(ProfilePass::Post,timePost);
    // The synthesised frame must exclude UI, which is drawn after the scene and warped by nothing.
    captureFrame();
    gl.BindSampler(13, 0);
    gl.BindFramebuffer(GL_FRAMEBUFFER, outputFramebuffer());
    gl.Viewport(0, 0, outputWidth, outputHeight);
    previousVP = vp;
    previousView = view;
    previousJitter=jitter;
    lastEye = camera.position;
    lastDirection = camera.direction;
    previousModels.clear();
    if(!compactScene)for (const auto &c : prepared)
        if (c.source && c.source->objectId)
            previousModels[c.source->objectId] = {c.instance.model,c.source->tireContact.compression};
    historyValid = true;
    frameIndex++;
    stats.temporalHistoryValid = settings().antiAliasing == AntiAliasing::TAA && historyValid;
    stats.cpuMilliseconds =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpuStart).count();
    if (query) {
        gl.EndQuery(0x88BF);
        queryActive[qi] = true;
    }
    queryIndex++;
}
void Renderer::Impl::drawUi() {
    if (!ui.empty()) {
        gl.Disable(0x0B71);
        gl.Enable(GL_BLEND);
        gl.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        gl.UseProgram(uiProgram);
        gl.BindVertexArray(uiVao);
        gl.BindBuffer(GL_ARRAY_BUFFER, uiVbo);
        gl.BufferData(GL_ARRAY_BUFFER, ui.size() * sizeof(UiVertex), ui.data(), GL_STREAM_DRAW);
        gl.DrawArrays(GL_TRIANGLES, 0, ui.size());
        stats.drawCalls++;
        gl.Disable(GL_BLEND);
    }
    drawImages();
}
} // namespace rf::gfx
