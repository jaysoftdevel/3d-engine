#include "internal.hpp"
#include <stdexcept>

namespace rf::gfx {

using namespace vl;

Jobs &Renderer::preparationJobs() { return impl->jobs; }
const Capabilities &Renderer::capabilities() const {
    return impl->caps;
}
const SettingsReport &Renderer::settings() const {
    return impl->report;
}
const Statistics &Renderer::statistics() const {
    return impl->stats;
}
SettingsReport Renderer::setSettings(GraphicsSettings s) {
    auto old = impl->report.effective;
    auto next = resolveSettings(s, impl->caps);
    impl->report = next;
    if (old.gpuTargetHz!=next.effective.gpuTargetHz) impl->gpuBudget={};
    if (old != next.effective) {
        // Uniform/texture-only edits retain all existing framebuffer storage.
        impl->buffersDirty |= old.renderScale != next.effective.renderScale ||
            old.antiAliasing != next.effective.antiAliasing ||
            old.msaaSamples != next.effective.msaaSamples || old.shadows != next.effective.shadows ||
            (old.ambientOcclusion == Quality::Off) != (next.effective.ambientOcclusion == Quality::Off) ||
            (old.ambientOcclusion >= Quality::Medium) != (next.effective.ambientOcclusion >= Quality::Medium) ||
            (old.depthOfField == Quality::Off) != (next.effective.depthOfField == Quality::Off) ||
            (old.volumetricFog == Quality::Off) != (next.effective.volumetricFog == Quality::Off) ||
            (old.motionBlur == Quality::Off) != (next.effective.motionBlur == Quality::Off) ||
            (old.reflections == Quality::Off) != (next.effective.reflections == Quality::Off) ||
            old.globalIllumination != next.effective.globalIllumination ||
            (old.illuminationQuality == Quality::Off) != (next.effective.illuminationQuality == Quality::Off) ||
            old.bloom != next.effective.bloom || old.stochasticLighting!=next.effective.stochasticLighting ||
            old.orderIndependentTransparency != next.effective.orderIndependentTransparency ||
            old.upscaler != next.effective.upscaler || old.frameInterpolation != next.effective.frameInterpolation ||
            old.denoiser != next.effective.denoiser || old.reservoirLighting != next.effective.reservoirLighting ||
            old.worldRayShadows != next.effective.worldRayShadows ||
            old.screenSpaceRefraction != next.effective.screenSpaceRefraction ||
            old.visibilityBuffer != next.effective.visibilityBuffer ||
            old.worldIllumination != next.effective.worldIllumination ||
            old.pagedShadows != next.effective.pagedShadows ||
            (old.subsurfaceScattering == Quality::Off) != (next.effective.subsurfaceScattering == Quality::Off);
        if (old.autoFocus != next.effective.autoFocus || old.depthOfField != next.effective.depthOfField)
            impl->focusValid = false;
        impl->historyValid = false;impl->directHistoryValid=false;
        if (old.textureQuality != next.effective.textureQuality ||
            old.anisotropy != next.effective.anisotropy) {
            impl->sunShadowsValid = false;
            for (auto &[id, t] : impl->textures) {
                (void)id;
                impl->upload(t);
            }
        }
    }
    return next;
}

void Renderer::begin(const Camera &camera, const Environment &environment) {
    auto &i = *impl;
    for (float f : {camera.position.x,          camera.position.y,
                    camera.position.z,          camera.direction.x,
                    camera.direction.y,         camera.direction.z,
                    environment.sunDirection.x, environment.sunDirection.y,
                    environment.sunDirection.z, environment.sunColor.r,
                    environment.sunColor.g,     environment.sunColor.b,
                    environment.skyColor.r,     environment.skyColor.g,
                    environment.skyColor.b,     environment.groundColor.r,
                    environment.groundColor.g,  environment.groundColor.b,
                    environment.sunIntensity,   environment.ambientIntensity,
                    environment.fogDensity,     environment.storm,environment.bloomScale,environment.sunAngularRadius,
                    environment.exposureBiasEV})
        if (!std::isfinite(f))
            throw std::invalid_argument("Nonfinite camera/environment state");
    if (!std::isfinite(camera.fovDegrees) || camera.fovDegrees < 10 || camera.fovDegrees > 150 ||
        !std::isfinite(camera.nearPlane) || camera.nearPlane <= 0 ||
        !std::isfinite(camera.farPlane) || camera.farPlane<0 ||
        camera.nearPlane >= (camera.farPlane>0?camera.farPlane:i.settings().viewDistance) || length(camera.direction) < .001f)
        throw std::invalid_argument("Invalid camera projection");
    auto &a = environment.atmosphere;
    const auto& grade=environment.daylightGrade;
    for (float v : {grade.strength,grade.wetness,grade.lowSun})
        if (!(v>=0.f && v<=1.f))
            throw std::invalid_argument("Daylight grade outside [0,1]");
    for (float f : {a.time, a.turbidity, a.cloudCoverage, a.cloudDensity, a.cloudBase, a.cloudThickness,
                    a.wind.x, a.wind.y, a.wind.z, environment.shadowDistance, environment.imageRotation, environment.deltaSeconds})
        if (!std::isfinite(f))
            throw std::invalid_argument("Nonfinite atmosphere");
    if (int(a.clouds) < 0 || int(a.clouds) > 4 || a.cloudCoverage < 0 || a.cloudCoverage > 1 ||
        a.cloudDensity < 0 || a.cloudDensity > 10 || a.cloudThickness < 1 || a.cloudBase < 1 ||
        environment.shadowDistance < 0 || environment.bloomScale<0 || environment.bloomScale>4 ||
        environment.sunAngularRadius<0 || environment.sunAngularRadius>.2f || std::abs(environment.exposureBiasEV)>10.f)
        throw std::invalid_argument("Invalid atmosphere/shadow range");
    if (camera.optics) camera.optics->validate();
    if (environment.reflectionPlaneHeight && !std::isfinite(*environment.reflectionPlaneHeight))
        throw std::invalid_argument("Nonfinite planar reflection height");
    const auto& speed=environment.speedEffects;
    if (!(speed.radialBlur>=0.f && speed.radialBlur<=1.f &&
          speed.peripheralStreaks>=0.f && speed.peripheralStreaks<=1.f &&
          speed.stretch>=-1.f && speed.stretch<=1.f && std::isfinite(speed.phase) &&
          speed.vignette>=0.f && speed.vignette<=1.f &&
          speed.subject[0]>=0.f && speed.subject[0]<=1.f && speed.subject[1]>=0.f && speed.subject[1]<=1.f &&
          speed.subject[2]>=0.f && speed.subject[2]<=1.f && speed.subject[3]>=0.f && speed.subject[3]<=1.f))
        throw std::invalid_argument("Invalid speed effects");
    for (float weight:{environment.imageLightingWeight,environment.imageBackgroundWeight})
        if (!std::isfinite(weight) || weight<0 || weight>1)
            throw std::invalid_argument("Invalid HDR environment weight");
    const auto& aerial=environment.aerial;
    for (float v:{aerial.extinctionPerMetre,aerial.referenceHeightMetres,aerial.scaleHeightMetres,
                   aerial.albedo.r,aerial.albedo.g,aerial.albedo.b,aerial.skyInfluence})
        if (!std::isfinite(v)) throw std::invalid_argument("Nonfinite aerial perspective");
    if (aerial.extinctionPerMetre<0 || aerial.extinctionPerMetre>.25f ||
        aerial.scaleHeightMetres<1 || aerial.albedo.r<0 || aerial.albedo.g<0 || aerial.albedo.b<0 ||
        aerial.albedo.r>1 || aerial.albedo.g>1 || aerial.albedo.b>1 ||
        aerial.skyInfluence<0.f || aerial.skyInfluence>1.f)
        throw std::invalid_argument("Invalid aerial perspective");
    if (environment.sunIlluminanceLux && (!std::isfinite(*environment.sunIlluminanceLux) || *environment.sunIlluminanceLux < 0))
        throw std::invalid_argument("Invalid sun illuminance");
    i.camera = camera;
    if (camera.optics) i.camera.fovDegrees = camera.optics->verticalFovDegrees();
    i.camera.direction = normalized(camera.direction);
    i.environment = environment;
    if (environment.sunIlluminanceLux) {
        float y=.2126f*environment.sunColor.r+.7152f*environment.sunColor.g+.0722f*environment.sunColor.b;
        if (y<=0 && *environment.sunIlluminanceLux>0) throw std::invalid_argument("Illuminant must have positive luminance");
        if (y>0) {i.environment.sunColor.r/=y;i.environment.sunColor.g/=y;i.environment.sunColor.b/=y;}
        i.environment.sunIntensity = *environment.sunIlluminanceLux;
    }
    i.commands.clear();
    i.surfaceDamageTexels.clear();
    i.surfaceDamageRanges.clear();
    i.tireDecalOffset=-1;
    i.lineCommands.clear();
    i.requestedProbes={};i.activeProbes={};i.fogVolumes.clear();i.contactDepthValid=false;i.scatterCommands.clear();
    for (const auto id:i.textureRequests)
        if (auto it=i.textures.find(id);it!=i.textures.end()) it->second.demand.queuedFrame=0;
    i.textureRequests.clear();
    for (const auto id:i.meshRequests)
        if (auto it=i.stagedMeshes.find(id);it!=i.stagedMeshes.end()) it->second.requested=false;
    i.meshRequests.clear();
    i.lights.clear();
    i.physicalLighting = environment.sunIlluminanceLux.has_value() || (camera.optics && camera.optics->physicalExposure);
    i.particleCommands.clear();
    i.hairCommands.clear();
    i.uiImages.clear();
    i.ui.clear();
    i.uiBackground.reset();
    i.terrainRequested = false;
    i.rendered = false;
    i.stats = {};
    if (i.settings().gpuProfiling || i.settings().gpuTargetHz>0) {
        i.stats.gpuMilliseconds=i.lastGpuMilliseconds;
        i.stats.gpuTimingFrameId=i.lastGpuTimingFrameId;
    }
    i.stats.terrainWorkers = i.jobs.count();
}
void Renderer::beginUi(Color background) {
    for(float value:{background.r,background.g,background.b,background.a})
        if(!std::isfinite(value))throw std::invalid_argument("Nonfinite UI background");
    begin({{}, {0,0,1},60.f,.08f,std::nullopt});
    impl->uiBackground=background;
    resetHistory(false);
}

void Renderer::render() {
    auto &i=*impl;
    if (i.rendered) return;
    i.presentedUiVertices=i.presentedUiImages=0;
    if (i.uiBackground) {
        const auto [width,height]=i.context.dimensions();
        const int limit=std::min(i.caps.maxTextureSize,8192);
        const int w=std::clamp(width,1,limit),h=std::clamp(height,1,limit);
        i.buffersDirty|=i.outputWidth!=w || i.outputHeight!=h;
        i.outputWidth=i.stats.outputWidth=w;
        i.outputHeight=i.stats.outputHeight=h;
        i.stats.gpuMilliseconds=0;
        i.stats.gpuTimingFrameId=0;
        const auto color=*i.uiBackground;
        i.gl.BindFramebuffer(GL_FRAMEBUFFER,i.outputFramebuffer());
        i.gl.Viewport(0,0,w,h);
        i.gl.Disable(0x0C11); // Scissor test
        i.gl.ColorMask(1,1,1,1);
        i.gl.ClearColor(color.r,color.g,color.b,color.a);
        i.gl.Clear(GL_COLOR_BUFFER_BIT);
    } else i.pipeline();
    i.rendered=true;
}
void Renderer::waitForGpu() { impl->gl.Finish(); }
void Renderer::end() {
    if(impl->observer&&impl->observer->recordOnly)return;
    render();
    impl->drawUi();
}

} // namespace rf::gfx
