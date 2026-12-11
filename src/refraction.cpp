#include "internal.hpp"
#include "refraction_shader.hpp"
#include "shaders.hpp"

namespace rf::gfx {
using namespace vl;

void Renderer::Impl::initializeRefraction() {
    schedule(refractionCopyProgram, settings().screenSpaceRefraction, shader::fullscreen, lighting::refractionCopy);
}
void Renderer::Impl::allocateRefraction() {
    if (!settings().screenSpaceRefraction || compactScene || caps.maxFragmentTextureUnits < 20)
        return;
    refraction = target(GL_RGBA16F, GL_RGBA, width, height);
    gl.BindTexture(GL_TEXTURE_2D, refraction.texture);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, 0x2703);
}
void Renderer::Impl::releaseRefraction() {
    destroy(refraction);
}
bool Renderer::Impl::refractionActive() const {
    return refraction.fbo && settings().screenSpaceRefraction && !customMaterialShader && !probeCapture;
}
void Renderer::Impl::snapshotRefraction() {
    gl.Disable(GL_BLEND);
    gl.Disable(0x0B71);
    gl.UseProgram(refractionCopyProgram);
    sampler(refractionCopyProgram,"source",transparentColor,0);
    sampler(refractionCopyProgram, "motion", sceneMotion, 1);
    fullscreen(refractionCopyProgram, refraction.fbo);
    gl.ActiveTexture(GL_TEXTURE0);
    gl.BindTexture(GL_TEXTURE_2D, refraction.texture);
    gl.GenerateMipmap(GL_TEXTURE_2D);
    gl.BindFramebuffer(GL_FRAMEBUFFER, transparentFbo);
    gl.Enable(0x0B71);
    gl.Enable(GL_BLEND);
}
} // namespace rf::gfx
