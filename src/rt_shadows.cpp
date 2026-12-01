#include "internal.hpp"
#include "rt_shadow_shader.hpp"
#include "shaders.hpp"

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeRtShadows() {
    schedule(rtShadowProgram, false, shader::fullscreen, lighting::rtShadow);
}
void Renderer::Impl::allocateRtShadows() {
    if (settings().worldRayShadows && !compactScene && caps.maxFragmentTextureUnits >= 19)
        rtShadowMask = target(0x8229, 0x1903, width, height);
}
void Renderer::Impl::releaseRtShadows() {
    destroy(rtShadowMask);
}
bool Renderer::Impl::rtShadowsActive() const {
    return rtShadowMask.fbo && settings().worldRayShadows && environment.useReflectionGeometry &&
           rayGeometryNodes > 0 && environment.sunIntensity > 0.f && !customMaterialShader && !probeCapture;
}
void Renderer::Impl::traceRtShadows() {
    gl.UseProgram(rtShadowProgram);
    sampler(rtShadowProgram, "depthMap", particleDepth, 0);
    bind(rtShadowProgram, "rayGeometry", rayGeometryTexture, 1, 0x8C2A);
    matrix(rtShadowProgram, "invView", inverse(view));
    projectionTerms(rtShadowProgram);
    vector(rtShadowProgram, "sunDirection", normalized(environment.sunDirection));
    scalar(rtShadowProgram, "sunRadius", std::clamp(environment.sunAngularRadius, 0.f, .2f));
    integer(rtShadowProgram, "rayGeometryWords", int(rayGeometryNodes));
    integer(rtShadowProgram, "worldRayVisits", effectSamples(64, 34));
    scalar(rtShadowProgram, "mappedUntil", cascadeCount ? shadowSplits[cascadeCount - 1] : 0.f);
    scalar(rtShadowProgram, "rayFadeStart", cascadeCount ? shadowBlendStarts[cascadeCount - 1] : 0.f);
    integer(rtShadowProgram, "frame", settings().antiAliasing == AntiAliasing::TAA ? int(frameIndex & 1023u) : 0);
    fullscreen(rtShadowProgram, rtShadowMask.fbo);
    stats.rayTracedShadows = true;
}
} // namespace rf::gfx
