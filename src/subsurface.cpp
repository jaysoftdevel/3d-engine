#include "internal.hpp"
#include "shaders.hpp"
#include "sss_shader.hpp"

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeSubsurface() {
    schedule(subsurfaceProgram, settings().subsurfaceScattering != Quality::Off, shader::fullscreen,
             lighting::subsurfaceBlur);
}
void Renderer::Impl::allocateSubsurface() {
    if (sceneDirect && !compactScene && settings().subsurfaceScattering != Quality::Off)
        subsurfaceTemp = target();
}
void Renderer::Impl::releaseSubsurface() {
    destroy(subsurfaceTemp);
}
void Renderer::Impl::subsurfaceBlur() {
    const int taps = std::array{0, 5, 7, 9, 13}[int(settings().subsurfaceScattering)];
    gl.UseProgram(subsurfaceProgram);
    sampler(subsurfaceProgram, "depthMap", sceneDepth, 1);
    sampler(subsurfaceProgram, "codeMap", sceneDirect, 2);
    projectionTerms(subsurfaceProgram, false);
    gl.Uniform2f(uniform(subsurfaceProgram, "pixel"), 1.f / width, 1.f / height);
    // Pixels per metre at unit distance, so a metre radius projects to focal / depth pixels.
    scalar(subsurfaceProgram, "focal", projection.m[5] * float(height) * .5f);
    integer(subsurfaceProgram, "taps", taps);
    sampler(subsurfaceProgram, "source", lit.texture, 0);
    gl.Uniform2f(uniform(subsurfaceProgram, "direction"), 1, 0);
    fullscreen(subsurfaceProgram, subsurfaceTemp.fbo);
    sampler(subsurfaceProgram, "source", subsurfaceTemp.texture, 0);
    gl.Uniform2f(uniform(subsurfaceProgram, "direction"), 0, 1);
    fullscreen(subsurfaceProgram, lit.fbo);
    stats.subsurfaceScattering = true;
}
} // namespace rf::gfx
