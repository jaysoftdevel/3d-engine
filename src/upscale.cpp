#include "internal.hpp"
#include "shaders.hpp"
#include "upscale_shader.hpp"
#include <algorithm>
#include <stdexcept>

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeUpscale() {
    const bool spatial=settings().upscaler==Upscaler::Spatial;
    schedule(compactUpscaleProgram, spatial && minimalFrame(), shader::fullscreen, shader::compactUpscale);
    schedule(spatialUpscaleProgram, spatial && !minimalFrame(), shader::fullscreen,
             shader::spatialUpscale);
    schedule(sharpenProgram, spatial && !minimalFrame(), shader::fullscreen,
             shader::contrastSharpen);
    schedule(interpolateProgram, settings().frameInterpolation, shader::fullscreen, shader::interpolateFrame);
}
bool Renderer::Impl::spatialUpscaling() const {
    return settings().upscaler==Upscaler::Spatial && (width<outputWidth || height<outputHeight);
}
std::pair<int,int> Renderer::Impl::postDimensions() const {
    if (settings().antiAliasing==AntiAliasing::TAA && !spatialUpscaling())
        return {outputWidth,outputHeight};
    return {width,height};
}
void Renderer::Impl::allocateUpscale() {
    if (spatialUpscaling() && !compactScene) {
        if (settings().antiAliasing==AntiAliasing::FXAA || settings().antiAliasing==AntiAliasing::SMAA)
            upscaleSource = target(GL_RGBA8, GL_RGBA, width, height);
        upscaleTarget = target(GL_RGBA8, GL_RGBA, outputWidth, outputHeight);
    }
    frameCount = 0;
    if (settings().frameInterpolation && !compactScene)
        for (auto &frame : frameHistory)
            frame = target(GL_RGBA8, GL_RGBA, outputWidth, outputHeight);
}
void Renderer::Impl::releaseUpscale() {
    destroy(upscaleSource);
    destroy(upscaleTarget);
    for (auto &frame : frameHistory)
        destroy(frame);
    frameCount = 0;
}
void Renderer::Impl::spatialUpscale(unsigned source) {
    if (compactScene) {
        gl.UseProgram(compactUpscaleProgram);
        sampler(compactUpscaleProgram,"source",source,0);
        scalar(compactUpscaleProgram,"sharpness",std::clamp(settings().sharpening,0.f,.50f));
        fullscreen(compactUpscaleProgram,outputFramebuffer(),outputWidth,outputHeight);
        stats.spatialUpscaling=true;
        return;
    }
    gl.UseProgram(spatialUpscaleProgram);
    sampler(spatialUpscaleProgram, "source", source, 0);
    const bool temporal=settings().antiAliasing==AntiAliasing::TAA;
    const bool finish=temporal || settings().sharpening>0.f;
    fullscreen(spatialUpscaleProgram,finish?upscaleTarget.fbo:outputFramebuffer(),outputWidth,outputHeight);
    stats.spatialUpscaling = true;
    if (!finish) return;
    if (temporal) {
        presentTemporal(upscaleTarget.texture);
        return;
    }
    gl.UseProgram(sharpenProgram);
    sampler(sharpenProgram, "source", upscaleTarget.texture, 0);
    // The cubic path scales its sharpening by contrast; the limited-lobe filter needs a larger user range.
    scalar(sharpenProgram, "sharpness", std::clamp(settings().sharpening * 4.f, 0.f, 1.f));
    fullscreen(sharpenProgram, outputFramebuffer(), outputWidth, outputHeight);
}
void Renderer::Impl::captureFrame() {
    if (!frameHistory[0].fbo || !frameHistory[1].fbo || !settings().frameInterpolation || compactScene)
        return;
    // A teleport or settings change invalidates the pair: only the newest frame is usable afterwards.
    frameCount = historyValid ? std::min(frameCount + 1, 2u) : 1u;
    frameJitterDelta={jitter[0]-previousJitter[0],jitter[1]-previousJitter[1]};
    const unsigned slot = 1 - frameSlot;
    const unsigned source = outputFramebuffer();
    gl.BindFramebuffer(0x8CA8, source);
    if (source)
        gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    gl.BindFramebuffer(0x8CA9, frameHistory[slot].fbo);
    gl.BlitFramebuffer(0, 0, outputWidth, outputHeight, 0, 0, outputWidth, outputHeight, GL_COLOR_BUFFER_BIT,
                       0x2600);
    frameSlot = slot;
}
bool Renderer::presentInterpolated(float t) {
    auto &i = *impl;
    if (!std::isfinite(t) || t <= 0.f || t >= 1.f)
        throw std::invalid_argument("Interpolation time must lie between the two rendered frames");
    if (!i.rendered || i.uiBackground || !i.settings().frameInterpolation || !i.historyValid ||
        i.frameCount<2 || !i.sceneMotion)
        return false;
    const auto &earlier = i.frameHistory[1 - i.frameSlot], &latest = i.frameHistory[i.frameSlot];
    i.gl.Disable(0x0B71);
    i.gl.Disable(GL_BLEND);
    i.gl.UseProgram(i.interpolateProgram);
    i.sampler(i.interpolateProgram, "previousFrame", earlier.texture, 0);
    i.sampler(i.interpolateProgram, "currentFrame", latest.texture, 1);
    i.sampler(i.interpolateProgram, "motionMap", i.sceneMotion, 2);
    i.scalar(i.interpolateProgram, "t", t);
    i.gl.Uniform2f(i.uniform(i.interpolateProgram,"sceneJitter"),i.jitter[0],i.jitter[1]);
    i.gl.Uniform2f(i.uniform(i.interpolateProgram,"jitterDelta"),i.frameJitterDelta[0],i.frameJitterDelta[1]);
    i.fullscreen(i.interpolateProgram, i.outputFramebuffer(), i.outputWidth, i.outputHeight);
    i.drawUi(true);
    ++i.stats.interpolatedFrames;
    return true;
}
bool Renderer::presentLatest() {
    auto& i=*impl;
    if (!i.rendered || i.uiBackground || !i.settings().frameInterpolation || !i.frameCount)
        return false;
    i.gl.BindFramebuffer(0x8CA8, i.frameHistory[i.frameSlot].fbo);
    i.gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    i.gl.BindFramebuffer(0x8CA9, i.outputFramebuffer());
    i.gl.BlitFramebuffer(0, 0, i.outputWidth, i.outputHeight, 0, 0, i.outputWidth, i.outputHeight,
                         GL_COLOR_BUFFER_BIT, 0x2600);
    i.gl.BindFramebuffer(GL_FRAMEBUFFER,i.outputFramebuffer());
    i.gl.Viewport(0,0,i.outputWidth,i.outputHeight);
    i.drawUi(true);
    return true;
}
} // namespace rf::gfx
