#include "internal.hpp"
#include "shaders.hpp"
#include "stable_light_shaders.hpp"

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeStableLighting() {
    const bool resolve=settings().reflections!=Quality::Off || settings().globalIllumination==GlobalIllumination::ScreenSpace ||
        settings().globalIllumination==GlobalIllumination::Hybrid;
    schedule(lightingGeometryProgram,resolve,shader::fullscreen,shader::geometryFragment);
    schedule(lightingResolveProgram,resolve,shader::fullscreen,shader::resolveFragment);
    schedule(lightingAddProgram,resolve,shader::fullscreen,shader::addFragment);
    for (auto& slot:passTimings)
        for (auto& stage:slot) gl.GenQueries(2,stage.query.data());
}
void Renderer::Impl::releaseStableLighting() {
    for (const auto& slot:passTimings)
        for (const auto& stage:slot) gl.DeleteQueries(2,stage.query.data());
}
void Renderer::Impl::collectProfiles() {
    auto& slot=passTimings[queryIndex%passTimings.size()];
    const std::array values{&stats.reflectionMilliseconds,&stats.indirectMilliseconds,&stats.probeMilliseconds,
        &stats.geometryMilliseconds,&stats.shadowMilliseconds,&stats.baseLightingMilliseconds,&stats.postMilliseconds,
        &stats.gpuUploadMilliseconds,&stats.volumetricMilliseconds,&stats.transparentMilliseconds};
    for (unsigned i=0;i<slot.size();++i) {
        auto& stage=slot[i];
        if (!stage.pending) continue;
        int available=0;
        gl.GetQueryObjectiv(stage.query[1],0x8867,&available);
        if (!available) continue;
        std::array<unsigned long long,2> timestamps{};
        for (unsigned n=0;n<timestamps.size();++n)
            gl.GetQueryObjectui64v(stage.query[n],0x8866,&timestamps[n]);
        if (timestamps[1]>=timestamps[0]) *values[i]=double(timestamps[1]-timestamps[0])/1000000.;
        stage.pending=false;
    }
}
bool Renderer::Impl::beginProfile(ProfilePass pass) {
    if (!settings().gpuProfiling) return false;
    auto& stage=passTimings[queryIndex%passTimings.size()][unsigned(pass)];
    if (stage.pending) return false;
    gl.QueryCounter(stage.query[0],0x8E28);
    return true;
}
void Renderer::Impl::finishProfile(ProfilePass pass,bool started) {
    if (!started) return;
    auto& stage=passTimings[queryIndex%passTimings.size()][unsigned(pass)];
    gl.QueryCounter(stage.query[1],0x8E28);
    stage.pending=true;
}

void Renderer::Impl::allocateLightingHistory() {
    if (compactScene) return;
    const int w=std::max(1,width/2),h=std::max(1,height/2);
    const auto create=[&] { return target(GL_RGBA16F,GL_RGBA,w,h); };
    const auto allocate=[&](LightingHistory& state) {
        state.raw=create();
        for (auto& buffer:state.filtered) buffer=create();
    };
    const auto gi=settings().globalIllumination;
    if (settings().reflections!=Quality::Off) allocate(reflectionHistory);
    if ((gi==GlobalIllumination::Hybrid || gi==GlobalIllumination::ScreenSpace) &&
        settings().illuminationQuality!=Quality::Off) allocate(indirectHistory);
    if (reflectionHistory.raw.fbo || indirectHistory.raw.fbo)
        for (auto& buffer:lightingGeometry) buffer=create();
}
void Renderer::Impl::releaseLightingHistory() {
    for (auto* state:{&reflectionHistory,&indirectHistory}) {
        destroy(state->raw);
        for (auto& buffer:state->filtered) destroy(buffer);
    }
    for (auto& buffer:lightingGeometry) destroy(buffer);
    lightingHistoryIndex=0;
}
void Renderer::Impl::resolveLighting() {
    if (!lightingGeometry.front().fbo) return;
    const int w=std::max(1,width/2),h=std::max(1,height/2);
    const unsigned previous=lightingHistoryIndex,next=1-previous;
    unsigned p=lightingGeometryProgram;
    gl.UseProgram(p);
    sampler(p,"normals",sceneNormal,0);
    sampler(p,"motion",sceneMotion,1);
    sampler(p,"depthMap",sceneDepth,2);
    fullscreen(p,lightingGeometry[next].fbo,w,h);
    const auto resolve=[&](LightingHistory& state,int pass,float weight,ProfilePass profile) {
        if (!state.raw.fbo) return;
        const bool timed=beginProfile(profile);
        gl.UseProgram(lightingProgram);
        integer(lightingProgram,"denoiseDirect",0);
        integer(lightingProgram,"lightingPass",pass);
        const bool feedback=pass==1 && settings().multiBounceIllumination && historyValid;
        sampler(lightingProgram,"bounceHistory",feedback?state.filtered[previous].texture:0,16);
        integer(lightingProgram,"useBounceHistory",feedback);
        if (pass==1) stats.multiBounceIllumination=feedback;
        const bool world=pass==1 && worldGiActive() && giValid;
        integer(lightingProgram,"worldGI",world);
        if (world) {
            bind(lightingProgram,"giVolume",giVolume[giCurrent],17,0x806F);
            vector(lightingProgram,"giOrigin",giOrigin);
            scalar(lightingProgram,"giVoxel",giVoxel);
            const int rays=std::clamp(effectSamples(std::array{0,8,12,24,32}[int(settings().illuminationQuality)],7)/3,2,10);
            integer(lightingProgram,"giRays",rays);
            integer(lightingProgram,"giSteps",settings().illuminationQuality>=Quality::High?16:12);
            integer(lightingProgram,"giFrame",int(lightSamplePhase));
            stats.worldIllumination=true;
        }
        // The resolve draws bind different inputs to these texture units.
        sampler(lightingProgram,"source",lit.texture,0);
        sampler(lightingProgram,"depthMap",sceneDepth,1);
        sampler(lightingProgram,"normalMap",sceneNormal,2);
        sampler(lightingProgram,"surfaceMap",sceneSurface,3);
        sampler(lightingProgram,"aoMap",aoRaw.texture,4);
        fullscreen(lightingProgram,state.raw.fbo,w,h);
        const unsigned shader=lightingResolveProgram;
        gl.UseProgram(shader);
        sampler(shader,"current",state.raw.texture,0);
        sampler(shader,"history",state.filtered[previous].texture,1);
        sampler(shader,"geometry",lightingGeometry[next].texture,2);
        sampler(shader,"prior",lightingGeometry[previous].texture,3);
        sampler(shader,"motion",sceneMotion,4);
        sampler(shader,"surface",sceneSurface,5);
        scalar(shader,"historyWeight",weight);
        integer(shader,"valid",historyValid);
        fullscreen(shader,state.filtered[next].fbo,w,h);
        finishProfile(profile,timed);
    };
    resolve(indirectHistory,1,.82f,ProfilePass::Indirect);
    resolve(reflectionHistory,2,.56f,ProfilePass::Reflection);
    p=lightingAddProgram;
    gl.UseProgram(p);
    sampler(p,"reflections",reflectionHistory.filtered[next].texture,0);
    sampler(p,"bounce",indirectHistory.filtered[next].texture,1);
    sampler(p,"geometry",lightingGeometry[next].texture,2);
    sampler(p,"normals",sceneNormal,3);
    sampler(p,"motion",sceneMotion,4);
    sampler(p,"depthMap",sceneDepth,5);
    sampler(p,"surface",sceneSurface,6);
    sampler(p,"albedo",sceneAlbedo,7);
    integer(p,"useReflection",reflectionHistory.raw.fbo!=0);
    integer(p,"useBounce",indirectHistory.raw.fbo!=0);
    integer(p,"usePlanar",planar.visible);
    sampler(p,"planarMap",planar.visible?planar.target.texture:0,8);
    if (planar.visible) {
        matrix(p,"sceneInvVP",invVp);
        matrix(p,"planarVP",planar.projection);
        vector(p,"cameraEye",camera.position);
        scalar(p,"planeHeight",planar.plane);
    }
    gl.Enable(GL_BLEND);
    gl.BlendFunc(1,1);
    fullscreen(p,lit.fbo);
    gl.Disable(GL_BLEND);
    lightingHistoryIndex=next;
}
}
