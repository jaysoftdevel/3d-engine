#include "../internal.hpp"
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
    reservoirLights.clear();
    previousReservoirLightCount=0;
    for (auto *t : {&aoRaw, &aoA, &aoB, &lit, &dof, &display, &edges, &weights, &fogTarget, &fogScattering, &aerialTarget,
                    &motionTarget, &speedEffectsTarget})
        destroy(*t);
    for (auto &t : directHistory)destroy(t);directHistoryValid=false;
    releaseLightingHistory();
    destroy(planar.target);
    if (planar.depth) gl.DeleteRenderbuffers(1,&planar.depth);
    planar={};
    for (auto &t : temporal)
        destroy(t);
    for (auto &t : focus)
        destroy(t);
    focusValid = false;
    for (auto &t : exposure)
        destroy(t);
    exposureValid=false;
    destroy(luminance);
    for (auto &t : bloomPyramid)
        destroy(t);
    for (auto &t : bloomScratch)
        destroy(t);
    bloomPyramid.clear();
    bloomScratch.clear();
    for (auto *tex :
         {&sceneColor, &sceneNormal, &sceneSurface, &sceneAlbedo, &sceneDirect, &sceneDepth, &shadowDepth, &sceneMotion, &contactDepth,
          &oitAccum, &oitReveal, &sceneReservoir})
        if (*tex) {
            gl.DeleteTextures(1, tex);
            *tex = 0;
        }
    for (auto *fbo : {&sceneFbo, &msaaFbo, &shadowFbo, &transparentFbo, &contactDepthFbo, &particleColorFbo, &oitFbo})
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
    const float scale=std::min(settings().renderScale,float(caps.maxTextureSize)/float(std::max(w,h)));
    w=std::clamp(int(std::lround(float(w)*scale)),1,caps.maxTextureSize);
    h=std::clamp(int(std::lround(float(h)*scale)),1,caps.maxTextureSize);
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
        // OpenGL core minimum of sixteen fragment texture units.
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
        const int halfWidth=std::max(1,w/2),halfHeight=std::max(1,h/2);
        aoRaw = target(0x822D,0x1903,halfWidth,halfHeight);
        aoA = target(0x822D,0x1903,halfWidth,halfHeight);
        aoB = target(0x822D,0x1903,halfWidth,halfHeight);
    }
    if (!compactScene) lit = target();
    const bool temporalAA=settings().antiAliasing==AntiAliasing::TAA;
    const auto [postWidth,postHeight]=postDimensions();
    if (settings().depthOfField != Quality::Off)
        dof = target(GL_RGBA16F,GL_RGBA,postWidth,postHeight);
    display = target(temporalAA?GL_RGBA16F:GL_RGBA8,GL_RGBA,postWidth,postHeight);
    gl.GenFramebuffers(1, &transparentFbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, transparentFbo);
    transparentColor=compactScene?sceneColor:lit.texture;
    gl.FramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,transparentColor,0);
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
    if (!compactScene && (shadowFbo || settings().visibilityBuffer || settings().worldRayShadows)) {
        contactDepth = texture(w, h, 0x81A6, 0x1902, GL_FLOAT);
        gl.BindTexture(GL_TEXTURE_2D,contactDepth);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,0x2600);
        gl.TexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,0x2600);
        gl.GenFramebuffers(1, &contactDepthFbo);
        gl.BindFramebuffer(GL_FRAMEBUFFER, contactDepthFbo);
        gl.FramebufferTexture2D(GL_FRAMEBUFFER, 0x8D00, GL_TEXTURE_2D, contactDepth, 0);
        gl.DrawBuffer(0);
        gl.ReadBuffer(0);
        if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw std::runtime_error("Prepass depth framebuffer incomplete");
    }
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

} // namespace rf::gfx
